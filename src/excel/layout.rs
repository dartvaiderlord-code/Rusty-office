//! Targeted edits to SpreadsheetML layout. Refuse ambiguous transformations
//! rather than rebuilding the workbook and discarding producer extensions.
pub mod autofilter;
pub mod clipboard;
pub mod print;
pub(crate) mod rename;
mod styles;
mod table_style;
pub(super) mod tables;
use super::{Address, sheets};
use crate::{Result, invalid, package};
use roxmltree::{Document, Node};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::HashMap;
use std::io::Cursor;
use std::ops::Range;
pub use table_style::borders::Line;
use zip::ZipArchive;

#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case", deny_unknown_fields)]
pub enum Change {
    TableOptions {
        name: String,
        range: String,
        style: Option<String>,
        row_stripes: Option<bool>,
        column_stripes: Option<bool>,
        first_column: Option<bool>,
        last_column: Option<bool>,
    },
    TableFilter {
        name: String,
        range: String,
        #[serde(default)]
        filters: Vec<autofilter::Filter>,
    },
    AutoFilter {
        range: Option<String>,
        #[serde(default)]
        filters: Vec<autofilter::Filter>,
    },
    PageSetup {
        setup: print::Setup,
    },
    PageBreaks {
        rows: Option<Vec<u32>>,
        columns: Option<Vec<u32>>,
    },
    Freeze {
        rows: u32,
        columns: u32,
    },
    Merge {
        range: String,
    },
    Unmerge {
        range: String,
    },
    Style {
        range: String,
        format: CellFormat,
    },
    Borders {
        range: String,
        left: Option<Box<Line>>,
        right: Option<Box<Line>>,
        top: Option<Box<Line>>,
        bottom: Option<Box<Line>>,
        inside_h: Option<Box<Line>>,
        inside_v: Option<Box<Line>>,
        diagonal_up: Option<Box<Line>>,
        diagonal_down: Option<Box<Line>>,
    },
    PatchStyle {
        range: String,
        format: Value,
    },
    TableStyle {
        range: String,
        header: bool,
        bands: bool,
        accent: String,
        stripe: String,
    },
    RowHeight {
        row: u32,
        points: f64,
    },
    ColumnWidth {
        column: u32,
        width: f64,
    },
}

#[derive(Default, Clone, Debug, Deserialize, serde::Serialize)]
#[serde(default, deny_unknown_fields)]
pub struct CellFormat {
    pub family: Option<String>,
    pub strike: bool,
    pub horizontal: Option<String>,
    pub vertical: Option<String>,
    pub rotation: Option<i16>,
    pub border: Option<String>,
    #[serde(skip_serializing_if = "std::collections::BTreeMap::is_empty")]
    pub edges: std::collections::BTreeMap<String, Line>,
    pub bold: bool,
    pub italic: bool,
    pub underline: bool,
    pub wrap: bool,
    pub color: Option<String>,
    pub fill: Option<String>,
    pub points: Option<f64>,
    pub number_format: u8,
    /// Custom SpreadsheetML code, independent of the workbook's local ID.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub number_format_code: Option<String>,
}

#[derive(Clone, Copy, PartialEq, Eq)]
struct Rect(Address, Address);
impl Rect {
    fn parse(s: &str) -> Result<Self> {
        let (a, b) = s.split_once(':').unwrap_or((s, s));
        let (a, b) = (Address::parse(a)?, Address::parse(b)?);
        if a.row > b.row || a.column > b.column {
            return Err(invalid("reversed range"));
        }
        Ok(Self(a, b))
    }
    fn contains(self, a: Address) -> bool {
        (self.0.row..=self.1.row).contains(&a.row)
            && (self.0.column..=self.1.column).contains(&a.column)
    }
    fn intersects(self, other: Self) -> bool {
        self.0.row <= other.1.row
            && other.0.row <= self.1.row
            && self.0.column <= other.1.column
            && other.0.column <= self.1.column
    }
}

fn child<'a>(parent: Node<'a, 'a>, name: &str) -> Option<Node<'a, 'a>> {
    parent
        .children()
        .find(|c| c.has_tag_name(name) && c.tag_name().namespace() == parent.tag_name().namespace())
}
fn require<'a>(parent: Node<'a, 'a>, name: &str) -> Result<Node<'a, 'a>> {
    child(parent, name).ok_or_else(|| invalid(format!("missing {name}")))
}
fn source<'a>(node: Node<'a, 'a>) -> &'a str {
    &node.document().input_text()[node.range()]
}
fn root<'a>(doc: &'a Document<'_>) -> Result<Node<'a, 'a>> {
    let n = doc.root_element();
    if n.default_namespace() != n.tag_name().namespace() {
        return Err(invalid(
            "layout editing requires the default SpreadsheetML namespace",
        ));
    }
    Ok(n)
}
fn opening_end(text: &str) -> Result<usize> {
    let mut quote = None;
    for (i, b) in text.bytes().enumerate() {
        match quote {
            Some(q) if b == q => quote = None,
            None if matches!(b, b'\'' | b'"') => quote = Some(b),
            None if b == b'>' => return Ok(i),
            _ => (),
        }
    }
    Err(invalid("missing start tag"))
}
// Attribute values passed here are validated numbers and flags only.
fn attributes(node: Node<'_, '_>, attrs: &[(&str, String)]) -> Result<String> {
    let text = source(node);
    let at = opening_end(text)?;
    let at = if text[..at].ends_with('/') {
        at - 1
    } else {
        at
    };
    let mut inserts = String::new();
    let mut edits = Vec::new();
    for (name, value) in attrs {
        if let Some(attr) = node.attribute_node(*name) {
            let r = attr.range_value();
            let start = node.range().start;
            edits.push((r.start - start..r.end - start, value.clone()));
        } else {
            inserts.push_str(&format!(" {name}=\"{value}\""));
        }
    }
    edits.push((at..at, inserts));
    splice(text, edits)
}
fn splice(xml: &str, mut edits: Vec<(Range<usize>, String)>) -> Result<String> {
    edits.sort_by_key(|(r, _)| r.start);
    let mut output = String::with_capacity(xml.len());
    let mut pos = 0;
    for (span, insert) in edits {
        if span.start < pos {
            return Err(invalid("overlapping layout edits"));
        }
        output.push_str(&xml[pos..span.start]);
        output.push_str(&insert);
        pos = span.end;
    }
    output.push_str(&xml[pos..]);
    Ok(output)
}

fn append(node: Node<'_, '_>, item: &str, count: Option<usize>) -> Result<String> {
    let mut tag = if let Some(n) = count {
        attributes(node, &[("count", n.to_string())])?
    } else {
        source(node).to_owned()
    };
    if tag.ends_with("/>") {
        let name = tag[1..].split([' ', '\t', '\n', '\r', '/']).next().unwrap();
        return Ok(format!("{}>{item}</{name}>", &tag[..tag.len() - 2]));
    }
    let pos = tag
        .rfind("</")
        .ok_or_else(|| invalid("cannot append to compact empty container"))?;
    tag.insert_str(pos, item);
    Ok(tag)
}

fn cells<'a>(root: Node<'a, 'a>) -> Result<impl Iterator<Item = Node<'a, 'a>>> {
    Ok(require(root, "sheetData")?
        .children()
        .filter(|n| n.has_tag_name("row"))
        .flat_map(|row| row.children().filter(|c| c.has_tag_name("c"))))
}
fn address(cell: Node<'_, '_>) -> Result<Address> {
    Address::parse(
        cell.attribute("r")
            .ok_or_else(|| invalid("expected explicit cell addresses"))?,
    )
}
fn merge(xml: &str, root: Node<'_, '_>, target: Rect, remove: bool) -> Result<String> {
    if target.0 == target.1 {
        return Err(invalid("cannot merge a single cell"));
    }
    let item = format!("<mergeCell ref=\"{}:{}\"/>", target.0.a1(), target.1.a1());
    if !remove {
        for cell in cells(root)? {
            let a = address(cell)?;
            if a != target.0 && target.contains(a) && cell.children().any(|n| n.is_element()) {
                return Err(invalid("merge would hide data"));
            }
        }
    }
    if let Some(group) = child(root, "mergeCells") {
        let mut refs = Vec::new();
        let mut found = false;
        for elem in group.children().filter(Node::is_element) {
            if !elem.has_tag_name("mergeCell") {
                return Err(invalid("unexpected merge extension"));
            }
            let bounds = Rect::parse(elem.attribute("ref").unwrap_or(""))?;
            if remove && bounds == target {
                found = true;
                continue;
            }
            if !remove && bounds.intersects(target) {
                return Err(invalid("overlapping merge"));
            }
            refs.push(source(elem));
        }
        if remove && !found {
            return Err(invalid("no such merge"));
        }
        if !remove {
            refs.push(&item);
        }
        let new = if refs.is_empty() {
            String::new()
        } else {
            format!(
                "<mergeCells count=\"{}\">{}</mergeCells>",
                refs.len(),
                refs.concat()
            )
        };
        return splice(xml, vec![(group.range(), new)]);
    }
    if remove {
        return Err(invalid("no such merge"));
    }
    // ECMA-376 CT_Worksheet particle order.
    let before = [
        "sheetData",
        "sheetCalcPr",
        "sheetProtection",
        "protectedRanges",
        "scenarios",
        "autoFilter",
        "sortState",
        "dataConsolidate",
        "customSheetViews",
    ];
    let at = root
        .children()
        .rfind(|n| before.contains(&n.tag_name().name()))
        .ok_or_else(|| invalid("missing sheetData"))?
        .range()
        .end;
    splice(
        xml,
        vec![(
            at..at,
            format!("<mergeCells count=\"1\">{item}</mergeCells>"),
        )],
    )
}

fn freeze(xml: &str, root: Node<'_, '_>, rows: u32, columns: u32) -> Result<String> {
    if rows >= super::ROWS || columns >= super::COLS {
        return Err(invalid("pane outside sheet"));
    }
    let view = require(require(root, "sheetViews")?, "sheetView")?;
    let pane = match (rows, columns) {
        (0, 0) => String::new(),
        _ => {
            let active = if rows == 0 {
                "topRight"
            } else if columns == 0 {
                "bottomLeft"
            } else {
                "bottomRight"
            };
            let top = Address {
                row: rows + 1,
                column: columns + 1,
            }
            .a1();
            format!(
                "<pane xSplit=\"{columns}\" ySplit=\"{rows}\" topLeftCell=\"{top}\" activePane=\"{active}\" state=\"frozen\"/><selection pane=\"{active}\" activeCell=\"{top}\" sqref=\"{top}\"/>"
            )
        }
    };
    let text = source(view);
    let end = opening_end(text)?;
    let replacement = if text[..end].ends_with('/') {
        format!("{}>{pane}</sheetView>", &text[..end - 1])
    } else {
        let at = view.range().start + end + 1;
        let mut edits = vec![(at..at, pane)];
        for c in view
            .children()
            .filter(|n| n.has_tag_name("pane") || n.has_tag_name("selection"))
        {
            edits.push((c.range(), String::new()));
        }
        return splice(xml, edits);
    };
    splice(xml, vec![(view.range(), replacement)])
}

// A row may carry its own height without any cells. Do not materialize A1,
// change the used range or renumber later rows in a sparse worksheet.
fn row_height(xml: &str, root: Node<'_, '_>, row: u32, points: f64) -> Result<String> {
    if !(1..=super::ROWS).contains(&row) || !(1.0..=409.).contains(&points) {
        return Err(invalid("invalid row or height"));
    }
    let data = require(root, "sheetData")?;
    let mut previous = 0;
    let mut target = None;
    let mut insert = None;
    for node in data.children().filter(Node::is_element) {
        if !node.has_tag_name("row") || node.tag_name().namespace() != data.tag_name().namespace() {
            return Err(invalid("unexpected element in sheetData"));
        }
        let index = autofilter::row_id(node)?;
        if index <= previous {
            return Err(invalid("expected distinct ascending rows"));
        }
        previous = index;
        if index == row {
            target = Some(node);
        } else if index > row {
            insert.get_or_insert(node.range().start);
        }
    }
    if let Some(node) = target {
        let tag = attributes(
            node,
            &[("ht", points.to_string()), ("customHeight", "1".into())],
        )?;
        return splice(xml, vec![(node.range(), tag)]);
    }
    if data.default_namespace() != data.tag_name().namespace() {
        return Err(invalid("expected default worksheet namespace"));
    }
    let tag = format!(r#"<row r="{row}" ht="{points}" customHeight="1"/>"#);
    if let Some(at) = insert {
        return splice(xml, vec![(at..at, tag)]);
    }
    splice(xml, vec![(data.range(), append(data, &tag, None)?)])
}

// AutoFit can update a whole rectangle. Split each existing column span
// once, carrying its style, visibility, outline and producer attributes.
fn column_widths(xml: &str, root: Node<'_, '_>, changes: &[Change]) -> Result<String> {
    let mut widths = std::collections::BTreeMap::new();
    for change in changes {
        let Change::ColumnWidth { column, width } = *change else {
            return Err(invalid("expected column width"));
        };
        if !(1..=super::COLS).contains(&column) || !(0.1..=255.).contains(&width) {
            return Err(invalid("invalid column or width"));
        }
        widths.insert(column, width);
    }
    let new_column =
        |i, width| format!(r#"<col min="{i}" max="{i}" width="{width}" customWidth="1"/>"#);
    let mut edits = Vec::new();
    let mut last = 0;
    let group = child(root, "cols");
    if let Some(cols) = group {
        if cols.default_namespace() != cols.tag_name().namespace() {
            return Err(invalid("expected default worksheet namespace"));
        }
        for col in cols.children().filter(Node::is_element) {
            if !col.has_tag_name("col") || col.tag_name().namespace() != cols.tag_name().namespace()
            {
                return Err(invalid("unexpected element in cols"));
            }
            let index = |k: &str| {
                col.attribute(k)
                    .and_then(|v| v.parse::<u32>().ok())
                    .ok_or_else(|| invalid("invalid column span"))
            };
            let (lo, hi) = (index("min")?, index("max")?);
            if lo <= last || hi < lo || hi > super::COLS {
                return Err(invalid("expected distinct ascending column ranges"));
            }
            last = hi;
            while let Some((&i, &width)) = widths.first_key_value()
                && i < lo
            {
                let at = col.range().start;
                edits.push((at..at, new_column(i, width)));
                widths.pop_first();
            }
            let mut start = lo;
            let mut replacement = String::new();
            let span =
                |a: u32, b: u32| attributes(col, &[("min", a.to_string()), ("max", b.to_string())]);
            while let Some((&i, &width)) = widths.first_key_value()
                && i <= hi
            {
                if start < i {
                    replacement += &span(start, i - 1)?;
                }
                replacement += &attributes(
                    col,
                    &[
                        ("min", i.to_string()),
                        ("max", i.to_string()),
                        ("width", width.to_string()),
                        ("customWidth", "1".into()),
                    ],
                )?;
                widths.pop_first();
                start = i + 1;
            }
            if start != lo {
                if start <= hi {
                    replacement += &span(start, hi)?;
                }
                edits.push((col.range(), replacement));
            }
        }
    }
    if !widths.is_empty() {
        let tail: String = widths.into_iter().map(|(i, w)| new_column(i, w)).collect();
        if let Some(cols) = group {
            if let Some(pos) = source(cols).rfind("</") {
                let at = cols.range().start + pos;
                edits.push((at..at, tail));
            } else {
                edits.push((cols.range(), append(cols, &tail, None)?));
            }
        } else {
            let at = require(root, "sheetData")?.range().start;
            edits.push((at..at, format!("<cols>{tail}</cols>")));
        }
    }
    splice(xml, edits)
}

fn rgb(s: &str) -> Result<String> {
    if s.len() != 6 || !s.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Err(invalid("expected six-digit RGB color"));
    }
    Ok(format!("FF{}", s.to_ascii_uppercase()))
}

pub(crate) fn apply(bytes: &[u8], sheet: &str, changes: &[Change]) -> Result<Vec<u8>> {
    if changes.is_empty() || changes.len() > 128 {
        return Err(invalid("expected 1 to 128 layout operations"));
    }
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    let path = sheets(&mut zip)?
        .remove(sheet)
        .ok_or_else(|| invalid("worksheet not found"))?;
    let mut xml = package::xml(&mut zip, &path, 32 << 20)?;
    let mut updates = HashMap::new();
    let mut pending = changes;
    while let Some((change, rest)) = pending.split_first() {
        let batch = pending;
        pending = rest;
        let doc = Document::parse(&xml)?;
        let root = root(&doc)?;
        if child(root, "sheetProtection").is_some() {
            return Err(invalid("protected worksheet"));
        }
        xml = match change {
            Change::TableOptions { .. } | Change::TableFilter { .. } => {
                if changes.len() != 1 {
                    return Err(invalid("change one Excel table at a time"));
                }
                let edits = tables::apply(&mut zip, &path, sheet, root, change)?;
                return package::patch(bytes, edits);
            }
            Change::AutoFilter { range, filters } => {
                if updates.contains_key("xl/workbook.xml") {
                    return Err(invalid("expected one filter change per transaction"));
                }
                let (worksheet, workbook) =
                    autofilter::apply(&mut zip, sheet, &xml, root, range.as_deref(), filters)?;
                updates.insert("xl/workbook.xml".to_owned(), workbook);
                worksheet
            }
            Change::PageSetup { setup } => print::setup(&xml, setup)?,
            Change::PageBreaks { rows, columns } => print::breaks(&xml, rows, columns)?,
            Change::Freeze { rows, columns } => freeze(&xml, root, *rows, *columns)?,
            Change::Merge { range } => {
                let area = Rect::parse(range)?;
                tables::check_range(&mut zip, &path, root, area)?;
                merge(&xml, root, area, false)?
            }
            Change::Unmerge { range } => merge(&xml, root, Rect::parse(range)?, true)?,
            Change::ColumnWidth { .. } => {
                let count = batch
                    .iter()
                    .take_while(|c| matches!(c, Change::ColumnWidth { .. }))
                    .count();
                pending = &batch[count..];
                column_widths(&xml, root, &batch[..count])?
            }
            Change::RowHeight { row, points } => row_height(&xml, root, *row, *points)?,
            Change::TableStyle { .. } | Change::Borders { .. } | Change::PatchStyle { .. } => {
                let name = "xl/styles.xml";
                let styles = match updates.remove(name) {
                    None => package::xml(&mut zip, name, 16 << 20)?,
                    Some(s) => s,
                };
                let (worksheet, styles) = match change {
                    Change::Borders { .. } => {
                        table_style::borders::apply(&xml, root, &styles, change)?
                    }
                    Change::PatchStyle { range, format } => {
                        table_style::patch::apply(&xml, root, &styles, Rect::parse(range)?, format)?
                    }
                    Change::TableStyle { range, .. } => {
                        tables::check_range(&mut zip, &path, root, Rect::parse(range)?)?;
                        table_style::apply(&xml, root, &styles, change)?
                    }
                    _ => unreachable!(),
                };
                updates.insert(name.to_owned(), styles);
                worksheet
            }
            Change::Style { range, format } => {
                let name = "xl/styles.xml";
                let styles = match updates.remove(name) {
                    None => package::xml(&mut zip, name, 16 << 20)?,
                    Some(s) => s,
                };
                let (styles, id) = styles::define(&styles, format)?;
                updates.insert(name.to_owned(), styles);
                styles::set(&xml, root, Rect::parse(range)?, |_| id)?
            }
        };
    }
    updates.insert(path, xml);
    package::patch(bytes, updates)
}

pub fn inspect(bytes: &[u8], sheet: &str) -> Result<Value> {
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    let (mut index, date1904) = super::sheet_index(&mut zip)?;
    let path = index
        .remove(sheet)
        .ok_or_else(|| invalid("worksheet not found"))?;
    let xml = package::xml(&mut zip, &path, 32 << 20)?;
    let doc = Document::parse(&xml)?;
    let root = doc.root_element();
    let mut merges = Vec::new();
    let mut columns = Vec::new();
    let mut rows = Vec::new();
    if let Some(group) = child(root, "mergeCells") {
        for node in group.children().filter(|n| n.has_tag_name("mergeCell")) {
            merges.push(node.attribute("ref"));
        }
    }
    if let Some(group) = child(root, "cols") {
        for node in group.children().filter(|n| n.has_tag_name("col")) {
            columns.push(json!({"first":node.attribute("min"),"last":node.attribute("max"),"width":node.attribute("width"),"hidden":node.attribute("hidden")}));
        }
    }
    for node in require(root, "sheetData")?
        .children()
        .filter(|n| n.has_tag_name("row") && (n.has_attribute("ht") || n.has_attribute("hidden")))
    {
        rows.push(json!({"row":node.attribute("r"),"height":node.attribute("ht"),"hidden":node.attribute("hidden")}));
    }
    let pane=child(root,"sheetViews").and_then(|g|child(g,"sheetView")).and_then(|v|child(v,"pane"))
        .map(|p|json!({"state":p.attribute("state"),"top_left":p.attribute("topLeftCell"),"rows":p.attribute("ySplit"),"columns":p.attribute("xSplit")}));
    Ok(
        json!({"print":print::inspect(root),"merges":merges,"columns":columns,"rows":rows,"pane":pane,
        "tables":tables::inspect(&mut zip,&path,root),"auto_filter":autofilter::inspect(root),"date1904":date1904,"protected":child(root,"sheetProtection").is_some(),
        "dimension":child(root,"dimension").and_then(|d|d.attribute("ref"))}),
    )
}

/// openpyxl emits an empty workbookProtection element even on a new,
/// unlocked workbook. Treat only empty or explicitly disabled settings as inert.
/// Keep refusing credentials, unknown settings and active locks.
pub(super) fn workbook_protected(workbook: Node<'_, '_>) -> bool {
    workbook
        .children()
        .filter(|n| n.has_tag_name("workbookProtection"))
        .any(|n| {
            n.children().any(|c| c.is_element())
                || n.attributes().any(|a| {
                    a.namespace().is_some()
                        || !matches!(a.name(), "lockStructure" | "lockWindows" | "lockRevision")
                        || !matches!(a.value(), "0" | "false")
                })
        })
}

/// Add a blank worksheet by extending the three package indexes. Existing
/// sheet IDs and relationship IDs remain stable, including chartsheets.
pub(crate) fn add_sheet(bytes: &[u8], name: &str) -> Result<Vec<u8>> {
    const BOOK: &str = "xl/workbook.xml";
    const RELS: &str = "xl/_rels/workbook.xml.rels";
    const TYPES: &str = "[Content_Types].xml";
    use crate::namespaces::{R_NORMAL, R_STRICT, SHEET};
    rust_xlsxwriter::Worksheet::new().set_name(name)?;
    if name.chars().any(|c| c.is_control()) {
        return Err(invalid("invalid sheet name"));
    }
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    let book = package::xml(&mut zip, BOOK, 8 << 20)?;
    let rels = package::xml(&mut zip, RELS, 8 << 20)?;
    let types = package::xml(&mut zip, TYPES, 4 << 20)?;
    let book_doc = Document::parse(&book)?;
    let rel_doc = Document::parse(&rels)?;
    let type_doc = Document::parse(&types)?;
    let workbook = root(&book_doc)?;
    if workbook_protected(workbook) {
        return Err(invalid("expected unprotected workbook"));
    }
    let (main, rel_ns) = match workbook.default_namespace() {
        Some(ns) if ns == SHEET.0 => (ns, R_STRICT),
        Some(ns) if ns == SHEET.1 => (ns, R_NORMAL),
        _ => return Err(invalid("unknown SpreadsheetML namespace")),
    };
    let group = require(workbook, "sheets")?;
    let mut max_id = 0u32;
    let key = name.to_lowercase();
    for sheet in group.children().filter(|n| n.has_tag_name("sheet")) {
        if sheet.attribute("name").unwrap_or("").to_lowercase() == key {
            return Err(invalid("duplicate sheet name"));
        }
        let id = sheet
            .attribute("sheetId")
            .unwrap_or("")
            .parse::<u32>()
            .map_err(|_| invalid("invalid sheetId"))?;
        max_id = max_id.max(id);
    }
    let id = max_id
        .checked_add(1)
        .ok_or_else(|| invalid("no sheet IDs available"))?;
    let mut number = 1;
    let path = loop {
        let path = format!("xl/worksheets/sheet{number}.xml");
        if zip.index_for_name(&path).is_none() {
            break path;
        }
        number += 1;
    };
    let links = root(&rel_doc)?;
    let link = format!("roSheet{id}");
    if links.children().any(|n| n.attribute("Id") == Some(&link)) {
        return Err(invalid("relationship ID in use"));
    }
    let name = name
        .replace('&', "&amp;")
        .replace('<', "&lt;")
        .replace('>', "&gt;")
        .replace('"', "&quot;");
    let sheet =
        format!("<sheet xmlns:r=\"{rel_ns}\" name=\"{name}\" sheetId=\"{id}\" r:id=\"{link}\"/>");
    let relationship = format!(
        "<Relationship Id=\"{link}\" Type=\"{rel_ns}/worksheet\" Target=\"{}\"/>",
        &path[3..]
    );
    let content_type = format!(
        "<Override PartName=\"/{path}\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
    );
    let mut updates = HashMap::new();
    for (part, xml, container, item) in [
        (BOOK, &book, group, sheet),
        (RELS, &rels, links, relationship),
        (TYPES, &types, root(&type_doc)?, content_type),
    ] {
        let updated = splice(
            xml,
            vec![(container.range(), append(container, &item, None)?)],
        )?;
        updates.insert(part.to_owned(), updated);
    }
    let worksheet = format!(
        "<worksheet xmlns=\"{main}\"><dimension ref=\"A1\"/><sheetViews><sheetView workbookViewId=\"0\"/></sheetViews><sheetData/></worksheet>"
    );
    package::patch_with_new_part(bytes, updates, Some((&path, &worksheet)))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::Session;
    use clipboard::Mode;

    #[test]
    fn workbook_calendar_survives_style_changes() -> Result<()> {
        let session = Session::new_excel(&[])?;
        assert_eq!(inspect(session.bytes(), "Sheet1")?["date1904"], false);
        let mut zip = ZipArchive::new(Cursor::new(session.bytes()))?;
        let path = "xl/workbook.xml";
        let xml = package::xml(&mut zip, path, 8 << 20)?;
        let doc = Document::parse(&xml)?;
        let root = root(&doc)?;
        let mut changes = Vec::new();
        if let Some(props) = child(root, "workbookPr") {
            let tag = attributes(props, &[("date1904", "true".into())])?;
            changes.push((props.range(), tag));
        } else {
            let pos = root.range().start + opening_end(source(root))? + 1;
            changes.push((pos..pos, "<workbookPr date1904=\"1\"/>".into()));
        }
        let replacements = HashMap::from([(path.to_owned(), splice(&xml, changes)?)]);
        let bytes = package::patch(session.bytes(), replacements)?;
        let changed = apply(
            &bytes,
            "Sheet1",
            &[Change::Style {
                range: "B3".into(),
                format: CellFormat {
                    number_format: 14,
                    ..CellFormat::default()
                },
            }],
        )?;
        assert_eq!(inspect(&changed, "Sheet1")?["date1904"], true);
        Ok(())
    }

    #[test]
    fn custom_number_formats_cross_workbooks_without_reusing_foreign_ids() -> Result<()> {
        let mut source = Session::new_excel(&[])?;
        let mut target = Session::new_excel(&[])?;
        let style = |at: &str, code: &str| Change::Style {
            range: at.to_owned(),
            format: CellFormat {
                number_format_code: Some(code.to_owned()),
                ..CellFormat::default()
            },
        };
        let code = "0.00 \"A&B\"";
        let other = "yyyy-mm-dd";
        source.change_layout("Sheet1", &[style("A1", code), style("B1", code)])?;
        target.change_layout("Sheet1", &[style("A1", other)])?;
        let clip = source.copy_range("Sheet1", "A1", 1, 2)?;
        target.paste_range("Sheet1", "B1", clip, Mode::Formats)?;
        let mut restored = Session::from_bytes(target.snapshot())?;
        let clip = restored.copy_range("Sheet1", "A1", 1, 3)?;
        let format = clip.formatting.unwrap();
        let ids = &format.ids[0];
        let get = |id: usize| {
            format.palette[&id.to_string()]
                .number_format_code
                .as_deref()
        };
        assert_eq!(get(ids[0]), Some(other));
        assert_eq!(get(ids[1]), Some(code));
        assert_eq!(ids[1], ids[2]);
        let before = restored.snapshot();
        for bad in ["", "broken\0format", &"0".repeat(255)] {
            let result = restored.change_layout("Sheet1", &[style("A1", bad)]);
            assert!(result.is_err());
            assert_eq!(restored.bytes(), &*before);
        }
        Ok(())
    }
}
