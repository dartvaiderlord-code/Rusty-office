//! SpreadsheetML worksheet AutoFilter. Change the standard filter list, cached
//! row visibility, filterMode and sheet-local database name in one transaction.
use super::*;
use std::collections::{BTreeSet, HashSet};

const BOOK: &str = "xl/workbook.xml";
const NAME: &str = "_xlnm._FilterDatabase";
const MAX_ROWS: u32 = 100_000;
// OOXML uses the same hidden flag for manual and filtered rows. Keep a compact
// record of the rows we hid, even when a value is edited before reapplication.
// XML readers without this hint still see a complete, native AutoFilter.
const OWN: &str = "RustyOffice.AutoFilter.Rows=";

#[derive(Debug, Deserialize, serde::Serialize)]
#[serde(deny_unknown_fields)]
pub struct Filter {
    /// Absolute, one-based worksheet column. Excel colId is range-relative.
    pub column: u32,
    #[serde(default)]
    pub values: Vec<String>,
    #[serde(default)]
    pub blank: bool,
}

struct State {
    rect: Rect,
    filters: Vec<Filter>,
    rejected: Option<BTreeSet<u32>>,
    // Rows excluded by the filter that were also manually hidden.
    manual: BTreeSet<u32>,
}

fn unsupported() -> crate::Error {
    invalid("cannot edit this AutoFilter without losing its settings")
}

fn simple(node: Node<'_, '_>, allowed: &[&str]) -> Result<()> {
    if node
        .attributes()
        .any(|a| a.namespace().is_some() || !allowed.contains(&a.name()))
        || node
            .children()
            .any(|n| n.is_text() && !n.text().unwrap_or("").trim().is_empty())
    {
        return Err(unsupported());
    }
    Ok(())
}

fn flag(value: Option<&str>) -> Result<bool> {
    match value {
        Some("true" | "1") => Ok(true),
        Some("false" | "0") | None => Ok(false),
        _ => Err(unsupported()),
    }
}

fn validate(rect: Rect, filters: &[Filter]) -> Result<()> {
    let count = rect.1.row - rect.0.row;
    if count > MAX_ROWS || (count as usize).saturating_mul(filters.len()) > 1_000_000 {
        return Err(invalid("filter exceeds row or comparison limit"));
    }
    let mut columns = HashSet::new();
    let mut bytes = 0usize;
    let mut entries = 0usize;
    for rule in filters {
        entries = entries.saturating_add(rule.values.len());
        if !(rect.0.column..=rect.1.column).contains(&rule.column)
            || !columns.insert(rule.column)
            || (rule.values.is_empty() && !rule.blank)
            || rule.values.len() > 10_000
            || entries > 100_000
        {
            return Err(invalid("invalid AutoFilter column or value count"));
        }
        for value in &rule.values {
            bytes = bytes.saturating_add(value.len());
            if value.is_empty()
                || value
                    .chars()
                    .any(|c| c.is_control() && !matches!(c, '\n' | '\r' | '\t'))
                || value.contains(['\u{fffe}', '\u{ffff}'])
                || value.encode_utf16().count() > 32767
                || bytes > 4 << 20
            {
                return Err(invalid("invalid or oversized AutoFilter value"));
            }
        }
    }
    Ok(())
}

fn state(node: Node<'_, '_>) -> Result<State> {
    simple(node, &["ref"])?;
    let rect = Rect::parse(node.attribute("ref").ok_or_else(unsupported)?)?;
    let ns = node.tag_name().namespace().ok_or_else(unsupported)?;
    let mut rejected = None;
    let mut manual = BTreeSet::new();
    let mut filters = Vec::new();
    for column in node.children() {
        if column.is_comment() {
            let raw = column
                .text()
                .and_then(|t| t.strip_prefix(OWN))
                .ok_or_else(unsupported)?;
            if rejected.is_some() || raw.len() > 900_000 {
                return Err(unsupported());
            }
            let mut rows = BTreeSet::new();
            for item in raw.split(',').filter(|s| !s.is_empty()) {
                let r = item
                    .strip_prefix('m')
                    .unwrap_or(item)
                    .parse()
                    .map_err(|_| unsupported())?;
                if item.starts_with('m') {
                    manual.insert(r);
                }
                if r <= rect.0.row
                    || r > rect.1.row
                    || !rows.insert(r)
                    || rows.len() > MAX_ROWS as usize
                {
                    return Err(unsupported());
                }
            }
            rejected = Some(rows);
            continue;
        }
        if !column.is_element() {
            continue;
        }
        if !column.has_tag_name((ns, "filterColumn")) {
            return Err(unsupported());
        }
        simple(column, &["colId", "showButton", "hiddenButton"])?;
        if flag(column.attribute("hiddenButton"))?
            || (column.has_attribute("showButton") && !flag(column.attribute("showButton"))?)
        {
            return Err(unsupported());
        }
        let offset: u32 = column
            .attribute("colId")
            .ok_or_else(unsupported)?
            .parse()
            .map_err(|_| unsupported())?;
        let list = require(column, "filters")?;
        if column.children().filter(Node::is_element).count() != 1 {
            return Err(unsupported());
        }
        simple(list, &["blank"])?;
        let mut values = Vec::new();
        for entry in list.children().filter(Node::is_element) {
            if !entry.has_tag_name((ns, "filter")) || entry.children().any(|n| n.is_element()) {
                return Err(unsupported());
            }
            simple(entry, &["val"])?;
            values.push(entry.attribute("val").ok_or_else(unsupported)?.to_owned());
        }
        filters.push(Filter {
            column: rect.0.column.checked_add(offset).ok_or_else(unsupported)?,
            blank: flag(list.attribute("blank"))?,
            values,
        });
    }
    validate(rect, &filters)?;
    if filters.is_empty() && rejected.is_some() {
        return Err(unsupported());
    }
    Ok(State {
        rect,
        filters,
        rejected,
        manual,
    })
}

fn check_structure(root: Node<'_, '_>) -> Result<()> {
    if root
        .children()
        .filter(|n| n.has_tag_name("autoFilter"))
        .count()
        > 1
        || child(root, "tableParts").is_some()
        || child(root, "sortState").is_some()
        || (child(root, "autoFilter").is_none()
            && flag(child(root, "sheetPr").and_then(|p| p.attribute("filterMode")))?)
        || flag(child(root, "sheetFormatPr").and_then(|p| p.attribute("zeroHeight")))?
    {
        return Err(unsupported());
    }
    Ok(())
}

pub(super) fn inspect(root: Node<'_, '_>) -> Value {
    let Some(node) = child(root, "autoFilter") else {
        return Value::Null;
    };
    match check_structure(root).and_then(|_| state(node)) {
        Ok(s) => {
            json!({"range":format!("{}:{}",s.rect.0.a1(),s.rect.1.a1()),"filters":s.filters,"supported":true})
        }
        Err(_) => json!({"range":node.attribute("ref"),"filters":[],"supported":false}),
    }
}

fn rich_text(node: Node<'_, '_>) -> String {
    let mut result = String::new();
    for n in node.children().filter(Node::is_element) {
        if n.has_tag_name("t") {
            result.push_str(n.text().unwrap_or(""));
        } else if n.has_tag_name("r")
            && let Some(t) = child(n, "t")
        {
            result.push_str(t.text().unwrap_or(""));
        }
    }
    result
}

fn strings(zip: &mut package::Archive<'_>) -> Result<Vec<String>> {
    if zip.index_for_name("xl/sharedStrings.xml").is_none() {
        return Ok(Vec::new());
    }
    let xml = package::xml(zip, "xl/sharedStrings.xml", 32 << 20)?;
    let doc = Document::parse(&xml)?;
    Ok(doc
        .root_element()
        .children()
        .filter(|n| n.has_tag_name("si"))
        .map(rich_text)
        .collect())
}

fn number(value: &str) -> Option<u64> {
    let x = value.parse::<f64>().ok()?;
    x.is_finite()
        .then_some(if x == 0. { 0 } else { x.to_bits() })
}

struct Rule {
    values: HashSet<String>,
    numbers: HashSet<u64>,
    blank: bool,
}

impl Rule {
    fn accepts(&self, cell: Node<'_, '_>, shared: &[String]) -> Result<bool> {
        let v = child(cell, "v").and_then(|n| n.text());
        let kind = cell.attribute("t").unwrap_or("n");
        if v.is_none() && kind != "str" && child(cell, "f").is_some() {
            return Err(invalid(
                "recalculate filter column before applying a filter",
            ));
        }
        let inline;
        let raw = match (kind, v) {
            ("inlineStr", _) => {
                inline = child(cell, "is").map(rich_text).unwrap_or_default();
                &inline
            }
            ("s", Some(index)) => {
                let i: usize = index.parse().map_err(|_| invalid("invalid string index"))?;
                shared
                    .get(i)
                    .ok_or_else(|| invalid("missing shared string"))?
                    .as_str()
            }
            ("b", Some(value)) => {
                if flag(Some(value))? {
                    "TRUE"
                } else {
                    "FALSE"
                }
            }
            ("n", Some(value)) => {
                if number(value).is_some_and(|x| self.numbers.contains(&x)) {
                    return Ok(true);
                }
                value
            }
            ("str" | "e" | "d", Some(value)) => value,
            (_, None) => "",
            _ => return Err(unsupported()),
        };
        Ok(if raw.is_empty() {
            self.blank
        } else {
            self.values.contains(&raw.to_lowercase())
        })
    }
}

pub(super) fn row_id(row: Node<'_, '_>) -> Result<u32> {
    row.attribute("r")
        .and_then(|r| r.parse().ok())
        .filter(|r| (1..=super::super::ROWS).contains(r))
        .ok_or_else(|| invalid("invalid or implicit worksheet row"))
}

fn excluded(
    data: Node<'_, '_>,
    area: Rect,
    filters: &[Filter],
    shared: &[String],
) -> Result<BTreeSet<u32>> {
    let mut result = BTreeSet::new();
    if filters.is_empty() {
        return Ok(result);
    }
    let mut rules = HashMap::new();
    for f in filters {
        rules.insert(
            f.column,
            Rule {
                values: f.values.iter().map(|v| v.to_lowercase()).collect(),
                numbers: f.values.iter().filter_map(|v| number(v)).collect(),
                blank: f.blank,
            },
        );
    }
    let required = rules.values().filter(|r| !r.blank).count();
    // Missing row elements are blank, as are absent cells in sparse rows.
    if required > 0 {
        result.extend(area.0.row + 1..=area.1.row);
    }
    let mut seen = HashSet::new();
    for row in data.children().filter(|n| n.has_tag_name("row")) {
        let i = row_id(row)?;
        if i <= area.0.row || i > area.1.row {
            continue;
        }
        seen.clear();
        let mut matched = 0usize;
        let mut visible = true;
        for cell in row.children().filter(|c| c.has_tag_name("c")) {
            let a = address(cell)?;
            if a.row != i {
                return Err(invalid("mismatched row and cell address"));
            }
            if let Some(rule) = rules.get(&a.column) {
                if !seen.insert(a.column) {
                    return Err(invalid("duplicate filter cell"));
                }
                if !rule.accepts(cell, shared)? {
                    visible = false;
                    break;
                }
                if !rule.blank {
                    matched += 1;
                }
            }
        }
        if visible && matched == required {
            result.remove(&i);
        } else {
            result.insert(i);
        }
    }
    Ok(result)
}

type Edits = Vec<(Range<usize>, String)>;

fn adjust_rows(
    data: Node<'_, '_>,
    old: &BTreeSet<u32>,
    new: &BTreeSet<u32>,
    edits: &mut Edits,
) -> Result<BTreeSet<u32>> {
    let mut pending = new.clone();
    let mut manual = BTreeSet::new();
    let mut last = 0;
    for row in data.children().filter(Node::is_element) {
        if !row.has_tag_name("row") || row.tag_name().namespace() != data.tag_name().namespace() {
            return Err(unsupported());
        }
        let i = row_id(row)?;
        if i <= last {
            return Err(invalid("expected distinct ascending rows"));
        }
        last = i;
        let mut missing = String::new();
        while let Some(&j) = pending.first()
            && j < i
        {
            missing += &format!(r#"<row r="{j}" hidden="1"/>"#);
            pending.pop_first();
        }
        if !missing.is_empty() {
            let at = row.range().start;
            edits.push((at..at, missing));
        }
        let hidden = flag(row.attribute("hidden"))?;
        let reject = pending.remove(&i);
        if hidden && !old.contains(&i) {
            // Manually hidden before the filter was applied. Never claim it.
            if reject {
                manual.insert(i);
            }
        } else if hidden != reject {
            if reject {
                edits.push((row.range(), attributes(row, &[("hidden", "1".into())])?));
            } else if let Some(attr) = row.attribute_node("hidden") {
                edits.push((attr.range(), String::new()));
            }
        }
    }
    if !pending.is_empty() {
        let missing: String = pending
            .into_iter()
            .map(|j| format!(r#"<row r="{j}" hidden="1"/>"#))
            .collect();
        let data_xml = source(data);
        if let Some(end) = data_xml.rfind("</") {
            let at = data.range().start + end;
            edits.push((at..at, missing));
        } else {
            return Err(invalid("missing header row"));
        }
    }
    Ok(manual)
}

fn mask_xml(rejected: &BTreeSet<u32>, manual: &BTreeSet<u32>) -> String {
    let mut tag = format!("<!--{OWN}");
    for row in rejected {
        if manual.contains(row) {
            tag.push('m');
        }
        tag += &format!("{row},");
    }
    tag += "-->";
    tag
}

fn filter_xml(
    rect: Rect,
    filters: &[Filter],
    rejected: &BTreeSet<u32>,
    manual: &BTreeSet<u32>,
) -> String {
    let mut s = format!(r#"<autoFilter ref="{}:{}">"#, rect.0.a1(), rect.1.a1());
    let mut sorted: Vec<_> = filters.iter().collect();
    sorted.sort_by_key(|f| f.column);
    for f in sorted {
        s += &format!(
            r#"<filterColumn colId="{}"><filters blank="{}">"#,
            f.column - rect.0.column,
            u8::from(f.blank)
        );
        for v in &f.values {
            let text = quick_xml::escape::escape(v.as_str())
                .replace('\n', "&#10;")
                .replace('\r', "&#13;")
                .replace('\t', "&#9;");
            s += &format!(r#"<filter val="{text}"/>"#);
        }
        s += "</filters></filterColumn>";
    }
    if !filters.is_empty() {
        s += &mask_xml(rejected, manual);
    }
    s += "</autoFilter>";
    s
}

fn mode(root: Node<'_, '_>, active: bool, edits: &mut Edits) -> Result<()> {
    if let Some(props) = child(root, "sheetPr") {
        if active {
            edits.push((
                props.range(),
                attributes(props, &[("filterMode", "1".into())])?,
            ));
        } else if let Some(attr) = props.attribute_node("filterMode") {
            edits.push((attr.range(), String::new()));
        }
    } else if active {
        let at = root.range().start + opening_end(source(root))? + 1;
        edits.push((at..at, r#"<sheetPr filterMode="1"/>"#.to_string()));
    }
    Ok(())
}

fn absolute(a: Address) -> String {
    let v = a.a1();
    let column = v.trim_end_matches(|c: char| c.is_ascii_digit());
    format!("${column}${}", a.row)
}

fn database_name(xml: &str, sheet: &str, old: Option<Rect>, next: Option<Rect>) -> Result<String> {
    let doc = Document::parse(xml)?;
    let workbook = root(&doc)?;
    if workbook_protected(workbook) {
        return Err(invalid("protected workbook"));
    }
    let id = require(workbook, "sheets")?
        .children()
        .filter(|n| n.has_tag_name("sheet"))
        .position(|n| n.attribute("name") == Some(sheet))
        .ok_or_else(unsupported)?;
    let formula = next.map(|area| {
        let quoted = sheet.replace('\'', "''");
        quick_xml::escape::partial_escape(format!(
            "'{quoted}'!{}:{}",
            absolute(area.0),
            absolute(area.1)
        ))
        .into_owned()
    });
    let container = child(workbook, "definedNames");
    let mut found = None;
    if let Some(names) = container {
        for name in names.children().filter(|n| n.has_tag_name("definedName")) {
            if !name
                .attribute("name")
                .is_some_and(|s| s.eq_ignore_ascii_case(NAME))
                || name
                    .attribute("localSheetId")
                    .and_then(|v| v.parse::<usize>().ok())
                    != Some(id)
            {
                continue;
            }
            if found.is_some() || name.children().count() != 1 || !flag(name.attribute("hidden"))? {
                return Err(unsupported());
            }
            let value = name.text().ok_or_else(unsupported)?;
            let (prefix, range) = value.rsplit_once('!').ok_or_else(unsupported)?;
            let quoted = format!("'{}'", sheet.replace('\'', "''"));
            if (prefix != sheet && prefix != quoted) || Some(Rect::parse(range)?) != old {
                return Err(invalid("conflicting local filter name"));
            }
            found = Some(name);
        }
    }
    if let Some(name) = found {
        if old == next {
            return Ok(xml.to_owned());
        }
        let replacement = if let Some(new) = formula {
            (name.first_child().ok_or_else(unsupported)?.range(), new)
        } else {
            let group = name.parent_element().ok_or_else(unsupported)?;
            let single = group.children().filter(Node::is_element).count() == 1;
            let remove = if single { group } else { name };
            (remove.range(), String::new())
        };
        return splice(xml, vec![replacement]);
    }
    let Some(value) = formula else {
        return Ok(xml.to_owned());
    };
    let item = format!(
        r#"<definedName name="{NAME}" localSheetId="{id}" hidden="1">{value}</definedName>"#
    );
    if let Some(group) = container {
        let tag = if let Some(start) = source(group).strip_suffix("/>") {
            format!("{start}>{item}</definedNames>")
        } else {
            append(group, &item, None)?
        };
        splice(xml, vec![(group.range(), tag)])
    } else {
        let at = workbook
            .children()
            .rfind(|n| {
                matches!(
                    n.tag_name().name(),
                    "sheets" | "functionGroups" | "externalReferences"
                )
            })
            .ok_or_else(unsupported)?
            .range()
            .end;
        splice(
            xml,
            vec![(at..at, format!("<definedNames>{item}</definedNames>"))],
        )
    }
}

fn preserve_hidden(row: Node<'_, '_>) -> bool {
    row.has_attribute("outlineLevel")
        || row.has_attribute("collapsed")
        || row.has_attribute("customHeight")
}

fn managed_rows(
    old: Option<State>,
    data: Node<'_, '_>,
    shared: &[String],
) -> Result<BTreeSet<u32>> {
    Ok(match old {
        Some(State {
            rejected: Some(mut rows),
            manual,
            ..
        }) => {
            rows.retain(|r| !manual.contains(r));
            rows
        }
        Some(s) => {
            // For an imported Excel filter, infer hidden rows using the
            // original criteria. Never unhide collapsed outline groups.
            let mut rows = excluded(data, s.rect, &s.filters, shared)?;
            for row in data.children().filter(|n| n.has_tag_name("row")) {
                if preserve_hidden(row) {
                    rows.remove(&row_id(row)?);
                }
            }
            rows
        }
        None => BTreeSet::new(),
    })
}

// Sheet rows always carry the actual on-disk visibility. Criteria alone
// cannot establish it after the user edits a value without reapplying a filter.
pub(in crate::excel) fn filtered_rows(
    root: Node<'_, '_>,
    filter: Node<'_, '_>,
    zip: &mut package::Archive<'_>,
) -> Result<(BTreeSet<u32>, String)> {
    let data = require(root, "sheetData")?;
    let old = state(filter)?;
    let imported = old.rejected.is_none();
    let managed = match old.rejected {
        Some(rows) => rows,
        None => excluded(data, old.rect, &old.filters, &strings(zip)?)?,
    };
    let mut filtered = BTreeSet::new();
    let mut manual = BTreeSet::new();
    for row in data.children().filter(|n| n.has_tag_name("row")) {
        if flag(row.attribute("hidden"))? {
            let id = row_id(row)?;
            if managed.contains(&id) {
                filtered.insert(id);
                if imported && preserve_hidden(row) {
                    manual.insert(id);
                }
            }
        }
    }
    // Snapshot the inferred mask before any edits. If the criteria value
    // changes while a row is filtered out, reopening must still recognize
    // the row as filtered. Preserve the producer's original rule verbatim.
    let original = if imported {
        append(filter, &mask_xml(&filtered, &manual), None)?
    } else {
        source(filter).to_owned()
    };
    Ok((filtered, original))
}

// Workbooks without visibility-dependent formulas do not use the calculation
// projection. Check these while the sheet XML is already available for access
// validation, once before the first write. Leave advanced rules untouched.
pub(in crate::excel) fn needs_mask(xml: &str) -> bool {
    xml.contains("filterColumn") && !xml.contains(OWN)
}

pub(in crate::excel) fn snapshot_import(
    root: Node<'_, '_>,
    zip: &mut package::Archive<'_>,
) -> Option<String> {
    let filter = child(root, "autoFilter")?;
    child(filter, "filterColumn")?;
    let (_, tag) = filtered_rows(root, filter, zip).ok()?;
    let mut xml = root.document().input_text().to_owned();
    xml.replace_range(filter.range(), &tag);
    Some(xml)
}

pub(super) fn has_total(data: Node<'_, '_>) -> bool {
    data.descendants()
        .filter(|n| n.has_tag_name("f"))
        .filter_map(|n| n.text())
        .any(|expression| {
            let formula = expression.to_ascii_uppercase();
            formula.contains("SUBTOTAL") || formula.contains("AGGREGATE")
        })
}

// A total on a different sheet can refer to this filter. In addition to
// updating live scalar results, request a host pass for extended formulas.
fn needs_recalculation(
    zip: &mut package::Archive<'_>,
    sheet: &str,
    data: Node<'_, '_>,
) -> Result<bool> {
    if has_total(data) {
        return Ok(true);
    }
    for (name, path) in sheets(zip)? {
        if name != sheet {
            let xml = package::xml(zip, &path, 128 << 20)?;
            let doc = Document::parse(&xml)?;
            if child(doc.root_element(), "sheetData").is_some_and(has_total) {
                return Ok(true);
            }
        }
    }
    Ok(false)
}

pub(super) fn apply(
    zip: &mut package::Archive<'_>,
    sheet: &str,
    xml: &str,
    root: Node<'_, '_>,
    range: Option<&str>,
    filters: &[Filter],
) -> Result<(String, String)> {
    let area = range.map(Rect::parse).transpose()?;
    if let Some(rect) = area {
        validate(rect, filters)?;
    } else if !filters.is_empty() {
        return Err(invalid("filter criteria require a range"));
    }
    let previous = child(root, "autoFilter");
    let old = previous.map(state).transpose()?;
    check_structure(root)?;
    let data = require(root, "sheetData")?;
    if data.default_namespace() != root.tag_name().namespace() {
        return Err(unsupported());
    }
    let shared = if !filters.is_empty()
        || old
            .as_ref()
            .is_some_and(|s| s.rejected.is_none() && !s.filters.is_empty())
    {
        strings(zip)?
    } else {
        Vec::new()
    };
    let old_area = old.as_ref().map(|s| s.rect);
    let was_filtered = old.as_ref().is_some_and(|s| !s.manual.is_empty());
    let managed = managed_rows(old, data, &shared)?;
    let hidden = if let Some(rect) = area {
        excluded(data, rect, filters, &shared)?
    } else {
        BTreeSet::new()
    };
    let mut edits = Vec::new();
    let manual = if !managed.is_empty() || !hidden.is_empty() {
        adjust_rows(data, &managed, &hidden, &mut edits)?
    } else {
        BTreeSet::new()
    };
    mode(root, !filters.is_empty(), &mut edits)?;
    let tag = area
        .map(|rect| filter_xml(rect, filters, &hidden, &manual))
        .unwrap_or_default();
    if let Some(node) = previous {
        edits.push((node.range(), tag));
    } else if area.is_some() {
        let at = root
            .children()
            .rfind(|n| {
                matches!(
                    n.tag_name().name(),
                    "sheetData"
                        | "sheetCalcPr"
                        | "sheetProtection"
                        | "protectedRanges"
                        | "scenarios"
                )
            })
            .ok_or_else(unsupported)?
            .range()
            .end;
        edits.push((at..at, tag));
    }
    let result = splice(xml, edits)?;
    let book = package::xml(zip, BOOK, 8 << 20)?;
    let mut workbook = database_name(&book, sheet, old_area, area)?;
    if (was_filtered || !managed.is_empty() || !hidden.is_empty())
        && needs_recalculation(zip, sheet, data)?
    {
        workbook = super::super::arrays::request_recalculation(&workbook)?;
    }
    if result.len() > 32 << 20 || workbook.len() > 8 << 20 {
        return Err(invalid("filtered sheet or workbook exceeds XML limit"));
    }
    Document::parse(&result)?;
    Document::parse(&workbook)?;
    Ok((result, workbook))
}

// A table AutoFilter belongs to xl/tables/*.xml. Its rows remain in the
// worksheet, and there is no worksheet _FilterDatabase name to rewrite.
pub(super) fn apply_table(
    zip: &mut package::Archive<'_>,
    sheet_name: &str,
    sheet: Node<'_, '_>,
    table: Node<'_, '_>,
    filters: &[Filter],
) -> Result<(String, String)> {
    let data = require(sheet, "sheetData")?;
    let filter = require(table, "autoFilter")?;
    if table.default_namespace() != table.tag_name().namespace()
        || data.default_namespace() != sheet.tag_name().namespace()
        || table
            .children()
            .filter(|n| n.has_tag_name("autoFilter"))
            .count()
            != 1
        || needs_recalculation(zip, sheet_name, data)?
    {
        return Err(unsupported());
    }
    let old = state(filter)?;
    let area = old.rect;
    validate(area, filters)?;
    let shared = strings(zip)?;
    let managed = managed_rows(Some(old), data, &shared)?;
    let hidden = excluded(data, area, filters, &shared)?;
    let mut edits = Vec::new();
    let manual = adjust_rows(data, &managed, &hidden, &mut edits)?;
    mode(sheet, !filters.is_empty(), &mut edits)?;
    let worksheet = splice(sheet.document().input_text(), edits)?;
    let tag = filter_xml(area, filters, &hidden, &manual);
    let result = splice(table.document().input_text(), vec![(filter.range(), tag)])?;
    if worksheet.len() > 32 << 20 || result.len() > 8 << 20 {
        return Err(unsupported());
    }
    Document::parse(&worksheet)?;
    Ok((worksheet, result))
}
