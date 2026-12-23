//! Stable vertical sort. Move original cell XML, including styles and rich
//! strings, then calculate the resulting workbook before committing it.
use super::*;
use layout::clipboard::references::translate;
use roxmltree::{Document, Node};
use std::cmp::Ordering;
use std::ops::Range;

/// One priority in a vertical sort. Columns use absolute worksheet numbers,
/// starting with 1 for A even when the selection begins in a later column.
#[derive(Debug, Clone, Copy, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct SortLevel {
    pub column: u32,
    pub descending: bool,
}

#[derive(Clone, Copy, PartialEq)]
struct Area(Address, Address);

impl Area {
    fn parse(text: &str) -> Result<Self> {
        let (start, end) = text.split_once(':').unwrap_or((text, text));
        let (a, b) = (Address::parse(start)?, Address::parse(end)?);
        if a.row > b.row || a.column > b.column {
            return Err(invalid("reversed sort bounds"));
        }
        Ok(Self(a, b))
    }

    fn overlaps(self, other: Self) -> bool {
        self.0.row <= other.1.row
            && other.0.row <= self.1.row
            && self.0.column <= other.1.column
            && other.0.column <= self.1.column
    }

    fn check(&self, root: Node<'_, '_>) -> Result<()> {
        if root.default_namespace() != root.tag_name().namespace() {
            return Err(invalid("sorting requires the default worksheet namespace"));
        }
        for item in root.children().filter(Node::is_element) {
            match item.tag_name().name() {
                "sheetProtection" => return Err(invalid("protected worksheet")),
                "tableParts" | "legacyDrawing" | "drawing" | "oleObjects" | "controls"
                | "scenarios" | "sortState" | "customSheetViews" | "protectedRanges" => {
                    return Err(invalid("cannot safely reorder worksheet objects or tables"));
                }
                "autoFilter" => {
                    let mut area = Self::parse(item.attribute("ref").unwrap_or(""))?;
                    if area.overlaps(*self) {
                        area.0.row += 1;
                        if area != *self || item.children().any(|n| n.is_element()) {
                            return Err(invalid(
                                "clear the AutoFilter or select all its data rows",
                            ));
                        }
                    }
                }
                "mergeCells" => {
                    for group in item.children().filter(Node::is_element) {
                        if Self::parse(group.attribute("ref").unwrap_or(""))?.overlaps(*self) {
                            return Err(invalid("cannot sort merged cells"));
                        }
                    }
                }
                _ => {}
            }
        }
        Ok(())
    }

    // Hyperlinks are anchored in a separate worksheet collection. Change
    // only the source cell's ref, keeping the target, tooltip and r:id.
    fn move_links(&self, root: Node<'_, '_>, order: &[u32], changes: &mut Changes) -> Result<()> {
        let mut destinations = vec![0; order.len()];
        for (dst, &src) in (self.0.row..).zip(order) {
            destinations[(src - self.0.row) as usize] = dst;
        }
        for link in root
            .children()
            .filter(|n| n.has_tag_name("hyperlinks"))
            .flat_map(|group| group.children().filter(Node::is_element))
        {
            let attr = link
                .attribute_node("ref")
                .ok_or_else(|| invalid("missing hyperlink range"))?;
            let span = Self::parse(attr.value())?;
            if !self.overlaps(span) {
                continue;
            }
            if !link.has_tag_name("hyperlink") || span.0 != span.1 {
                return Err(invalid("cannot sort a multi-cell hyperlink"));
            }
            let row = destinations[(span.0.row - self.0.row) as usize];
            if row != span.0.row {
                changes.push((attr.range_value(), Address { row, ..span.0 }.a1()));
            }
        }
        Ok(())
    }
}

enum Key {
    Number(f64),
    Text(String),
    Logical(bool),
    Blank,
}

impl Key {
    fn read(
        cell: Node<'_, '_>,
        book: &Workbook,
        sheet: &str,
        pos: Address,
        case_sensitive: bool,
    ) -> Result<Self> {
        let formula = cell.children().any(|n| n.has_tag_name("f"));
        let raw = cell
            .children()
            .find(|n| n.has_tag_name("v"))
            .and_then(|n| n.text());
        // Dates and times stored as numeric serials retain their original
        // epoch and style. Never parse formatted display strings as numbers.
        if !formula && matches!(cell.attribute("t"), None | Some("n")) {
            return match raw {
                None => Ok(Self::Blank),
                Some(text) => text
                    .parse::<f64>()
                    .ok()
                    .filter(|n| n.is_finite())
                    .map(Self::Number)
                    .ok_or_else(|| invalid("invalid numeric sort key")),
            };
        }
        match book.get_value(sheet, pos.row, pos.column) {
            Some(Literal::Boolean(b)) => Ok(Self::Logical(b)),
            Some(Literal::Text(t)) if !t.is_empty() => Ok(Self::Text(if case_sensitive {
                t
            } else {
                t.to_lowercase()
            })),
            Some(Literal::Text(_) | Literal::Empty) => Ok(Self::Blank),
            Some(value) => value
                .as_serial_number_for(book.engine().config.date_system)
                .filter(|n| n.is_finite())
                .map(Self::Number)
                .ok_or_else(|| invalid("sort key must be a scalar without calculation errors")),
            None if !formula && raw.is_none() => Ok(Self::Blank),
            None => Err(invalid("missing value for sort key")),
        }
    }

    fn compare(&self, other: &Self, descending: bool) -> Ordering {
        use Key::*;
        let order = match (self, other) {
            (Blank, Blank) => return Ordering::Equal,
            (Blank, _) => return Ordering::Greater,
            (_, Blank) => return Ordering::Less,
            (Number(a), Number(b)) => a.partial_cmp(b).unwrap_or(Ordering::Equal),
            (Text(a), Text(b)) => a.cmp(b),
            (Logical(a), Logical(b)) => a.cmp(b),
            (Number(_), _) | (Text(_), Logical(_)) => Ordering::Less,
            _ => Ordering::Greater,
        };
        if descending { order.reverse() } else { order }
    }
}

type Changes = Vec<(Range<usize>, String)>;

fn splice(xml: &str, mut changes: Changes) -> Result<String> {
    changes.sort_by_key(|(span, _)| span.start);
    let mut result = String::with_capacity(xml.len());
    let mut cursor = 0;
    for (span, value) in changes {
        if span.start < cursor {
            return Err(invalid("overlapping sort changes"));
        }
        result.push_str(&xml[cursor..span.start]);
        result.push_str(&value);
        cursor = span.end;
    }
    result.push_str(&xml[cursor..]);
    Ok(result)
}

fn moved(xml: &str, cell: Node<'_, '_>, from: Address, row: u32) -> Result<String> {
    let span = cell.range();
    let at = cell
        .attribute_node("r")
        .ok_or_else(|| invalid("missing cell address"))?
        .range_value();
    let to = Address { row, ..from };
    let mut changes = vec![(at.start - span.start..at.end - span.start, to.a1())];
    if let Some(f) = cell.children().find(|n| n.has_tag_name("f")) {
        let expression = f.text().ok_or_else(|| invalid("missing formula"))?;
        if f.children().count() != 1 || expression.contains(['[', ']']) {
            return Err(invalid("unsupported structured or external formula"));
        }
        let shifted = translate(expression, from, to)?;
        if shifted.contains("#REF!") || shifted.encode_utf16().count() > 8192 {
            return Err(invalid("formula would move out of the worksheet"));
        }
        let text = f
            .first_child()
            .ok_or_else(|| invalid("empty formula"))?
            .range();
        let escaped = shifted
            .replace('&', "&amp;")
            .replace('<', "&lt;")
            .replace('>', "&gt;");
        changes.push((text.start - span.start..text.end - span.start, escaped));
    }
    splice(&xml[span], changes)
}

struct Row<'a> {
    node: Node<'a, 'a>,
    cells: Vec<(Address, Node<'a, 'a>)>,
    insert: usize,
}

// A chain remains valid when each formula still has its original expression
// at its original address. This is common for filled-down calculated columns.
fn formula_layout<'a>(doc: &'a Document<'_>) -> Result<Vec<(&'a str, &'a str)>> {
    doc.descendants()
        .filter(|n| n.has_tag_name("f"))
        .map(|f| {
            let address = f
                .parent()
                .and_then(|n| n.attribute("r"))
                .ok_or_else(|| invalid("missing formula address"))?;
            let text = match f.text() {
                Some(text) => text,
                None if f.attribute("t") == Some("shared") => "",
                None => return Err(invalid("empty formula")),
            };
            Ok((address, text))
        })
        .collect()
}

// Keep row-level properties at their physical coordinates. An initially
// missing row can receive data. No cells outside the rectangle are replaced.
fn reorder(
    doc: &Document<'_>,
    area: Area,
    book: &Workbook,
    sheet: &str,
    levels: &[SortLevel],
    case_sensitive: bool,
) -> Result<String> {
    let xml = doc.input_text();
    let root = doc.root_element();
    area.check(root)?;
    let data = root
        .children()
        .find(|n| n.has_tag_name("sheetData"))
        .ok_or_else(|| invalid("missing sheetData"))?;
    let first = area.0.row;
    let last = area.1.row;
    let mut order: Vec<_> = (first..=last).collect();
    let mut by_column = vec![None; (area.1.column - area.0.column + 1) as usize];
    for (priority, level) in levels.iter().enumerate() {
        by_column[(level.column - area.0.column) as usize] = Some(priority);
    }
    // Unique keys within the selected columns bound this matrix by the
    // existing 100,000-cell limit, even with 64 levels and sparse rows.
    let offset = |row: u32| (row - first) as usize * levels.len();
    let mut keys: Vec<_> = (0..order.len() * levels.len())
        .map(|_| Key::Blank)
        .collect();
    let mut rows = BTreeMap::new();
    let mut after = xml[data.range()]
        .rfind("</")
        .map(|offset| data.range().start + offset);
    let mut previous = 0;
    let mut bytes = 0usize;
    for node in data.children().filter(|n| n.has_tag_name("row")) {
        let row: u32 = node
            .attribute("r")
            .and_then(|s| s.parse().ok())
            .ok_or_else(|| invalid("missing row index"))?;
        if row <= previous || row > ROWS {
            return Err(invalid("invalid row order"));
        }
        previous = row;
        if row > last {
            after = Some(node.range().start);
            break;
        }
        if row < first {
            continue;
        }
        if ["hidden", "collapsed", "customFormat"]
            .iter()
            .any(|&attr| matches!(node.attribute(attr), Some("1" | "true")))
            || node.has_attribute("s")
            || node.has_attribute("outlineLevel")
        {
            return Err(invalid("cannot sort hidden, grouped or row-formatted data"));
        }
        let mut cells = vec![];
        let mut insert = None;
        let mut prev = 0;
        for cell in node.children().filter(Node::is_element) {
            if !cell.has_tag_name("c") {
                return Err(invalid("unexpected row extension"));
            }
            let pos = Address::parse(cell.attribute("r").unwrap_or(""))?;
            if pos.row != row || pos.column <= prev {
                return Err(invalid("invalid cell order"));
            }
            prev = pos.column;
            if pos.column < area.0.column {
                continue;
            }
            insert.get_or_insert(cell.range().start);
            if pos.column > area.1.column {
                continue;
            }
            if cell.has_attribute("cm")
                || cell.has_attribute("vm")
                || cell.children().any(|n| n.has_tag_name("extLst"))
            {
                return Err(invalid("cannot move cell metadata or extensions"));
            }
            if let Some(priority) = by_column[(pos.column - area.0.column) as usize] {
                let key = Key::read(cell, book, sheet, pos, case_sensitive)?;
                if let Key::Text(s) = &key {
                    bytes += s.len();
                    if bytes > 16 << 20 {
                        return Err(invalid("sort keys exceed 16 MiB"));
                    }
                }
                keys[offset(row) + priority] = key;
            }
            cells.push((pos, cell));
        }
        let end = xml[node.range()]
            .rfind("</")
            .map(|i| node.range().start + i);
        rows.insert(
            row,
            Row {
                node,
                cells,
                insert: insert.or(end).unwrap_or(node.range().end - 2),
            },
        );
    }
    order.sort_by(|&a, &b| {
        for (priority, level) in levels.iter().enumerate() {
            let cmp =
                keys[offset(a) + priority].compare(&keys[offset(b) + priority], level.descending);
            if cmp != Ordering::Equal {
                return cmp;
            }
        }
        Ordering::Equal
    });
    let mut changes = vec![];
    if root.children().any(|n| n.has_tag_name("hyperlinks")) {
        area.move_links(root, &order, &mut changes)?;
    }
    for (dst, src) in (first..=last).zip(order) {
        if dst == src {
            continue;
        }
        let mut incoming = String::new();
        if let Some(input) = rows.get(&src) {
            for &(pos, cell) in &input.cells {
                incoming.push_str(&moved(xml, cell, pos, dst)?);
            }
        }
        if let Some(target) = rows.get(&dst) {
            if let Some(spans) = target.node.attribute_node("spans") {
                changes.push((spans.range(), String::new()));
            }
            if xml[target.node.range()].ends_with("/>") {
                if !incoming.is_empty() {
                    let end = target.node.range().end;
                    changes.push((end - 2..end, format!(">{incoming}</row>")));
                }
            } else {
                changes.push((target.insert..target.insert, incoming));
                for (_, cell) in &target.cells {
                    changes.push((cell.range(), String::new()));
                }
            }
        } else if !incoming.is_empty() {
            let at = rows
                .range(dst..)
                .next()
                .map(|(_, r)| r.node.range().start)
                .or(after)
                .ok_or_else(|| invalid("missing sort insertion point"))?;
            changes.push((at..at, format!("<row r=\"{dst}\">{incoming}</row>")));
        }
    }
    if !changes.is_empty()
        && let Some(dim) = root
            .children()
            .find(|n| n.has_tag_name("dimension"))
            .and_then(|n| n.attribute_node("ref"))
    {
        let mut all = Area::parse(dim.value())?;
        all.0.row = all.0.row.min(first);
        all.1.row = all.1.row.max(last);
        changes.push((dim.range_value(), format!("{}:{}", all.0.a1(), all.1.a1())));
    }
    splice(xml, changes)
}

impl crate::Session {
    /// Sort data rows by one absolute, one-based worksheet column. The
    /// optional header is the first row of the supplied A1 rectangle.
    pub fn sort_range(
        &mut self,
        sheet: &str,
        range: &str,
        column: u32,
        header: bool,
        descending: bool,
    ) -> Result<Calculation> {
        self.sort_range_by(
            sheet,
            range,
            &[SortLevel { column, descending }],
            header,
            false,
        )
    }

    /// Sort once, using later levels to break ties. Cells with missing keys
    /// follow populated ones in either direction. A single undo restores all
    /// levels, the previous formatting and the original hyperlink anchors.
    pub fn sort_range_by(
        &mut self,
        sheet: &str,
        range: &str,
        levels: &[SortLevel],
        header: bool,
        case_sensitive: bool,
    ) -> Result<Calculation> {
        let mut area = Area::parse(range)?;
        area.0.row += u32::from(header);
        let mut seen = HashSet::new();
        if !(1..=64).contains(&levels.len())
            || levels.iter().any(|level| {
                !(area.0.column..=area.1.column).contains(&level.column)
                    || !seen.insert(level.column)
            })
        {
            return Err(invalid(
                "select 1 to 64 distinct sort columns within the range",
            ));
        }
        if area.0.row >= area.1.row
            || u64::from(area.1.row - area.0.row + 1) * u64::from(area.1.column - area.0.column + 1)
                > 100_000
        {
            return Err(invalid(
                "sort requires 2 or more rows within 100000 data cells",
            ));
        }
        let crate::Model::Excel(book) = self.begin()? else {
            return Err(invalid("expected an Excel workbook"));
        };
        if requires_excel_recalc(&self.data)? || book.visibility.is_some() {
            return Err(invalid(
                "cannot sort while calculation or row visibility is unresolved",
            ));
        }
        let mut zip = ZipArchive::new(Cursor::new(&*self.data))?;
        let path = sheets(&mut zip)?
            .remove(sheet)
            .ok_or_else(|| invalid("unknown sheet"))?;
        let xml = package::xml(&mut zip, &path, 32 << 20)?;
        let doc = Document::parse(&xml)?;
        let chain = zip.index_for_name("xl/calcChain.xml").is_some();
        drop(zip);
        let expanded =
            structure::expand_groups(doc.root_element(), |a, b| area.overlaps(Area(a, b)))?;
        // The calculation engine may not expose every imported follower as an
        // independent formula. Resolve the sort keys from the working copy.
        let working = if let Some(content) = &expanded {
            let bytes =
                package::patch(&self.data, HashMap::from([(path.clone(), content.clone())]))?;
            Some(open(self.format, bytes.into())?)
        } else {
            None
        };
        let doc = match expanded.as_deref() {
            Some(content) => Document::parse(content)?,
            None => doc,
        };
        let source = working.as_ref().unwrap_or(&book);
        let sorted = reorder(&doc, area, &source.workbook, sheet, levels, case_sensitive)?;
        let changed = sorted != doc.input_text();
        drop(working);
        if chain && changed && formula_layout(&doc)? != formula_layout(&Document::parse(&sorted)?)?
        {
            return Err(invalid("sort would change a stored calculation chain"));
        }
        drop(doc);
        // Reopening, as for formula insertion, rebuilds dependency addresses
        // and makes external dependents of the sorted cells recalculate too.
        let candidate = if changed {
            package::patch(&self.data, HashMap::from([(path, sorted)]))?.into()
        } else {
            self.snapshot()
        };
        let model = Box::new(open(self.format, candidate.clone())?);
        let (model, bytes, report) = apply(self.format, &candidate, model, &[])?;
        if report.errors > 0
            || !report.unknown_functions.is_empty()
            || report.external_links_used > 0
            || report.requires_excel_recalc
            || !matches!(
                report.coverage,
                formualizer::workbook::SourceCalculationCoverage::Complete
            )
        {
            return Err(invalid(
                "sort requires a complete calculation without errors or external data",
            ));
        }
        if candidate.as_ref() == self.bytes() {
            self.model = Some(crate::Model::Excel(book));
        } else {
            self.commit(crate::Model::Excel(model), bytes.into())?;
        }
        Ok(report)
    }
}
