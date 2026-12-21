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

struct Shift {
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
        let start = if a < self.index { a } else { a.max(end) - self.count };
        let last = if b < end { self.index - 1 } else { b - self.count };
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
            let qualified = bytes.get(i) == Some(&b'!');
            let applies = if qualified {
                let name = text[begin..i].trim_matches('\'').replace("''", "'");
                if name.contains([':', '[']) || text[..begin].ends_with(':') {
                    return Err(invalid("unsupported multi-sheet reference"));
                }
                i += 1;
                Some(name.to_lowercase() == self.sheet)
            } else {
                local
            };
            let start = if qualified { i } else { begin };
            if qualified {
                i = word_end(bytes, start);
            }
            if bytes.get(i) == Some(&b'(') {
                continue;
            }
            let first = Point::parse(&text[start..i]);
            if bytes.get(i) == Some(&b':') {
                let last = word_end(bytes, i + 1);
                if matches!(bytes.get(last), Some(b'!' | b'\'' | b':' | b'('))
                    || first.is_none()
                    || Point::parse(&text[i + 1..last]).is_none()
                {
                    return Err(invalid("unsupported range expression"));
                }
                i = last;
            } else if !matches!(first, Some(Point { shape: Shape::Cell, .. })) {
                continue;
            }
            if applies == Some(false) {
                continue;
            }
            let old = &text[start..i];
            let new = self.area(old)?;
            if new.as_deref() == Some(old) {
                continue;
            }
            if applies.is_none() {
                return Err(invalid("unscoped reference in a defined name"));
            }
            output.push_str(&text[copied..begin]);
            match new {
                Some(range) => {
                    output.push_str(&text[begin..start]);
                    output.push_str(&range);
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
        Some(Self { shape, at, col_lock: token.starts_with('$'), row_lock })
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
    let old = node.attribute_node(attr).ok_or_else(|| invalid("missing coordinate"))?;
    if old.value() != value {
        edits.push((old.range_value(), quick_xml::escape::escape(value).into_owned()));
    }
    Ok(())
}

impl Shift {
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
                let old = node.attribute("ref").ok_or_else(|| invalid("missing merged area"))?;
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
            "sheetProtection" => return Err(invalid("protected worksheet")),
            "tableParts" | "legacyDrawing" | "drawing" | "oleObjects" | "controls"
            | "scenarios" | "sortState" | "customSheetViews" | "protectedRanges"
            | "rowBreaks" | "colBreaks" | "dataConsolidate" | "extLst" | "cellWatches" => {
                return Err(invalid("cannot safely shift anchored objects or worksheet extensions"));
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
                let at = node.attribute("r").ok_or_else(|| invalid("cell missing address"))?;
                Address::parse(at)?;
                let Some(cell) = self.area(at)? else {
                    edits.push((node.range(), String::new()));
                    return Ok(true);
                };
                replace(node, "r", &cell, edits)?;
            }
            "dimension" | "autoFilter" | "hyperlink" => {
                let old = node.attribute("ref").ok_or_else(|| invalid("missing area"))?;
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

    fn rewrite(&self, xml: &str, target: bool, workbook: bool) -> Result<String> {
        let doc = Document::parse(xml)?;
        let root = doc.root_element();
        let names: Vec<_> = root.descendants().filter(|n| element(*n, "sheet"))
            .filter_map(|n| n.attribute("name")).collect();
        let mut edits = Vec::new();
        let mut skip = 0;
        let mut protected = false;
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
            if matches!(tag, "workbookProtection" | "sheetProtection") {
                protected = true;
            }
            if tag == "calcPr" && node.attribute("refMode") == Some("R1C1") {
                return Err(invalid("R1C1 structural edits are unsupported"));
            }
            if target && self.metadata(node, &mut edits)? {
                skip = node.range().end;
                continue;
            }
            if tag == "hyperlink" && !node.attributes().any(|a| a.name() == "id")
                && let Some(location) = node.attribute("location")
            {
                let new = self.formula(location, Some(target))?;
                replace(node, "location", &new, &mut edits)?;
            }
            if !matches!(tag, "f" | "definedName" | "formula" | "formula1" | "formula2") {
                continue;
            }
            if tag == "f" && (!matches!(node.attribute("t"), None | Some("normal"))
                || node.has_attribute("ref"))
            {
                return Err(invalid("shared, array or data table formula"));
            }
            if node.children().count() > 1 {
                return Err(invalid("mixed formula markup"));
            }
            let Some(text) = node.children().find(Node::is_text) else {
                continue;
            };
            let local = if workbook {
                node.attribute("localSheetId").and_then(|s| s.parse::<usize>().ok())
                    .and_then(|i| names.get(i)).map(|name| name.to_lowercase() == self.sheet)
            } else {
                Some(target)
            };
            let old = text.text().unwrap_or("");
            let new = self.formula(old, local)?;
            if old != new {
                edits.push((text.range(), quick_xml::escape::escape(&new).into_owned()));
            }
        }
        if protected && (workbook || !edits.is_empty()) {
            return Err(invalid("protected workbook or dependent sheet"));
        }
        splice(xml, edits)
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
        let shift = Shift { sheet: sheet.to_lowercase(), axis, index, count, delete };
        if !(1..=shift.limit()).contains(&index) || !(1..=100_000).contains(&count)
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
        let target = paths.get(sheet).ok_or_else(|| invalid("worksheet not found"))?;
        let parts: HashSet<_> = paths.values().map(String::as_str).collect();
        if parts.len() != paths.len() {
            return Err(invalid("ambiguous worksheet relationships"));
        }
        let mut updates = HashMap::new();
        let mut seen = HashSet::new();
        for i in 0..zip.len() {
            let path = zip.by_index_raw(i)?.name()?.into_owned();
            let lower = path.to_ascii_lowercase();
            if lower.ends_with("vbaproject.bin") || lower == "xl/calcchain.xml"
                || ["xl/pivotcache/", "xl/macrosheets/", "xl/tables/", "xl/charts/",
                    "xl/externallinks/", "xl/threadedcomments/", "xl/querytables/"]
                    .iter().any(|prefix| lower.starts_with(*prefix))
            {
                return Err(invalid("unsupported workbook dependencies for structural edit"));
            }
            let workbook = path == "xl/workbook.xml";
            if !workbook && !parts.contains(path.as_str()) {
                continue;
            }
            if !seen.insert(path.clone()) {
                return Err(invalid("duplicate worksheet part"));
            }
            let xml = package::xml(&mut zip, &path, 32 << 20)?;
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
        if !report.unknown_functions.is_empty() || report.external_links_used > 0
            || report.requires_excel_recalc
            || !matches!(report.coverage,
                formualizer::workbook::SourceCalculationCoverage::Complete)
        {
            return Err(invalid("structural edits require complete calculation coverage"));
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
        Shift { sheet: "q1's data".to_owned(), axis: Axis::Row, index: 3, count: 2, delete: false }
    }

    #[test]
    fn references_are_tokens_not_substrings() -> Result<()> {
        let shift = rows();
        let original = r#"IF(A3="A3""B4",LOG10($A$3),SUM('Q1''s Data'!B$1:$D4,Other!A3:B4,Rate_A3,1E10))"#;
        let expected = r#"IF(A5="A3""B4",LOG10($A$5),SUM('Q1''s Data'!B$1:$D6,Other!A3:B4,Rate_A3,1E10))"#;
        assert_eq!(shift.formula(original, Some(true))?, expected);
        let remote = "SUM('Q1''s Data'!$3:7,3:7,A:C,Sheet3!$B5)";
        assert_eq!(shift.formula(remote, Some(false))?, "SUM('Q1''s Data'!$5:9,3:7,A:C,Sheet3!$B5)");
        assert!(shift.formula("SUM(Sheet1:Sheet3!A1)", Some(true)).is_err());
        assert!(shift.formula("SUM([Book.xlsx]Data!A1)", Some(true)).is_err());
        assert!(shift.formula("A1048576", Some(true)).is_err());
        Ok(())
    }

    #[test]
    fn deleted_references_and_intersecting_ranges() -> Result<()> {
        let shift = Shift { delete: true, ..rows() };
        assert_eq!(shift.formula("A3+'Q1''s Data'!B4", Some(true))?, "#REF!+#REF!");
        assert_eq!(shift.formula("SUM(A3:B4,C$2:D3,E4:F6,H8:G2)", Some(true))?, "SUM(#REF!,C$2:D2,E3:F4,H6:G2)");
        let shift = Shift { axis: Axis::Column, ..shift };
        assert_eq!(shift.formula("SUM($A:$D,$C:$F,2:3,$C$1)", Some(true))?, "SUM($A:$B,$C:$D,2:3,#REF!)");
        Ok(())
    }
}
