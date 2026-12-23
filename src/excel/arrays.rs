//! Preserve CSE array groups when the calculation engine cannot certify the
//! affected cache footprint. Only the typed deferred outcome uses this path.
//! Validate the real edit first, and let the normal writer encode the input
//! values in a private copy. Never export that copy or its synthetic formulas.
mod matrix;
use super::*;
use formualizer::workbook::SourceCalculationCoverage;
use matrix::{Cached, Job};
use roxmltree::{Document, Node};
use std::ops::Range;

const WORKBOOK: &str = "xl/workbook.xml";
type Changes = Vec<(Range<usize>, String)>;

pub(super) fn element(n: Node<'_, '_>, name: &str) -> bool {
    n.has_tag_name(name)
        && n.tag_name().namespace() == n.document().root_element().tag_name().namespace()
}

pub(super) fn splice(xml: &str, mut changes: Changes) -> Result<String> {
    changes.sort_by_key(|(span, _)| span.start);
    let mut output = String::with_capacity(xml.len());
    let mut pos = 0;
    for (span, value) in changes {
        if pos > span.start {
            return Err(invalid("overlapping formula cache patches"));
        }
        output.push_str(&xml[pos..span.start]);
        output.push_str(&value);
        pos = span.end;
    }
    output.push_str(&xml[pos..]);
    Ok(output)
}

pub(crate) fn requires_excel_recalc(bytes: &[u8]) -> Result<bool> {
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    let xml = package::xml(&mut zip, WORKBOOK, 8 << 20)?;
    let doc = Document::parse(&xml)?;
    Ok(doc.root_element().children().any(|n| {
        element(n, "calcPr")
            && matches!(n.attribute("calcCompleted"), Some("0" | "false"))
            && matches!(n.attribute("fullCalcOnLoad"), Some("1" | "true"))
    }))
}

// Keep the workbook's calculation mode, iteration, precision and extension
// records. Manual-mode books still need an explicit calculation in Excel.
pub(super) fn request_recalculation(xml: &str) -> Result<String> {
    let doc = Document::parse(xml)?;
    let root = doc.root_element();
    let mut changes = Vec::new();
    if let Some(node) = root.children().find(|&n| element(n, "calcPr")) {
        let start = node.range().start + 1;
        let offset = xml[start..node.range().end]
            .find([' ', '\n', '\t', '\r', '/', '>'])
            .ok_or_else(|| invalid("invalid calcPr"))?;
        let at = start + offset;
        let mut extra = String::new();
        for (attr, flag) in [
            ("fullCalcOnLoad", "1"),
            ("forceFullCalc", "1"),
            ("calcCompleted", "0"),
        ] {
            if let Some(a) = node.attribute_node(attr) {
                changes.push((a.range_value(), flag.to_owned()));
            } else {
                extra.push_str(&format!(" {attr}=\"{flag}\""));
            }
        }
        changes.push((at..at, extra));
    } else {
        let at = root
            .children()
            .filter(Node::is_element)
            .find(|n| {
                matches!(
                    n.tag_name().name(),
                    "oleSize"
                        | "customWorkbookViews"
                        | "pivotCaches"
                        | "smartTagPr"
                        | "smartTagTypes"
                        | "webPublishing"
                        | "fileRecoveryPr"
                        | "webPublishObjects"
                        | "extLst"
                )
            })
            .map(|n| n.range().start)
            .or_else(|| {
                xml[root.range()]
                    .rfind("</")
                    .map(|offset| root.range().start + offset)
            })
            .ok_or_else(|| invalid("cannot append calcPr"))?;
        let ns = root
            .tag_name()
            .namespace()
            .ok_or_else(|| invalid("workbook namespace missing"))?;
        changes.push((at..at, format!(r#"<calcPr xmlns="{ns}" calcId="0" fullCalcOnLoad="1" forceFullCalc="1" calcCompleted="0"/>"#)));
    }
    splice(xml, changes)
}

#[derive(Clone, Copy)]
struct Rect(Address, Address);
impl Rect {
    fn parse(value: &str) -> Result<Self> {
        let (start, end) = value.split_once(':').unwrap_or((value, value));
        let (a, b) = (Address::parse(start)?, Address::parse(end)?);
        if a.row > b.row || a.column > b.column {
            return Err(invalid("invalid array range"));
        }
        Ok(Self(a, b))
    }

    fn intersects(self, other: Self) -> bool {
        self.0.row <= other.1.row
            && other.0.row <= self.1.row
            && self.0.column <= other.1.column
            && other.0.column <= self.1.column
    }
}

// Certify *independence*, not the formula's numerical correctness. Only
// fixed local references, numeric constants and known pure matrix operators
// qualify. Names, links, indirection or an unknown function invalidate every
// workbook cache instead of exposing an old result as a new calculation.
fn independent(expr: &str, edits: &[Rect]) -> bool {
    let expr = expr.trim();
    if expr.starts_with('{') && expr.ends_with('}') {
        return expr[1..expr.len() - 1]
            .split([',', ';'])
            .all(|item| item.trim().parse::<f64>().is_ok_and(f64::is_finite));
    }
    let input = |s: &str| {
        Rect::parse(s.trim()).is_ok_and(|range| edits.iter().all(|edit| !range.intersects(*edit)))
    };
    if let Some((name, args)) = expr.split_once('(')
        && let Some(args) = args.strip_suffix(')')
    {
        return match name.trim().to_ascii_uppercase().as_str() {
            "TRANSPOSE" | "MDETERM" | "MINVERSE" => {
                if args.starts_with('{') {
                    independent(args, edits)
                } else {
                    input(args)
                }
            }
            name if matrix::unary(name).is_some() => input(args),
            "MMULT" => args
                .split_once(',')
                .is_some_and(|(a, b)| input(a) && input(b)),
            _ => false,
        };
    }
    input(expr) || matrix::independent_binary(expr, edits)
}

pub(super) fn cells<'a>(doc: &'a Document<'_>) -> impl Iterator<Item = Node<'a, 'a>> {
    doc.root_element()
        .children()
        .filter(|n| element(*n, "sheetData"))
        .flat_map(|data| data.children().filter(|n| element(*n, "row")))
        .flat_map(|row| row.children().filter(|n| element(*n, "c")))
}

fn reference<'a>(cell: Node<'a, '_>) -> Result<&'a str> {
    cell.attribute("r")
        .ok_or_else(|| invalid("array sheet needs explicit addresses"))
}

#[derive(Default)]
struct Plan {
    fixed: usize,
    formulas: usize,
    errors: usize,
    invalidated: usize,
    recalculated: usize,
    invalidate: bool,
    budget: usize,
}

struct Slots {
    // Includes both formula cells and every physical cell in an array extent.
    originals: HashMap<String, String>,
    jobs: Vec<Job>,
    occupied: HashSet<(u32, u32)>,
    cache: HashMap<String, Cached>,
}

fn uncached(xml: &str, cell: Node<'_, '_>, count: &mut usize) -> Result<String> {
    let span = cell.range();
    let mut changes = vec![];
    if let Some(value) = cell.children().find(|&n| element(n, "v")) {
        let v = value.range();
        changes.push((v.start - span.start..v.end - span.start, String::new()));
        *count += 1;
    }
    if cell.children().any(|n| element(n, "is")) {
        return Err(invalid("unexpected inline string in array result"));
    }
    if let Some(t) = cell.attribute_node("t") {
        let attr = t.range();
        changes.push((
            attr.start - span.start..attr.end - span.start,
            String::new(),
        ));
    }
    splice(&xml[span], changes)
}

impl Plan {
    fn project(&mut self, xml: &str, edits: &[Rect]) -> Result<(String, Slots)> {
        let doc = Document::parse(xml)?;
        let mut changes = vec![];
        let mut owned = HashSet::new();
        let mut inspected = 0usize;
        let mut jobs = vec![];
        let mut affected = vec![];
        let mut expressions = vec![];
        for cell in cells(&doc) {
            let Some(f) = cell.children().find(|&n| element(n, "f")) else {
                continue;
            };
            self.formulas += 1;
            let name = reference(cell)?;
            let pos = Address::parse(name)?;
            let area = match f.attribute("t").unwrap_or("normal") {
                "array" => {
                    if cell.has_attribute("cm") {
                        return Err(invalid(
                            "dynamic array publication requires verified spill coverage",
                        ));
                    }
                    self.fixed += 1;
                    let group = Rect::parse(
                        f.attribute("ref")
                            .ok_or_else(|| invalid("missing array extent"))?,
                    )?;
                    if group.0 != pos {
                        return Err(invalid("array anchor mismatch"));
                    }
                    group
                }
                "normal" => Rect(pos, pos),
                "shared" => {
                    self.invalidate = true;
                    Rect(pos, pos)
                }
                _ => return Err(invalid("unsupported formula group in deferred workbook")),
            };
            inspected = inspected.saturating_add(edits.len());
            if inspected > 2_000_000 {
                return Err(invalid("array edit validation limit exceeded"));
            }
            if edits.iter().any(|e| area.intersects(*e)) {
                return Err(invalid(
                    "cannot overwrite a formula or array in deferred mode",
                ));
            }
            let n = u64::from(area.1.row - area.0.row + 1)
                * u64::from(area.1.column - area.0.column + 1);
            if n > 1_000_000 || self.budget + n as usize > 1_000_000 {
                return Err(invalid("array output limit exceeded"));
            }
            self.budget += n as usize;
            for row in area.0.row..=area.1.row {
                for col in area.0.column..=area.1.column {
                    if !owned.insert((row, col)) {
                        return Err(invalid("overlapping formula groups"));
                    }
                }
            }
            let expression = f.text().unwrap_or_default();
            expressions.push(expression);
            if !independent(expression, edits) {
                if let Some(job) = Job::parse(expression, area, f.attribute("t") == Some("array")) {
                    jobs.push(job);
                    affected.push(area);
                } else {
                    self.invalidate = true;
                }
            }
            let ns = f
                .tag_name()
                .namespace()
                .ok_or_else(|| invalid("formula namespace missing"))?;
            changes.push((f.range(), format!(r#"<f xmlns="{ns}">0</f>"#)));
        }
        // An input may itself be an array member. Only handle direct
        // changes with no downstream dependencies here. For transitive,
        // cyclic or unobservable relationships ask the host for a full pass.
        if !affected.is_empty()
            && (affected.len().saturating_mul(expressions.len()) > 2_000_000
                || expressions.iter().any(|text| !independent(text, &affected)))
        {
            self.invalidate = true;
        }
        let mut originals = HashMap::new();
        for cell in cells(&doc) {
            let address = reference(cell)?;
            let at = Address::parse(address)?;
            if owned.contains(&(at.row, at.column)) {
                if cell.attribute("t") == Some("e") {
                    self.errors += 1;
                }
                if originals
                    .insert(address.to_owned(), xml[cell.range()].to_owned())
                    .is_some()
                {
                    return Err(invalid("duplicate array output cell"));
                }
            }
        }
        Ok((
            splice(xml, changes)?,
            Slots {
                originals,
                occupied: owned,
                jobs,
                cache: HashMap::new(),
            },
        ))
    }
}

fn calculated(xml: &str, cell: Node<'_, '_>, value: Cached, plan: &mut Plan) -> Result<String> {
    let area = cell.range();
    let mut changes = vec![];
    if cell.attribute("t") == Some("e") {
        plan.errors -= 1;
    }
    let (kind, number) = match value {
        Cached::Number(n) => ("n", n.to_string()),
        Cached::Padding => {
            plan.errors += 1;
            ("e", "#N/A".to_owned())
        }
    };
    if let Some(t) = cell.attribute_node("t") {
        let span = t.range_value();
        changes.push((
            span.start - area.start..span.end - area.start,
            kind.to_owned(),
        ));
    } else if kind == "e" {
        let r = cell
            .attribute_node("r")
            .ok_or_else(|| invalid("missing array result coordinate"))?;
        let pos = r.range().end - area.start;
        changes.push((pos..pos, " t=\"e\"".into()));
    }
    if cell.children().any(|n| element(n, "is")) {
        return Err(invalid("unexpected inline string in array result"));
    }
    let raw = &xml[area.clone()];
    let ns = cell
        .tag_name()
        .namespace()
        .ok_or_else(|| invalid("array result namespace missing"))?;
    let value_xml = format!(r#"<v xmlns="{ns}">{number}</v>"#);
    if let Some(v) = cell.children().find(|&n| element(n, "v")) {
        let span = v.range();
        changes.push((span.start - area.start..span.end - area.start, value_xml));
    } else if let Some(start) = raw.strip_suffix("/>") {
        // An invalidated array may still have empty, styled result cells.
        // Preserve the actual prefix, including a locally declared one.
        let name = start[1..]
            .split_ascii_whitespace()
            .next()
            .ok_or_else(|| invalid("invalid array cell"))?;
        changes.push((start.len()..raw.len(), format!(">{value_xml}</{name}>")));
    } else {
        // CT_Cell allows f, v, is, extLst in this order.
        let insert = cell
            .children()
            .find(|&n| element(n, "extLst"))
            .map(|n| n.range().start - area.start)
            .or_else(|| raw.rfind("</"))
            .ok_or_else(|| invalid("invalid array cell end"))?;
        changes.push((insert..insert, value_xml));
    }
    plan.recalculated += 1;
    splice(&xml[area], changes)
}

impl Slots {
    fn calculate(&mut self, xml: &str) -> bool {
        let Some(cache) = matrix::calculate(xml, &self.jobs, &self.occupied) else {
            return false;
        };
        if cache.is_empty() {
            return true;
        }
        // A missing value is recoverable. A missing physical cell is not.
        if !cache.keys().all(|addr| self.originals.contains_key(addr)) {
            return false;
        }
        self.cache = cache;
        true
    }

    fn restore(mut self, xml: &str, original: &str, plan: &mut Plan) -> Result<String> {
        if plan.invalidate || !self.cache.is_empty() {
            let doc = Document::parse(original)?;
            for cell in cells(&doc) {
                if let Some(saved) = self.originals.get_mut(reference(cell)?) {
                    if plan.invalidate {
                        *saved = uncached(original, cell, &mut plan.invalidated)?;
                    } else if let Some(value) = self.cache.get(reference(cell)?) {
                        *saved = calculated(original, cell, *value, plan)?;
                    }
                }
            }
        }
        let doc = Document::parse(xml)?;
        let mut changes = vec![];
        for cell in cells(&doc) {
            if let Some(saved) = self.originals.remove(reference(cell)?) {
                changes.push((cell.range(), saved));
            } else if cell.children().any(|n| element(n, "f")) {
                return Err(invalid("unexpected formula in private projection"));
            }
        }
        if !self.originals.is_empty() {
            return Err(invalid("missing original array slots"));
        }
        splice(xml, changes)
    }
}

pub(super) fn preserve(
    format: Format,
    data: &[u8],
    edits: &[Edit],
    context: String,
) -> Result<(Box<Book>, Vec<u8>, Calculation)> {
    let mut source = ZipArchive::new(Cursor::new(data))?;
    let paths = sheets(&mut source)?;
    let mut groups = HashMap::<&str, Vec<Rect>>::new();
    for edit in edits {
        let start = Address::parse(&edit.at)?;
        let end = start.offset(edit.values.len() - 1, edit.values[0].len() - 1)?;
        groups
            .entry(&edit.sheet)
            .or_default()
            .push(Rect(start, end));
    }
    let mut updates = HashMap::new();
    let mut slots = HashMap::new();
    let mut plan = Plan::default();
    for (sheet, path) in &paths {
        let xml = package::xml(&mut source, path, 128 << 20)?;
        let rects = groups.get(sheet.as_str()).map_or(&[][..], Vec::as_slice);
        let (masked, saved) = plan.project(&xml, rects)?;
        if !saved.originals.is_empty() {
            updates.insert(path.clone(), masked);
        }
        slots.insert(path, saved);
    }
    if plan.fixed == 0 {
        return Err(invalid("cannot isolate deferred array calculation"));
    }

    let masked = package::patch(data, updates)?;
    let mut isolated = open(format, masked.into())?;
    if !stage(&mut isolated.workbook, edits)?.is_empty() {
        return Err(invalid("array preservation requires literal inputs"));
    }
    isolated.workbook.evaluate_all()?;
    let private = isolated.workbook.to_preserved_xlsx_bytes()?;
    let rendered = isolated.projection.restore(private.bytes)?;
    let mut writer = ZipArchive::new(Cursor::new(rendered.as_slice()))?;
    let mut changes = HashMap::new();
    for (&path, saved) in &mut slots {
        if plan.invalidate {
            break;
        }
        if !saved.jobs.is_empty() {
            let xml = package::xml(&mut writer, path, 128 << 20)?;
            plan.invalidate = !saved.calculate(&xml);
        }
    }
    for (path, saved) in slots {
        let original = package::xml(&mut source, path, 128 << 20)?;
        let xml = package::xml(&mut writer, path, 128 << 20)?;
        let edited = saved.restore(&xml, &original, &mut plan)?;
        if edited != original {
            changes.insert(path.clone(), edited);
        }
    }
    let workbook = package::xml(&mut source, WORKBOOK, 8 << 20)?;
    changes.insert(WORKBOOK.to_owned(), request_recalculation(&workbook)?);
    let output = package::patch(data, changes)?;
    let model = Box::new(open(format, Arc::from(output.as_slice()))?);
    let report = Calculation {
        formulas: plan.formulas,
        errors: if plan.invalidate { 0 } else { plan.errors },
        requires_excel_recalc: true,
        deferred_reason: Some(context),
        unknown_functions: BTreeMap::new(),
        external_links_used: 0,
        caches_updated: plan.recalculated,
        caches_invalidated: plan.invalidated,
        coverage: SourceCalculationCoverage::Partial,
        diagnostics: vec![],
    };
    Ok((model, output, report))
}

// A second call to the scalar engine can give a different value for a CSE
// anchor than the verified value written to disk. Present the actual cached
// results to the JSON viewport, including blanks waiting for recalculation.
// The map is loaded once per sheet and revision, never once per grid cell.
pub(super) type View = HashMap<(u32, u32), Json>;

fn view(data: &[u8], sheet: &str) -> Result<View> {
    let mut result = View::new();
    if !requires_excel_recalc(data)? {
        return Ok(result);
    }
    let mut zip = ZipArchive::new(Cursor::new(data))?;
    let Some(path) = sheets(&mut zip)?.remove(sheet) else {
        return Ok(result);
    };
    let xml = package::xml(&mut zip, &path, 128 << 20)?;
    let doc = Document::parse(&xml)?;
    let mut budget = 1_000_000u64;
    for cell in cells(&doc) {
        let Some(f) = cell.children().find(|&n| element(n, "f")) else {
            continue;
        };
        let area = match f.attribute("t").unwrap_or("normal") {
            "array" if !cell.has_attribute("cm") => f.attribute("ref"),
            "normal"
                if f.text()
                    .is_some_and(|s| s.trim().to_ascii_uppercase().starts_with("MDETERM(")) =>
            {
                cell.attribute("r")
            }
            _ => continue,
        };
        let Some(area) = area.and_then(|s| Rect::parse(s).ok()) else {
            continue;
        };
        let size =
            u64::from(area.1.row - area.0.row + 1) * u64::from(area.1.column - area.0.column + 1);
        let Some(remaining) = budget.checked_sub(size) else {
            return Ok(View::new());
        };
        budget = remaining;
        for r in area.0.row..=area.1.row {
            for c in area.0.column..=area.1.column {
                result.insert((r, c), Json::Null);
            }
        }
    }
    for cell in cells(&doc) {
        let Some(pos) = cell.attribute("r").and_then(|s| Address::parse(s).ok()) else {
            continue;
        };
        let Some(target) = result.get_mut(&(pos.row, pos.column)) else {
            continue;
        };
        let Some(text) = cell
            .children()
            .find(|&n| element(n, "v"))
            .and_then(|n| n.text())
        else {
            continue;
        };
        *target = match cell.attribute("t").unwrap_or("n") {
            "e" => json!({"error": text}),
            "n" => json!(text.parse::<f64>().ok()),
            "b" => json!(matches!(text, "true" | "1")),
            "str" => json!(text),
            _ => {
                result.remove(&(pos.row, pos.column));
                continue;
            }
        };
    }
    Ok(result)
}

impl crate::Session {
    pub(crate) fn sheet_range(
        &mut self,
        sheet: &str,
        at: &str,
        rows: usize,
        columns: usize,
    ) -> Result<Json> {
        let mut data = range(self.workbook()?, sheet, at, rows, columns)?;
        let Some(crate::Model::Excel(book)) = &mut self.model else {
            return Err(invalid("expected an Excel workbook"));
        };
        if !book.array_views.contains_key(sheet) {
            book.array_views
                .insert(sheet.to_owned(), view(&self.data, sheet)?);
        }
        let cached = &book.array_views[sheet];
        if !cached.is_empty() {
            let origin = Address::parse(at)?;
            for r in 0..rows {
                for c in 0..columns {
                    let pos = origin.offset(r, c)?;
                    if let Some(value) = cached.get(&(pos.row, pos.column)) {
                        data[r][c]["value"] = value.clone();
                    }
                }
            }
        }
        Ok(data)
    }
}
