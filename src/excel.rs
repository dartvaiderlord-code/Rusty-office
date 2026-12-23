//! Typed, rectangular writes and viewport reads. Coordinates are one-based A1.
mod arrays;
pub mod charts;
pub use charts::pictures;
mod compat;
pub mod pivot;
pub mod sort;
pub mod structure;
mod visibility;
pub(crate) use arrays::requires_excel_recalc;
pub mod layout;
use crate::{Format, Result, invalid, package};
use formualizer::{LiteralValue as Literal, Workbook, XlsxRecalculateOptions};
use serde::{Deserialize, Serialize};
use serde_json::{Value as Json, json};
use std::collections::{BTreeMap, HashMap, HashSet};
use std::io::Cursor;
use std::sync::Arc;
use zip::ZipArchive;

const ROWS: u32 = 1_048_576;
const COLS: u32 = 16_384;

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(untagged, deny_unknown_fields)]
pub enum Value {
    Number(f64),
    Text(String),
    Boolean(bool),
    Formula { formula: String },
    Clear,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Edit {
    pub sheet: String,
    pub at: String,
    pub values: Vec<Vec<Value>>,
}

#[derive(Debug, Serialize)]
pub struct Calculation {
    pub formulas: usize,
    pub errors: usize,
    /// Unavailable formula caches must be recalculated by a compatible host.
    pub requires_excel_recalc: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub deferred_reason: Option<String>,
    pub unknown_functions: BTreeMap<String, usize>,
    pub external_links_used: usize,
    pub caches_updated: usize,
    pub caches_invalidated: usize,
    pub coverage: formualizer::workbook::SourceCalculationCoverage,
    pub diagnostics: Vec<formualizer::workbook::SourceOperationSample>,
}

#[derive(Debug, Copy, Clone, PartialEq, Eq)]
pub struct Address {
    pub row: u32,
    pub column: u32,
}
impl Address {
    pub fn parse(s: &str) -> Result<Self> {
        let s = s.strip_prefix('$').unwrap_or(s);
        let letters = s.bytes().take_while(u8::is_ascii_alphabetic).count();
        if !(1..=3).contains(&letters) {
            return Err(invalid("invalid A1 column"));
        }
        let (col, row) = s.split_at(letters);
        let row = row.strip_prefix('$').unwrap_or(row);
        if row.starts_with('0') || !row.bytes().all(|c| c.is_ascii_digit()) {
            return Err(invalid("invalid A1 row"));
        }
        let row: u32 = row.parse().map_err(|_| invalid("invalid A1 row"))?;
        let column = col.bytes().fold(0u32, |n, c| {
            n * 26 + u32::from(c.to_ascii_uppercase() - b'A' + 1)
        });
        if row > ROWS || column > COLS {
            return Err(invalid("address outside Excel grid"));
        }
        Ok(Self { row, column })
    }
    fn offset(self, r: usize, c: usize) -> Result<Self> {
        if r >= (ROWS - self.row + 1) as usize || c >= (COLS - self.column + 1) as usize {
            return Err(invalid("range outside Excel grid"));
        }
        Ok(Self {
            row: self.row + r as u32,
            column: self.column + c as u32,
        })
    }
    fn a1(self) -> String {
        rust_xlsxwriter::utility::row_col_to_cell(self.row - 1, (self.column - 1) as u16)
    }
}

// The calculation engine accepts the XLSX workbook content type. Excel
// templates and macro-enabled containers use the same worksheet grammar.
// Adapt only this attribute in a private calculation copy. Never rename,
// deserialize or execute embedded VBA. Restore the class before commit.
fn workbook_type(bytes: &[u8], format: Format) -> Result<Vec<u8>> {
    let mime = match format {
        Format::Xlsx => {
            "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"
        }
        Format::Xltx => {
            "application/vnd.openxmlformats-officedocument.spreadsheetml.template.main+xml"
        }
        Format::Xlsm => "application/vnd.ms-excel.sheet.macroEnabled.main+xml",
        Format::Xltm => "application/vnd.ms-excel.template.macroEnabled.main+xml",
        _ => return Err(invalid("expected spreadsheet package")),
    };
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    let part = "[Content_Types].xml";
    let mut xml = package::xml(&mut zip, part, 4 << 20)?;
    let doc = roxmltree::Document::parse(&xml)?;
    let mut candidates = doc.root_element().children().filter(|n| {
        n.has_tag_name("Override") && n.attribute("PartName") == Some("/xl/workbook.xml")
    });
    let attr = candidates
        .next()
        .and_then(|n| n.attribute_node("ContentType"))
        .ok_or_else(|| invalid("missing workbook override"))?;
    if candidates.next().is_some() {
        return Err(invalid("ambiguous workbook override"));
    }
    xml.replace_range(attr.range_value(), mime);
    package::patch(bytes, HashMap::from([(part.to_owned(), xml)]))
}

pub(crate) struct Book {
    pub(crate) workbook: Workbook,
    projection: compat::Projection,
    visibility: Option<visibility::Projection>,
    editable_sheets: HashSet<String>,
    array_views: HashMap<String, arrays::View>,
}
pub(crate) fn open(format: Format, data: Arc<[u8]>) -> Result<Book> {
    let data = if format == Format::Xlsx {
        data
    } else {
        workbook_type(&data, Format::Xlsx)?.into()
    };
    let (projection, working) = compat::Projection::prepare(data)?;
    let (mut workbook, visibility) = visibility::Projection::load(working)?;
    if let Some(view) = &visibility {
        view.hydrate(&mut workbook)?;
    }
    Ok(Book {
        workbook,
        visibility,
        projection,
        editable_sheets: HashSet::new(),
        array_views: HashMap::new(),
    })
}

impl Book {
    pub(crate) fn authored_bytes(&self, data: &[u8]) -> Result<Vec<u8>> {
        if self.visibility.is_some() {
            Ok(visibility::refresh(&self.workbook, None, data)?.bytes)
        } else {
            Ok(self.workbook.to_preserved_xlsx_bytes()?.bytes)
        }
    }

    pub(crate) fn filter_caches(&self, before: &Self, data: Arc<[u8]>) -> Result<Arc<[u8]>> {
        if self.visibility.is_some() || before.visibility.is_some() {
            let refreshed = visibility::refresh(&self.workbook, Some(&before.workbook), &data)?;
            return Ok(refreshed.bytes.into());
        }
        Ok(data)
    }
}

pub(crate) fn load(data: Arc<[u8]>) -> Result<Workbook> {
    let mut workbook = Workbook::open_preserving(data, XlsxRecalculateOptions::workbook())?;
    workbook.evaluate_all()?;
    Ok(workbook)
}

fn cell_value(value: Literal) -> Json {
    match value {
        Literal::Empty => Json::Null,
        Literal::Int(n) => json!(n),
        Literal::Number(n) => json!(n),
        Literal::Boolean(b) => json!(b),
        Literal::Error(error) => json!({"error":error.to_string()}),
        Literal::Array(rows) => Json::Array(
            rows.into_iter()
                .map(|r| Json::Array(r.into_iter().map(cell_value).collect()))
                .collect(),
        ),
        other => Json::String(other.to_string()),
    }
}

pub fn range(book: &Workbook, sheet: &str, at: &str, rows: usize, columns: usize) -> Result<Json> {
    if !book.has_sheet(sheet) {
        return Err(invalid("unknown sheet"));
    }
    if rows == 0 || columns == 0 || rows.saturating_mul(columns) > 100_000 {
        return Err(invalid("invalid viewport size"));
    }
    let start = Address::parse(at)?;
    start.offset(rows - 1, columns - 1)?;
    let mut data = Vec::with_capacity(rows);
    for r in 0..rows {
        let mut line = Vec::with_capacity(columns);
        for c in 0..columns {
            let addr = start.offset(r, c)?;
            let value = book.get_value(sheet, addr.row, addr.column).map(cell_value);
            let formula = book.get_formula(sheet, addr.row, addr.column);
            line.push(json!({"value":value,"formula":formula}));
        }
        data.push(Json::Array(line));
    }
    Ok(Json::Array(data))
}

type Formulas = HashMap<String, HashMap<String, String>>;

fn stage(book: &mut Workbook, edits: &[Edit]) -> Result<Formulas> {
    let mut pending = Formulas::new();
    for edit in edits {
        let origin = Address::parse(&edit.at)?;
        let sheet = &edit.sheet;
        if !book.has_sheet(sheet) || !book.sheet_names().contains(sheet) {
            return Err(invalid(format!("unknown sheet: {sheet}")));
        }
        let width = edit.values.first().map_or(0, Vec::len);
        if width == 0 || edit.values.iter().any(|r| r.len() != width) {
            return Err(invalid("expected a non-empty rectangle"));
        }
        origin.offset(edit.values.len() - 1, width - 1)?;
        let mut rows = Vec::with_capacity(edit.values.len());
        for (r, row) in edit.values.iter().enumerate() {
            let mut cells = Vec::with_capacity(width);
            for (c, value) in row.iter().enumerate() {
                let addr = origin.offset(r, c)?;
                if let Some(map) = pending.get_mut(sheet) {
                    map.remove(&addr.a1());
                }
                cells.push(match value {
                    Value::Clear => Literal::Empty,
                    Value::Number(n) if n.is_finite() => Literal::Number(*n),
                    Value::Number(_) => return Err(invalid("non-finite cell value")),
                    Value::Boolean(b) => Literal::Boolean(*b),
                    Value::Text(s) => {
                        if s.encode_utf16().count() > 32767 {
                            return Err(invalid("cell text exceeds 32767 characters"));
                        }
                        Literal::Text(s.clone())
                    }
                    Value::Formula { formula } => {
                        let expr = formula.strip_prefix('=').unwrap_or(formula);
                        if expr.trim().is_empty()
                            || expr.encode_utf16().count() > 8192
                            || expr.contains('\0')
                        {
                            return Err(invalid("empty or oversized formula"));
                        }
                        pending
                            .entry(sheet.clone())
                            .or_default()
                            .insert(addr.a1(), expr.to_owned());
                        // Reserve through the preserving writer so merged cells,
                        // shared ranges and table headers get normal edit checks.
                        Literal::Number(0.0)
                    }
                });
            }
            rows.push(cells);
        }
        book.set_values(sheet, origin.row, origin.column, &rows)?;
    }
    pending.retain(|_, m| !m.is_empty());
    Ok(pending)
}

// Resolve workbook relationships by ID. Sheet order and sheetId are not file names.
fn sheets(zip: &mut package::Archive<'_>) -> Result<HashMap<String, String>> {
    Ok(sheet_index(zip)?.0)
}

pub(crate) fn chart_sheets(data: &[u8]) -> Result<Vec<String>> {
    let mut zip = ZipArchive::new(Cursor::new(data))?;
    let mut names: Vec<_> = sheet_parts(&mut zip, "/chartsheet")?
        .0
        .into_keys()
        .collect();
    names.sort();
    Ok(names)
}

fn sheet_index(zip: &mut package::Archive<'_>) -> Result<(HashMap<String, String>, bool)> {
    sheet_parts(zip, "/worksheet")
}

fn sheet_parts(
    zip: &mut package::Archive<'_>,
    kind: &str,
) -> Result<(HashMap<String, String>, bool)> {
    let book = package::xml(zip, "xl/workbook.xml", 8 << 20)?;
    let rels = package::xml(zip, "xl/_rels/workbook.xml.rels", 8 << 20)?;
    let doc = roxmltree::Document::parse(&book)?;
    let links = roxmltree::Document::parse(&rels)?;
    let mut targets = HashMap::new();
    for link in links
        .root_element()
        .children()
        .filter(|n| n.has_tag_name("Relationship"))
    {
        if link.attribute("Type").is_some_and(|s| s.ends_with(kind))
            && link.attribute("TargetMode") != Some("External")
            && let (Some(id), Some(path)) = (link.attribute("Id"), link.attribute("Target"))
        {
            let path = if let Some(s) = path.strip_prefix('/') {
                s.to_owned()
            } else {
                format!("xl/{path}")
            };
            targets.insert(id, path);
        }
    }
    let mut paths = HashMap::new();
    for node in doc
        .descendants()
        .filter(|n| n.has_tag_name("sheet") && n.parent().is_some_and(|p| p.has_tag_name("sheets")))
    {
        let id = node.attributes().find(|a| {
            a.name() == "id" && a.namespace().is_some_and(|s| s.ends_with("/relationships"))
        });
        if let (Some(name), Some(path)) = (
            node.attribute("name"),
            id.and_then(|id| targets.get(id.value())),
        ) {
            paths.insert(name.to_owned(), path.clone());
        }
    }
    let root = doc.root_element();
    let date1904 = root.children().any(|n| {
        n.has_tag_name("workbookPr")
            && n.tag_name().namespace() == root.tag_name().namespace()
            && matches!(n.attribute("date1904"), Some("1" | "true"))
    });
    Ok((paths, date1904))
}

/// Insert a formula immediately before the reserved numeric cache. All unrelated
/// spans remain untouched. Reopen and evaluate before any bytes can be published.
fn inject(data: &[u8], formulas: Formulas) -> Result<Vec<u8>> {
    let mut zip = ZipArchive::new(Cursor::new(data))?;
    let paths = sheets(&mut zip)?;
    let mut changes = HashMap::new();
    for (sheet, mut cells) in formulas {
        let path = paths
            .get(&sheet)
            .ok_or_else(|| invalid("worksheet relationship missing"))?;
        let original = package::xml(&mut zip, path, 128 << 20)?;
        let doc = roxmltree::Document::parse(&original)?;
        let ns = doc.root_element().tag_name().namespace();
        let mut out = String::with_capacity(original.len());
        let mut cursor = 0;
        for node in doc.descendants().filter(|n| {
            n.has_tag_name("c")
                && n.tag_name().namespace() == ns
                && n.parent().is_some_and(|r| {
                    r.has_tag_name("row") && r.parent().is_some_and(|p| p.has_tag_name("sheetData"))
                })
        }) {
            let Some(expr) = node.attribute("r").and_then(|addr| cells.remove(addr)) else {
                continue;
            };
            if !matches!(node.attribute("t"), None | Some("n"))
                || node.children().any(|n| n.has_tag_name("f"))
            {
                return Err(invalid("formula requires an ordinary numeric slot"));
            }
            let v = node
                .children()
                .find(|n| n.has_tag_name("v"))
                .ok_or_else(|| invalid("missing formula cache"))?;
            let start = v.range().start;
            let prefix = v
                .lookup_prefix(ns.unwrap_or_default())
                .map(|p| format!("{p}:"))
                .unwrap_or_default();
            let expr = expr
                .replace('&', "&amp;")
                .replace('<', "&lt;")
                .replace('>', "&gt;");
            out.push_str(&original[cursor..start]);
            out.push_str(&format!("<{prefix}f>{expr}</{prefix}f>"));
            cursor = start;
        }
        if !cells.is_empty() {
            return Err(invalid("formula destination not materialized"));
        }
        out.push_str(&original[cursor..]);
        changes.insert(path.clone(), out);
    }
    package::patch(data, changes)
}

// Formula evaluation has no knowledge of worksheet edit permissions.
// Check each edited sheet once per loaded model. A layout change, undo or
// redo reloads the package and invalidates the cache.
impl Book {
    fn check_access(&mut self, data: &[u8], edits: &[Edit]) -> Result<Option<Arc<[u8]>>> {
        if edits
            .iter()
            .all(|e| self.editable_sheets.contains(&e.sheet))
        {
            return Ok(None);
        }
        let mut zip = ZipArchive::new(Cursor::new(data))?;
        let paths = sheets(&mut zip)?;
        let mut updates = HashMap::new();
        for edit in edits {
            if self.editable_sheets.contains(&edit.sheet) {
                continue;
            }
            let path = paths
                .get(&edit.sheet)
                .ok_or_else(|| invalid("unknown worksheet"))?;
            let xml = package::xml(&mut zip, path, 128 << 20)?;
            // Fast path for large ordinary sheets. A literal in a text cell
            // only triggers XML inspection and cannot disable editing.
            let imported = self.visibility.is_none() && layout::autofilter::needs_mask(&xml);
            let tables = self.visibility.is_none() && xml.contains("tableParts");
            if imported || tables || xml.contains("sheetProtection") {
                let doc = roxmltree::Document::parse(&xml)?;
                let root = doc.root_element();
                if root.children().any(|n| {
                    n.has_tag_name("sheetProtection")
                        && n.tag_name().namespace() == root.tag_name().namespace()
                }) {
                    return Err(invalid("protected worksheet"));
                }
                if tables
                    && let Some((part, marked)) =
                        layout::tables::snapshot_import(&mut zip, path, root)
                {
                    updates.insert(part, marked);
                }
                if imported
                    && let Some(marked) = layout::autofilter::snapshot_import(root, &mut zip)
                {
                    updates.insert(path.clone(), marked);
                }
            }
            self.editable_sheets.insert(edit.sheet.clone());
        }
        if updates.is_empty() {
            Ok(None)
        } else {
            Ok(Some(package::patch(data, updates)?.into()))
        }
    }
}

pub(crate) fn apply(
    format: Format,
    data: &[u8],
    mut model: Box<Book>,
    edits: &[Edit],
) -> Result<(Box<Book>, Vec<u8>, Calculation)> {
    let marked = model.check_access(data, edits)?;
    if let Some(source) = &marked {
        // Only the first edit of an imported list needs a new preserving
        // source. Further edits reuse it, including the recorded row mask.
        let mut next = open(format, source.clone())?;
        next.editable_sheets = std::mem::take(&mut model.editable_sheets);
        *model = next;
    }
    let data = marked.as_deref().unwrap_or(data);
    let book = &mut model.workbook;
    if let Some(view) = &model.visibility {
        *book = load(view.private.clone())?;
    }
    let formulas = stage(book, edits)?;
    book.evaluate_all()?;
    let mut result = match book.to_preserved_xlsx_bytes() {
        Ok(result) => result,
        Err(formualizer::workbook::IoError::CalculationDeferred {
            reason:
                formualizer::workbook::CalculationDeferredReason::AffectedArrayCoverageUnverified,
            context,
        }) if formulas.is_empty() => {
            return arrays::preserve(format, data, edits, context);
        }
        Err(error) => return Err(error.into()),
    };
    if !formulas.is_empty() {
        let data = inject(&result.bytes, formulas)?;
        let (next, projected) = visibility::Projection::load(data.into())?;
        if projected.is_some() {
            model.visibility = projected;
        }
        *book = next;
        result = book.to_preserved_xlsx_bytes()?;
    }
    let mut report = Calculation {
        formulas: result.formula_cells,
        errors: result.summary.errors,
        requires_excel_recalc: false,
        deferred_reason: None,
        unknown_functions: result.summary.unknown_functions,
        external_links_used: result.external_links_used,
        caches_updated: result.cache_cells_changed,
        caches_invalidated: result.caches_invalidated,
        coverage: result.coverage,
        diagnostics: result.operation_diagnostics.samples,
    };
    let bytes = if let Some(view) = &mut model.visibility {
        view.private = result.bytes.into();
        let data = view.restore(&view.private)?;
        view.hydrate(book)?;
        let refreshed = visibility::refresh(book, None, &data)?;
        report.errors = refreshed.errors;
        refreshed.bytes
    } else {
        result.bytes
    };
    let bytes = model.projection.restore(bytes)?;
    let output = if format == Format::Xlsx {
        bytes
    } else {
        workbook_type(&bytes, format)?
    };
    if model.visibility.is_some() {
        report.requires_excel_recalc = requires_excel_recalc(&output)?;
    }
    let output = if report.requires_excel_recalc {
        output
    } else {
        charts::refresh_generated(output, &model.workbook)?
    };
    model.array_views.clear();
    Ok((model, output, report))
}
