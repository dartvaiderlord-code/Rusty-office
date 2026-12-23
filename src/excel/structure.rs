//! Structural edits preserve the original OOXML parts. Excel's dollar signs
//! constrain copying, not structural changes to the referenced coordinates.
use super::*;
use arrays::{element, splice};
use roxmltree::{Document, Node};
use std::ops::Range;

type Changes = Vec<(Range<usize>, String)>;

#[derive(Clone, Copy, Debug, Deserialize, Serialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum Axis {
    Row,
    Column,
}

pub(super) struct Shift {
    sheet: String,
    axis: Axis,
    index: u32,
    count: u32,
    delete: bool,
}

impl Shift {
    fn limit(&self) -> u32 {
        match self.axis {
            Axis::Row => ROWS,
            Axis::Column => COLS,
        }
    }

    /// Intersect an inclusive interval with surviving coordinates, then
    /// close the gap. A reversed range keeps its original direction.
    fn interval(&self, a: u32, b: u32) -> Result<Option<(u32, u32)>> {
        if a > b {
            return Ok(self.interval(b, a)?.map(|(x, y)| (y, x)));
        }
        if a == 0 || b > self.limit() {
            return Err(invalid("invalid structural range"));
        }
        if b < self.index || (a == 1 && b == self.limit()) {
            return Ok(Some((a, b)));
        }
        if !self.delete {
            if b > self.limit() - self.count {
                return Err(invalid("insertion would push data outside the Excel grid"));
            }
            let start = if a >= self.index { a + self.count } else { a };
            return Ok(Some((start, b + self.count)));
        }
        let end = self.index + self.count;
        if a >= self.index && b < end {
            return Ok(None);
        }
        let start = if a < self.index {
            a
        } else {
            a.max(end) - self.count
        };
        let last = if b < end {
            self.index - 1
        } else {
            b - self.count
        };
        Ok(Some((start, last)))
    }

    fn single(&self, value: u32) -> Result<Option<u32>> {
        Ok(self.interval(value, value)?.map(|v| v.0))
    }

    fn area(&self, text: &str) -> Result<Option<String>> {
        let (first, last) = text.split_once(':').unwrap_or((text, text));
        let mut a = Point::parse(first).ok_or_else(|| invalid("invalid reference start"))?;
        let mut b = Point::parse(last).ok_or_else(|| invalid("invalid reference end"))?;
        let range = text.contains(':');
        if a.shape != b.shape || (!range && a.shape != Shape::Cell) {
            return Err(invalid("ambiguous structural reference"));
        }
        if self.axis == Axis::Column && a.shape != Shape::Row {
            let Some((x, y)) = self.interval(a.at.column, b.at.column)? else {
                return Ok(None);
            };
            a.at.column = x;
            b.at.column = y;
        }
        if self.axis == Axis::Row && a.shape != Shape::Column {
            let Some((x, y)) = self.interval(a.at.row, b.at.row)? else {
                return Ok(None);
            };
            a.at.row = x;
            b.at.row = y;
        }
        let mut result = a.render();
        if range {
            result.push(':');
            result.push_str(&b.render());
        }
        if result.eq_ignore_ascii_case(text) {
            return Ok(Some(text.to_owned()));
        }
        Ok(Some(result))
    }

    /// Tokenise references independently of the calculation engine. Keep
    /// string literals, names, function calls and other sheets verbatim.
    fn formula(&self, text: &str, local: Option<bool>) -> Result<String> {
        let bytes = text.as_bytes();
        let mut output = String::new();
        let (mut i, mut copied) = (0, 0);
        while i < bytes.len() {
            let begin = i;
            match bytes[i] {
                b'"' => {
                    i = quoted_end(bytes, i)?;
                    continue;
                }
                b'[' | b']' => return Err(invalid("external or structured references")),
                b'\'' => i = quoted_end(bytes, i)?,
                _ => {
                    i = word_end(bytes, i);
                    if begin == i {
                        i += 1;
                        continue;
                    }
                }
            }
            let after = skip_space(bytes, i);
            let sheet = if bytes.get(after) == Some(&b'!') {
                let name = sheet_name(&text[begin..i]);
                if name.contains([':', '[']) || text[..begin].trim_end().ends_with(':') {
                    return Err(invalid("unsupported multi-sheet reference"));
                }
                i = skip_space(bytes, after + 1);
                Some(name)
            } else {
                None
            };
            let applies = sheet.as_ref().map(|name| name == &self.sheet).or(local);
            let start = if sheet.is_some() { i } else { begin };
            if sheet.is_some() {
                i = word_end(bytes, start);
            }
            let after = skip_space(bytes, i);
            if bytes.get(after) == Some(&b'(') {
                continue;
            }
            let first = &text[start..i];
            let Some(point) = Point::parse(first) else {
                if bytes.get(after) == Some(&b':') {
                    return Err(invalid("unsupported named or 3-D range"));
                }
                continue;
            };
            // Excel accepts both Data!A2:C7 and Data!A2:Data!C7.
            // Keep the original delimiter and any surrounding whitespace.
            let mut delimiter = None;
            let old = if bytes.get(after) == Some(&b':') {
                let mut next = skip_space(bytes, after + 1);
                let end = if bytes.get(next) == Some(&b'\'') {
                    quoted_end(bytes, next)?
                } else {
                    word_end(bytes, next)
                };
                let suffix = skip_space(bytes, end);
                if bytes.get(suffix) == Some(&b'!') {
                    if sheet.as_ref() != Some(&sheet_name(&text[next..end])) {
                        return Err(invalid("unsupported multi-sheet reference"));
                    }
                    next = skip_space(bytes, suffix + 1);
                }
                let last = word_end(bytes, next);
                if matches!(bytes.get(skip_space(bytes, last)), Some(b'!' | b':' | b'('))
                    || Point::parse(&text[next..last]).is_none()
                {
                    return Err(invalid("unsupported range expression"));
                }
                delimiter = Some(&text[i..next]);
                i = last;
                format!("{first}:{}", &text[next..last])
            } else if point.shape == Shape::Cell {
                first.to_owned()
            } else {
                continue;
            };
            if applies == Some(false) {
                continue;
            }
            let new = self.area(&old)?;
            if new.as_ref() == Some(&old) {
                continue;
            }
            if applies.is_none() {
                return Err(invalid("unscoped reference in a defined name"));
            }
            output.push_str(&text[copied..begin]);
            match new {
                Some(range) => {
                    output.push_str(&text[begin..start]);
                    if let Some(join) = delimiter {
                        output.push_str(&range.replacen(':', join, 1));
                    } else {
                        output.push_str(&range);
                    }
                }
                None => output.push_str("#REF!"),
            }
            copied = i;
        }
        output.push_str(&text[copied..]);
        if output.encode_utf16().count() > 8192 {
            return Err(invalid("shifted formula exceeds Excel limit"));
        }
        Ok(output)
    }
}

pub(super) fn sheet_name(s: &str) -> String {
    s.trim_matches('\'').replace("''", "'").to_lowercase()
}

fn skip_space(bytes: &[u8], mut i: usize) -> usize {
    while bytes.get(i).is_some_and(u8::is_ascii_whitespace) {
        i += 1;
    }
    i
}

fn word_end(bytes: &[u8], mut i: usize) -> usize {
    while let Some(&c) = bytes.get(i) {
        if c.is_ascii() && !c.is_ascii_alphanumeric() && !matches!(c, b'_' | b'.' | b'$' | b'\\') {
            break;
        }
        i += 1;
    }
    i
}

fn quoted_end(bytes: &[u8], mut i: usize) -> Result<usize> {
    let quote = bytes[i];
    i += 1;
    while i < bytes.len() {
        i += 1;
        if bytes[i - 1] == quote {
            if bytes.get(i) != Some(&quote) {
                return Ok(i);
            }
            i += 1;
        }
    }
    Err(invalid("unterminated quoted formula token"))
}

#[derive(PartialEq, Eq)]
enum Shape {
    Cell,
    Row,
    Column,
}

struct Point {
    shape: Shape,
    at: Address,
    col_lock: bool,
    row_lock: bool,
}

impl Point {
    fn parse(token: &str) -> Option<Self> {
        let body = token.strip_prefix('$').unwrap_or(token);
        if body.is_empty() || token.len() > 12 {
            return None;
        }
        let (shape, at) = if body.bytes().all(|c| c.is_ascii_digit()) {
            (Shape::Row, Address::parse(&format!("A{body}")).ok()?)
        } else if body.bytes().all(|c| c.is_ascii_alphabetic()) {
            (Shape::Column, Address::parse(&format!("{body}1")).ok()?)
        } else {
            (Shape::Cell, Address::parse(token).ok()?)
        };
        let row_lock = match shape {
            Shape::Row => token.starts_with('$'),
            _ => body.contains('$'),
        };
        Some(Self {
            shape,
            at,
            col_lock: token.starts_with('$'),
            row_lock,
        })
    }

    fn render(&self) -> String {
        let cell = self.at.a1();
        let mut result = String::new();
        if self.shape != Shape::Row {
            if self.col_lock {
                result.push('$');
            }
            result.push_str(cell.trim_end_matches(|c: char| c.is_ascii_digit()));
        }
        if self.shape != Shape::Column {
            if self.row_lock {
                result.push('$');
            }
            result.push_str(&self.at.row.to_string());
        }
        result
    }
}

fn number(node: Node<'_, '_>, attr: &str) -> Result<u32> {
    node.attribute(attr)
        .and_then(|s| s.parse().ok())
        .ok_or_else(|| invalid("missing or invalid structural coordinate"))
}

fn replace(node: Node<'_, '_>, attr: &str, value: &str, edits: &mut Changes) -> Result<()> {
    let old = node
        .attribute_node(attr)
        .ok_or_else(|| invalid("missing coordinate"))?;
    if old.value() != value {
        edits.push((
            old.range_value(),
            quick_xml::escape::escape(value).into_owned(),
        ));
    }
    Ok(())
}

struct Shared {
    origin: Address,
    last: Address,
    formula: String,
}

fn formula_address(node: Node<'_, '_>) -> Result<Address> {
    let cell = node
        .parent()
        .filter(|n| element(*n, "c"))
        .and_then(|n| n.attribute("r"))
        .ok_or_else(|| invalid("missing formula address"))?;
    Address::parse(cell)
}

// Inspect masters before skipping any deleted rows. A master itself can be
// deleted while a surviving follower still needs the old base expression.
fn groups(root: Node<'_, '_>) -> Result<HashMap<u32, Shared>> {
    let mut groups = HashMap::new();
    for node in root.descendants().filter(|n| element(*n, "f")) {
        match node.attribute("t") {
            None | Some("normal") if !node.has_attribute("ref") => continue,
            Some("shared") => {}
            _ => return Err(invalid("array or data table formula")),
        }
        if node
            .attributes()
            .any(|a| a.namespace().is_some() || !matches!(a.name(), "si" | "t" | "ref"))
            || node.children().count() > 1
            || node.children().any(|n| !n.is_text())
            || node.parent().and_then(|n| n.default_namespace()) != node.tag_name().namespace()
        {
            return Err(invalid("unsupported shared formula markup"));
        }
        let id = number(node, "si")?;
        if let Some(area) = node.attribute("ref") {
            let (first, last) = area.split_once(':').unwrap_or((area, area));
            let origin = formula_address(node)?;
            let last = Address::parse(last)?;
            let formula = node
                .text()
                .ok_or_else(|| invalid("empty shared formula"))?
                .to_owned();
            if origin != Address::parse(first)?
                || origin.column > last.column
                || origin.row > last.row
                || groups
                    .insert(
                        id,
                        Shared {
                            origin,
                            last,
                            formula,
                        },
                    )
                    .is_some()
            {
                return Err(invalid("ambiguous shared formula group"));
            }
        } else if node.text().is_some() {
            return Err(invalid("invalid shared formula follower"));
        }
    }
    Ok(groups)
}

fn shared_member<'a>(
    shared: &'a HashMap<u32, Shared>,
    node: Node<'_, '_>,
) -> Result<(&'a Shared, Address)> {
    let base = shared
        .get(&number(node, "si")?)
        .ok_or_else(|| invalid("missing shared formula master"))?;
    let cell = formula_address(node)?;
    if !(base.origin.row..=base.last.row).contains(&cell.row)
        || !(base.origin.column..=base.last.column).contains(&cell.column)
    {
        return Err(invalid("shared formula outside its master range"));
    }
    Ok((base, cell))
}

// Moving even a single follower can split a shared group. Expand only groups
// that intersect the operation, including their members outside the selection.
pub(super) fn expand_groups(
    root: Node<'_, '_>,
    overlaps: impl Fn(Address, Address) -> bool,
) -> Result<Option<String>> {
    let shared = groups(root)?;
    let mut changes = vec![];
    let mut cells = HashSet::new();
    let mut bytes = 0usize;
    for node in root.descendants().filter(|n| n.has_tag_name("f")) {
        if !element(node, "f") {
            return Err(invalid("unsupported formula namespace"));
        }
        if node.attribute("t") != Some("shared") {
            continue;
        }
        let (base, at) = shared_member(&shared, node)?;
        if !overlaps(base.origin, base.last) {
            continue;
        }
        if !cells.insert((at.row, at.column)) || base.formula.contains(['[', ']']) {
            return Err(invalid("ambiguous or unsupported shared formula"));
        }
        let formula = layout::clipboard::references::translate(&base.formula, base.origin, at)?;
        if formula.contains("#REF!") || formula.encode_utf16().count() > 8192 {
            return Err(invalid("invalid expanded shared formula"));
        }
        let text = format!("<f>{}</f>", quick_xml::escape::partial_escape(&formula));
        bytes += text.len();
        if bytes > 32 << 20 {
            return Err(invalid("expanded shared formulas exceed 32 MiB"));
        }
        changes.push((node.range(), text));
    }
    let expected: u64 = shared
        .values()
        .filter(|base| overlaps(base.origin, base.last))
        .map(|base| {
            u64::from(base.last.column - base.origin.column + 1)
                * u64::from(base.last.row - base.origin.row + 1)
        })
        .sum();
    if cells.len() as u64 != expected {
        return Err(invalid("incomplete or overlapping shared formula groups"));
    }
    if changes.is_empty() {
        return Ok(None);
    }
    let xml = splice(root.document().input_text(), changes)?;
    if xml.len() > 32 << 20 {
        return Err(invalid("expanded worksheet exceeds 32 MiB"));
    }
    Ok(Some(xml))
}

impl Shift {
    // The calculation chain gives the sheet ID only when it changes. Moving
    // coordinates preserves the order and dependency levels of surviving
    // formulas. Removing a member would require rebuilding those levels.
    fn chain(&self, xml: &str, sheet_id: u32) -> Result<String> {
        let doc = Document::parse(xml)?;
        let root = doc.root_element();
        if !element(root, "calcChain") {
            return Err(invalid("unexpected calculation chain"));
        }
        let mut current = None;
        let mut edits = Vec::new();
        for node in root.children().filter(Node::is_element) {
            if !element(node, "c") {
                return Err(invalid("unsupported calculation chain extension"));
            }
            if node.has_attribute("i") {
                current = Some(number(node, "i")?);
            }
            if current.ok_or_else(|| invalid("calculation chain missing sheet ID"))? != sheet_id {
                continue;
            }
            let old = node
                .attribute("r")
                .ok_or_else(|| invalid("missing calculation address"))?;
            Address::parse(old)?;
            let new = self
                .area(old)?
                .ok_or_else(|| invalid("cannot delete a stored calculation chain member"))?;
            replace(node, "r", &new, &mut edits)?;
        }
        splice(xml, edits)
    }

    fn frozen(&self, node: Node<'_, '_>, edits: &mut Changes) -> Result<()> {
        let split = if self.axis == Axis::Row {
            "ySplit"
        } else {
            "xSplit"
        };
        let Some(value) = node.attribute(split) else {
            return Ok(());
        };
        let n: u32 = value.parse().map_err(|_| invalid("invalid frozen pane"))?;
        if n == 0 {
            return Ok(());
        }
        if n >= self.limit() {
            return Err(invalid("pane outside sheet"));
        }
        // The start of the scrollable region stays adjacent to the frozen
        // block unless the user had explicitly scrolled further.
        let frozen = if n < self.index {
            n
        } else if self.delete {
            n - self.count.min(n - self.index + 1)
        } else {
            n + self.count
        };
        if frozen == 0 || frozen >= self.limit() {
            return Err(invalid(
                "unfreeze panes before removing or filling the whole pane",
            ));
        }
        replace(node, split, &frozen.to_string(), edits)?;
        if let Some(top) = node.attribute("topLeftCell") {
            let mut cell = Address::parse(top)?;
            let position = match self.axis {
                Axis::Row => &mut cell.row,
                Axis::Column => &mut cell.column,
            };
            *position = if *position == n + 1 {
                frozen + 1
            } else {
                self.single(*position)?
                    .unwrap_or(self.index)
                    .max(frozen + 1)
            };
            replace(node, "topLeftCell", &cell.a1(), edits)?;
        }
        Ok(())
    }

    /// Keep a group only if at least one member survives the deletion.
    fn group(&self, parent: Node<'_, '_>, edits: &mut Changes) -> Result<()> {
        let start = edits.len();
        let columns = element(parent, "cols");
        let mut kept = 0;
        for node in parent.children().filter(Node::is_element) {
            if columns && element(node, "col") {
                if let Some((a, b)) = self.interval(number(node, "min")?, number(node, "max")?)? {
                    replace(node, "min", &a.to_string(), edits)?;
                    replace(node, "max", &b.to_string(), edits)?;
                    kept += 1;
                    continue;
                }
            } else if !columns && element(node, "mergeCell") {
                let old = node
                    .attribute("ref")
                    .ok_or_else(|| invalid("missing merged area"))?;
                if let Some(area) = self.area(old)? {
                    let anchor = old.split(':').next().unwrap_or("");
                    if self.area(anchor)?.is_none() {
                        return Err(invalid("unmerge cells before deleting their anchor"));
                    }
                    if area.split_once(':').is_some_and(|(a, b)| a != b) {
                        replace(node, "ref", &area, edits)?;
                        kept += 1;
                        continue;
                    }
                }
            } else {
                return Err(invalid("unexpected structural metadata"));
            }
            edits.push((node.range(), String::new()));
        }
        if kept == 0 {
            edits.truncate(start);
            edits.push((parent.range(), String::new()));
        } else if parent.has_attribute("count") {
            replace(parent, "count", &kept.to_string(), edits)?;
        }
        Ok(())
    }

    /// Return true when the entire subtree was already processed.
    fn metadata(&self, node: Node<'_, '_>, edits: &mut Changes) -> Result<bool> {
        let tag = node.tag_name().name();
        match tag {
            "pane" if matches!(node.attribute("state"), Some("frozen" | "frozenSplit")) => {
                self.frozen(node, edits)?;
                return Ok(true);
            }
            "sheetProtection" => return Err(invalid("protected worksheet")),
            "tableParts" | "legacyDrawing" | "oleObjects" | "controls" | "scenarios"
            | "sortState" | "customSheetViews" | "protectedRanges" | "rowBreaks" | "colBreaks"
            | "dataConsolidate" | "extLst" | "cellWatches" => {
                return Err(invalid(
                    "cannot safely shift anchored objects or worksheet extensions",
                ));
            }
            "mergeCells" | "cols" if tag == "mergeCells" || self.axis == Axis::Column => {
                self.group(node, edits)?;
                return Ok(true);
            }
            "row" => {
                if self.axis == Axis::Row {
                    let Some(row) = self.single(number(node, "r")?)? else {
                        edits.push((node.range(), String::new()));
                        return Ok(true);
                    };
                    replace(node, "r", &row.to_string(), edits)?;
                }
                // Span hints are shared across blocks of 16 rows.
                if let Some(spans) = node.attribute_node("spans") {
                    edits.push((spans.range(), String::new()));
                }
            }
            "c" => {
                let at = node
                    .attribute("r")
                    .ok_or_else(|| invalid("cell missing address"))?;
                Address::parse(at)?;
                let Some(cell) = self.area(at)? else {
                    edits.push((node.range(), String::new()));
                    return Ok(true);
                };
                replace(node, "r", &cell, edits)?;
            }
            "dimension" | "autoFilter" | "hyperlink" => {
                let old = node
                    .attribute("ref")
                    .ok_or_else(|| invalid("missing area"))?;
                if tag == "autoFilter" {
                    let header = old.split(':').next().unwrap_or("");
                    if node.children().any(|c| c.is_element())
                        || (self.axis == Axis::Row && self.area(header)?.is_none())
                    {
                        return Err(invalid("clear the AutoFilter before editing this range"));
                    }
                }
                match self.area(old)? {
                    Some(area) => replace(node, "ref", &area, edits)?,
                    None if tag == "dimension" => replace(node, "ref", "A1", edits)?,
                    None => return Err(invalid("remove the filter or hyperlink before deletion")),
                }
            }
            _ => {}
        }
        for attr in ["sqref", "activeCell", "topLeftCell"] {
            if let Some(value) = node.attribute(attr) {
                let mut refs = Vec::new();
                for range in value.split_ascii_whitespace() {
                    if let Some(area) = self.area(range)? {
                        refs.push(area);
                    }
                }
                if refs.is_empty() {
                    if !matches!(tag, "selection" | "sheetView" | "pane") {
                        return Err(invalid("deletion removes a validation or formatting range"));
                    }
                    refs.push("A1".to_owned());
                }
                replace(node, attr, &refs.join(" "), edits)?;
            }
        }
        Ok(false)
    }

    // Relative validation and conditional-format formulas describe the
    // top-left cell of the first sqref range. If that cell disappears, first
    // reconstruct the formula of the surviving anchor in *old* coordinates.
    // Only then close the gap, respecting any absolute components.
    fn rule_formula(&self, node: Node<'_, '_>, text: &str) -> Result<String> {
        let Some(ranges) = node
            .ancestors()
            .find(|&n| element(n, "dataValidation") || element(n, "conditionalFormatting"))
            .and_then(|n| n.attribute("sqref"))
        else {
            return self.formula(text, Some(true));
        };
        let mut origin = None;
        for range in ranges.split_ascii_whitespace() {
            let (start, end) = range.split_once(':').unwrap_or((range, range));
            let (mut anchor, last) = (Address::parse(start)?, Address::parse(end)?);
            if anchor.row > last.row || anchor.column > last.column {
                return Err(invalid("reversed rule range"));
            }
            let previous = *origin.get_or_insert(anchor);
            if self.area(range)?.is_none() {
                continue;
            }
            let position = match self.axis {
                Axis::Row => &mut anchor.row,
                Axis::Column => &mut anchor.column,
            };
            if self.single(*position)?.is_none() {
                *position = self.index + self.count;
                if *position > self.limit() {
                    return Err(invalid("no surviving rule anchor"));
                }
            }
            let adjusted = layout::clipboard::references::translate(text, previous, anchor)?;
            return self.formula(&adjusted, Some(true));
        }
        Err(invalid("deletion removes entire rule range"))
    }

    fn rewrite(&self, xml: &str, target: bool, workbook: bool) -> Result<String> {
        let doc = Document::parse(xml)?;
        let root = doc.root_element();
        let shared = groups(root)?;
        let mut expanded = 0;
        let names: Vec<_> = root
            .descendants()
            .filter(|n| element(*n, "sheet"))
            .filter_map(|n| n.attribute("name"))
            .collect();
        let mut edits = Vec::new();
        let mut skip = 0;
        let mut protected = workbook && layout::workbook_protected(root);
        for node in root.descendants().filter(Node::is_element) {
            if node.range().start < skip {
                continue;
            }
            let tag = node.tag_name().name();
            if !element(node, tag) {
                if matches!(tag, "f" | "formula" | "sqref" | "AlternateContent") {
                    return Err(invalid("unsupported reference in extension data"));
                }
                continue;
            }
            if tag == "sheetProtection" {
                protected = true;
            }
            if tag == "calcPr" && node.attribute("refMode") == Some("R1C1") {
                return Err(invalid("R1C1 structural edits are unsupported"));
            }
            if target && self.metadata(node, &mut edits)? {
                skip = node.range().end;
                continue;
            }
            if tag == "hyperlink"
                && !node.attributes().any(|a| a.name() == "id")
                && let Some(location) = node.attribute("location")
            {
                let new = self.formula(location, Some(target))?;
                replace(node, "location", &new, &mut edits)?;
            }
            if tag == "cfvo"
                && node.attribute("type") == Some("formula")
                && let Some(formula) = node.attribute("val")
            {
                let new = self.formula(formula, Some(target))?;
                replace(node, "val", &new, &mut edits)?;
            }
            if !matches!(
                tag,
                "f" | "definedName" | "formula" | "formula1" | "formula2"
            ) {
                continue;
            }
            if tag == "f" && node.attribute("t") == Some("shared") {
                let (base, cell) = shared_member(&shared, node)?;
                if target || base.formula.contains('!') {
                    let old =
                        layout::clipboard::references::translate(&base.formula, base.origin, cell)?;
                    let new = self.formula(&old, Some(target))?;
                    let replacement = format!("<f>{}</f>", quick_xml::escape::partial_escape(&new));
                    expanded += replacement.len();
                    if expanded > 32 << 20 {
                        return Err(invalid("expanded shared formulas exceed 32 MiB"));
                    }
                    edits.push((node.range(), replacement));
                }
                continue;
            }
            if node.children().count() > 1 {
                return Err(invalid("mixed formula markup"));
            }
            let Some(text) = node.children().find(Node::is_text) else {
                continue;
            };
            let local = if workbook {
                node.attribute("localSheetId")
                    .and_then(|s| s.parse::<usize>().ok())
                    .and_then(|i| names.get(i))
                    .map(|name| name.to_lowercase() == self.sheet)
            } else {
                Some(target)
            };
            let old = text.text().unwrap_or("");
            let new = if target && self.delete && matches!(tag, "formula" | "formula1" | "formula2")
            {
                self.rule_formula(node, old)?
            } else {
                self.formula(old, local)?
            };
            if old != new {
                edits.push((
                    text.range(),
                    quick_xml::escape::partial_escape(&new).into_owned(),
                ));
            }
        }
        if protected && (workbook || !edits.is_empty()) {
            return Err(invalid("protected workbook or dependent sheet"));
        }
        splice(xml, edits)
    }
}

/// DrawingML stores zero-based coordinates, unlike worksheet addresses.
/// Keep the original frame, offsets, chart ID and all visual properties.
impl Shift {
    fn drawing(&self, xml: &str) -> Result<String> {
        let doc = Document::parse(xml)?;
        let root = doc.root_element();
        if !root.has_tag_name("wsDr")
            || !matches!(
                root.tag_name().namespace(),
                Some(
                    "http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing"
                        | "http://purl.oclc.org/ooxml/drawingml/spreadsheetDrawing"
                )
            )
        {
            return Err(invalid("unexpected spreadsheet drawing"));
        }
        let axis = if self.axis == Axis::Row { "row" } else { "col" };
        let mut edits = Vec::new();
        for anchor in root.children().filter(Node::is_element) {
            let mode = anchor.tag_name().name();
            let frames = anchor
                .children()
                .filter(|&n| element(n, "graphicFrame"))
                .count();
            let pictures = anchor.children().filter(|&n| element(n, "pic")).count();
            let charts = anchor
                .descendants()
                .filter(|n| n.has_tag_name("chart"))
                .count();
            if !matches!(mode, "oneCellAnchor" | "twoCellAnchor" | "absoluteAnchor")
                || frames + pictures != 1
                || frames != charts
                || anchor.descendants().any(|n| {
                    matches!(
                        n.tag_name().name(),
                        "AlternateContent" | "grpSp" | "sp" | "cxnSp" | "contentPart"
                    )
                })
            {
                return Err(invalid(
                    "structural edits require ordinary chart or picture anchors",
                ));
            }
            if mode == "absoluteAnchor" || anchor.attribute("editAs") == Some("absolute") {
                continue;
            }
            let mut delta = None;
            for marker in ["from", "to"] {
                if marker == "to" && mode == "oneCellAnchor" {
                    break;
                }
                let text = anchor
                    .children()
                    .find(|&n| element(n, marker))
                    .and_then(|n| n.children().find(|&n| element(n, axis)))
                    .and_then(|n| n.first_child().filter(Node::is_text))
                    .ok_or_else(|| invalid("missing chart position"))?;
                let old = text
                    .text()
                    .and_then(|s| s.parse::<u32>().ok())
                    .filter(|&v| v < self.limit())
                    .ok_or_else(|| invalid("invalid chart position"))?;
                let new = self
                    .single(old + 1)?
                    .ok_or_else(|| invalid("cannot delete chart or picture anchor"))?
                    - 1;
                let diff = i64::from(new) - i64::from(old);
                if anchor.attribute("editAs") == Some("oneCell") && delta.is_some_and(|d| d != diff)
                {
                    return Err(invalid("edit crosses a fixed-size drawing"));
                }
                delta = Some(diff);
                if old != new {
                    edits.push((text.range(), new.to_string()));
                }
            }
        }
        splice(xml, edits)
    }

    pub(super) fn chart_reference(&self, key: &str, area: &str) -> Result<String> {
        if key == self.sheet {
            self.area(area)?
                .ok_or_else(|| invalid("deletion removes chart data"))
        } else {
            Ok(area.to_owned())
        }
    }
}

impl crate::Session {
    /// Insert before a one-based index, or delete starting at that index.
    /// No source bytes are modified until the rebuilt model is accepted.
    pub fn shift_cells(
        &mut self,
        sheet: &str,
        axis: Axis,
        index: u32,
        count: u32,
        delete: bool,
    ) -> Result<Calculation> {
        let shift = Shift {
            sheet: sheet.to_lowercase(),
            axis,
            index,
            count,
            delete,
        };
        if !(1..=shift.limit()).contains(&index)
            || !(1..=100_000).contains(&count)
            || count > shift.limit() - index + 1
        {
            return Err(invalid("invalid insertion or deletion bounds"));
        }
        let crate::Model::Excel(book) = self.begin()? else {
            return Err(invalid("expected an Excel workbook"));
        };
        if requires_excel_recalc(&self.data)? || book.visibility.is_some() {
            return Err(invalid("unresolved calculation or row visibility"));
        }
        let mut zip = ZipArchive::new(Cursor::new(&*self.data))?;
        let paths = sheets(&mut zip)?;
        let target = paths
            .get(sheet)
            .ok_or_else(|| invalid("worksheet not found"))?;
        let parts: HashSet<_> = paths.values().map(String::as_str).collect();
        if parts.len() != paths.len() {
            return Err(invalid("ambiguous worksheet relationships"));
        }
        let mut updates = HashMap::new();
        let mut seen = HashSet::new();
        let mut charts = Vec::new();
        for i in 0..zip.len() {
            let path = zip.by_index_raw(i)?.name()?.into_owned();
            let lower = path.to_ascii_lowercase();
            if lower == "xl/calcchain.xml" {
                let xml = package::xml(&mut zip, "xl/workbook.xml", 8 << 20)?;
                let doc = Document::parse(&xml)?;
                let entry = doc
                    .descendants()
                    .find(|n| element(*n, "sheet") && n.attribute("name") == Some(sheet))
                    .ok_or_else(|| invalid("missing sheet ID"))?;
                let chain = package::xml(&mut zip, &path, 32 << 20)?;
                let edited = shift.chain(&chain, number(entry, "sheetId")?)?;
                if edited != chain {
                    updates.insert(path, edited);
                }
                continue;
            }
            if lower.ends_with("vbaproject.bin")
                || [
                    "xl/pivotcache/",
                    "xl/macrosheets/",
                    "xl/tables/",
                    "xl/chartsheets/",
                    "xl/externallinks/",
                    "xl/threadedcomments/",
                    "xl/querytables/",
                ]
                .iter()
                .any(|prefix| lower.starts_with(*prefix))
            {
                return Err(invalid(
                    "unsupported workbook dependencies for structural edit",
                ));
            }
            if lower.starts_with("xl/charts/") && lower.ends_with(".xml") {
                charts.push(path);
                continue;
            }
            let workbook = path == "xl/workbook.xml";
            if !workbook && !parts.contains(path.as_str()) {
                continue;
            }
            if !seen.insert(path.clone()) {
                return Err(invalid("duplicate worksheet part"));
            }
            let xml = package::xml(&mut zip, &path, 32 << 20)?;
            if &path == target {
                let doc = Document::parse(&xml)?;
                if let Some((part, data)) =
                    charts::shift_drawing(&mut zip, &path, doc.root_element(), self.strict)?
                {
                    let edited = shift.drawing(&data)?;
                    if edited != data {
                        updates.insert(part, edited);
                    }
                }
            }
            let edited = shift.rewrite(&xml, &path == target, workbook)?;
            if edited != xml {
                updates.insert(path, edited);
            }
        }
        if seen.len() != paths.len() + 1 {
            return Err(invalid("missing worksheet part"));
        }
        drop(zip);
        let candidate: Arc<[u8]> = if updates.is_empty() {
            self.snapshot()
        } else {
            package::patch(&self.data, updates)?.into()
        };
        let model = Box::new(open(self.format, candidate.clone())?);
        let (model, bytes, report) = apply(self.format, &candidate, model, &[])?;
        if !report.unknown_functions.is_empty()
            || report.external_links_used > 0
            || report.requires_excel_recalc
            || !matches!(
                report.coverage,
                formualizer::workbook::SourceCalculationCoverage::Complete
            )
        {
            return Err(invalid(
                "structural edits require complete calculation coverage",
            ));
        }
        if !charts.is_empty() {
            let names: HashMap<_, _> = paths
                .keys()
                .map(|name| (name.to_lowercase(), name.clone()))
                .collect();
            let mut zip = ZipArchive::new(Cursor::new(bytes.as_slice()))?;
            let mut updates = HashMap::new();
            for path in charts {
                let xml = package::xml(&mut zip, &path, 4 << 20)?;
                let edited = charts::rewrite_chart(&xml, &names, &model.workbook, Some(&shift))?;
                if edited != xml {
                    updates.insert(path, edited);
                }
            }
            if !updates.is_empty() {
                let bytes: Arc<[u8]> = package::patch(&bytes, updates)?.into();
                let model = crate::Model::load(self.format, self.strict, bytes.clone())?;
                self.commit(model, bytes)?;
                return Ok(report);
            }
        }
        if candidate.as_ref() == self.bytes() {
            self.model = Some(crate::Model::Excel(book));
        } else {
            self.commit(crate::Model::Excel(model), bytes.into())?;
        }
        Ok(report)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn rows() -> Shift {
        Shift {
            sheet: "q1's data".to_owned(),
            axis: Axis::Row,
            index: 3,
            count: 2,
            delete: false,
        }
    }

    #[test]
    fn shared_followers_survive_deletion_of_the_origin() -> Result<()> {
        let xml = r#"<worksheet><sheetData><row r="3"><c r="B3"><f t="shared" si="1" ref="B3:B5">A3+$D$2</f></c></row><row r="5"><c r="B5"><f t="shared" si="1"/></c></row></sheetData></worksheet>"#;
        let delete = Shift {
            delete: true,
            ..rows()
        };
        assert_eq!(
            delete.rewrite(xml, true, false)?,
            r#"<worksheet><sheetData><row r="3"><c r="B3"><f>A3+$D$2</f></c></row></sheetData></worksheet>"#
        );
        assert!(
            delete
                .rewrite(&xml.replace("shared", "array"), true, false)
                .is_err()
        );
        Ok(())
    }

    #[test]
    fn calc_chain_inherits_sheet_identifiers_and_tracks_moved_cells() -> Result<()> {
        let xml = r#"<calcChain><c r="B5" i="2"/><c r="A3" i="7"/><c r="B7" l="1"/><c r="B8" i="2"/></calcChain>"#;
        assert_eq!(
            rows().chain(xml, 7)?,
            xml.replace("A3", "A5").replace("B7", "B9")
        );
        let delete = Shift {
            delete: true,
            ..rows()
        };
        assert!(delete.chain(xml, 7).is_err());
        Ok(())
    }

    #[test]
    fn frozen_pane_preserves_scroll_position_and_rejects_full_removal() -> Result<()> {
        let xml = r#"<worksheet><sheetViews><sheetView><pane ySplit="4" state="frozen" topLeftCell="B5"/></sheetView></sheetViews></worksheet>"#;
        assert_eq!(
            rows().rewrite(xml, true, false)?,
            xml.replace("B5", "B7").replace("\"4\"", "\"6\"")
        );
        let delete = Shift {
            delete: true,
            index: 1,
            count: 4,
            ..rows()
        };
        assert!(delete.rewrite(xml, true, false).is_err());
        Ok(())
    }

    #[test]
    fn references_are_tokens_not_substrings() -> Result<()> {
        let shift = rows();
        let original =
            r#"IF(A3="A3""B4",LOG10($A$3),SUM('Q1''s Data'!B$1:$D4,Other!A3:B4,Rate_A3,1E10))"#;
        let expected =
            r#"IF(A5="A3""B4",LOG10($A$5),SUM('Q1''s Data'!B$1:$D6,Other!A3:B4,Rate_A3,1E10))"#;
        assert_eq!(shift.formula(original, Some(true))?, expected);
        let spaced = "LOG10 (A3)+SUM('Q1''s Data'!B2 : 'Q1''s Data'!C4,2 : 5)";
        assert_eq!(
            shift.formula(spaced, Some(true))?,
            "LOG10 (A5)+SUM('Q1''s Data'!B2 : 'Q1''s Data'!C6,2 : 7)"
        );
        let remote = "SUM('Q1''s Data'!$3:7,3:7,A:C,Sheet3!$B5)";
        assert_eq!(
            shift.formula(remote, Some(false))?,
            "SUM('Q1''s Data'!$5:9,3:7,A:C,Sheet3!$B5)"
        );
        assert!(shift.formula("SUM(Sheet1:Sheet3!A1)", Some(true)).is_err());
        assert!(
            shift
                .formula("SUM([Book.xlsx]Data!A1)", Some(true))
                .is_err()
        );
        assert!(shift.formula("A1048576", Some(true)).is_err());
        Ok(())
    }

    #[test]
    fn deleted_references_and_intersecting_ranges() -> Result<()> {
        let shift = Shift {
            delete: true,
            ..rows()
        };
        assert_eq!(
            shift.formula("A3+'Q1''s Data'!B4", Some(true))?,
            "#REF!+#REF!"
        );
        assert_eq!(
            shift.formula("SUM(A3:B4,C$2:D3,E4:F6,H8:G2)", Some(true))?,
            "SUM(#REF!,C$2:D2,E3:F4,H6:G2)"
        );
        let shift = Shift {
            axis: Axis::Column,
            ..shift
        };
        assert_eq!(
            shift.formula("SUM($A:$D,$C:$F,2:3,$C$1)", Some(true))?,
            "SUM($A:$B,$C:$D,2:3,#REF!)"
        );
        Ok(())
    }
}
