//! Formualizer's preserving reader hydrates manual hidden rows, but rejects
//! reducers over active filters. Temporarily remove only the filter criteria
//! in a private copy. Apply their row mask to the calculation engine, leaving
//! every original formula (including dependent and cross-sheet views) intact.
use super::arrays::{cells, element, splice};
use super::*;
use formualizer::eval::engine::RowVisibilitySource;
use formualizer::workbook::IoError;
use roxmltree::Document;
use std::collections::BTreeSet;

struct Filter {
    sheet: String,
    path: String,
    original: String,
    placeholder: String,
    rows: BTreeSet<u32>,
}

pub(super) struct Projection {
    pub private: Arc<[u8]>,
    filters: Vec<Filter>,
}

impl Projection {
    pub fn load(data: Arc<[u8]>) -> Result<(Workbook, Option<Self>)> {
        let error = match load(data.clone()) {
            Ok(book) => return Ok((book, None)),
            Err(err)
                if matches!(
                    &err,
                    crate::Error::Excel(IoError::Unsupported { feature, .. })
                        if feature.starts_with("SUBTOTAL/AGGREGATE references a stored hidden row")
                ) =>
            {
                err
            }
            Err(err) => return Err(err),
        };
        let mut zip = ZipArchive::new(Cursor::new(&*data))?;
        let mut updates = HashMap::new();
        let mut filters = Vec::new();
        for (sheet, path) in sheets(&mut zip)? {
            let xml = package::xml(&mut zip, &path, 128 << 20)?;
            let doc = Document::parse(&xml)?;
            let root = doc.root_element();
            let Some(filter) = root.children().find(|&n| element(n, "autoFilter")) else {
                continue;
            };
            if !filter.children().any(|n| element(n, "filterColumn")) {
                continue;
            }
            let (rows, original) = layout::autofilter::filtered_rows(root, filter, &mut zip)?;
            let area = filter
                .attribute("ref")
                .ok_or_else(|| invalid("missing AutoFilter ref"))?;
            let ns = filter
                .tag_name()
                .namespace()
                .ok_or_else(|| invalid("missing AutoFilter namespace"))?;
            let placeholder = format!(r#"<autoFilter xmlns="{ns}" ref="{area}"/>"#);
            updates.insert(
                path.clone(),
                splice(&xml, vec![(filter.range(), placeholder.clone())])?,
            );
            filters.push(Filter {
                sheet,
                path,
                original,
                placeholder,
                rows,
            });
        }
        if filters.is_empty() {
            return Err(error);
        }
        let private: Arc<[u8]> = package::patch(&data, updates)?.into();
        let book = load(private.clone())?;
        Ok((book, Some(Self { private, filters })))
    }

    pub fn hydrate(&self, book: &mut Workbook) -> Result<()> {
        // engine_mut invalidates the preserving writer. Only the live view
        // uses it. Mutations always start from a fresh, preserving copy.
        let engine = book.engine_mut();
        for filter in &self.filters {
            let mut rows = filter.rows.iter().copied().peekable();
            while let Some(first) = rows.next() {
                let mut last = first;
                while rows.next_if_eq(&(last + 1)).is_some() {
                    last += 1;
                }
                engine
                    .set_rows_hidden(
                        &filter.sheet,
                        first,
                        last,
                        true,
                        RowVisibilitySource::Filter,
                    )
                    .map_err(|_| invalid("cannot hydrate filtered rows"))?;
            }
        }
        book.evaluate_all()?;
        Ok(())
    }

    pub fn restore(&self, data: &[u8]) -> Result<Vec<u8>> {
        let mut zip = ZipArchive::new(Cursor::new(data))?;
        let mut updates = HashMap::new();
        for filter in &self.filters {
            let xml = package::xml(&mut zip, &filter.path, 128 << 20)?;
            let doc = Document::parse(&xml)?;
            let node = doc
                .root_element()
                .children()
                .find(|&n| element(n, "autoFilter"))
                .ok_or_else(|| invalid("missing projected AutoFilter"))?;
            if &xml[node.range()] != filter.placeholder.as_str() {
                return Err(invalid("unexpected change to projected AutoFilter"));
            }
            updates.insert(
                filter.path.clone(),
                splice(&xml, vec![(node.range(), filter.original.clone())])?,
            );
        }
        package::patch(data, updates)
    }
}

pub(super) struct Refreshed {
    pub bytes: Vec<u8>,
    pub errors: usize,
}

// Visibility also changes ordinary dependents, e.g. =Sheet2!B7*2. Update
// scalar formula caches without invoking a writer on the hydrated engine.
pub(super) fn refresh(
    book: &Workbook,
    before: Option<&Workbook>,
    data: &[u8],
) -> Result<Refreshed> {
    let mut errors = 0;
    let mut zip = ZipArchive::new(Cursor::new(data))?;
    let mut updates = HashMap::new();
    for (sheet, path) in sheets(&mut zip)? {
        let xml = package::xml(&mut zip, &path, 128 << 20)?;
        let doc = Document::parse(&xml)?;
        let mut edits = Vec::new();
        for cell in cells(&doc) {
            let Some(f) = cell.children().find(|&n| element(n, "f")) else {
                continue;
            };
            let address = cell
                .attribute_node("r")
                .ok_or_else(|| invalid("missing formula address"))?;
            let pos = Address::parse(address.value())?;
            let current = book.get_value(&sheet, pos.row, pos.column);
            // The preserving writer calculated without the filter mask.
            // Count errors from the hydrated values, including dependents
            // and formulas without a publishable scalar cache.
            if matches!(&current, Some(Literal::Error(_))) {
                errors += 1;
            }
            if !matches!(f.attribute("t"), None | Some("normal" | "shared")) {
                continue;
            }
            let Some(cache) = cell.children().find(|&n| element(n, "v")) else {
                continue;
            };
            // Do not materialize caches invalidated by deferred calculation
            // (e.g. unknown array coverage), or touch unrelated formulas.
            if before.is_some_and(|old| old.get_value(&sheet, pos.row, pos.column) == current) {
                continue;
            }
            let (kind, raw) = match current {
                Some(Literal::Number(n)) if n.is_finite() => ("n", n.to_string()),
                Some(Literal::Int(n)) => ("n", n.to_string()),
                Some(Literal::Boolean(b)) => ("b", u8::from(b).to_string()),
                Some(Literal::Text(s))
                    if !s
                        .chars()
                        .any(|c| c.is_control() && !matches!(c, '\n' | '\r' | '\t')) =>
                {
                    ("str", s)
                }
                Some(Literal::Error(e)) => ("e", e.to_string()),
                _ => continue,
            };
            if cell.attribute("t").unwrap_or("n") != kind {
                if let Some(t) = cell.attribute_node("t") {
                    edits.push((t.range_value(), kind.to_owned()));
                } else {
                    let at = address.range().end;
                    edits.push((at..at, format!(r#" t="{kind}""#)));
                }
            }
            if cache.text() != Some(raw.as_str()) {
                let ns = cell
                    .tag_name()
                    .namespace()
                    .ok_or_else(|| invalid("missing formula namespace"))?;
                let span = cache.range();
                // XML normalizes literal CR to LF. Preserve carriage returns
                // as character references and keep valid line breaks and tabs.
                let escaped = quick_xml::escape::escape(&raw).replace('\r', "&#13;");
                edits.push((span, format!(r#"<v xmlns="{ns}">{escaped}</v>"#)));
            }
        }
        if !edits.is_empty() {
            updates.insert(path, splice(&xml, edits)?);
        }
    }
    Ok(Refreshed {
        bytes: package::patch(data, updates)?,
        errors,
    })
}
