//! Reversible projection for the calculation reader. Map namespaces,
//! relationship types and supported table-based names. Never substitute arbitrary
//! strings in a worksheet (they could be user data or formula literals).
use crate::namespaces;
use crate::{Result, invalid, package, recovery::digest};
use std::collections::HashMap;
use std::io::Cursor;
use std::sync::Arc;
use zip::ZipArchive;

const BOOK: &str = "xl/workbook.xml";
const STRICT: &str = namespaces::SHEET.0;
const X14: &str = "http://schemas.microsoft.com/office/spreadsheetml/2009/9/main";

fn map_namespaces(text: &str, relationships: bool, reverse: bool) -> Result<Option<String>> {
    namespaces::map(text, relationships, reverse, namespaces::SHEET)
}

// Some Excel producers include an empty x14:workbookPr marker in an
// extension. It carries no calculation settings. Keep the original metadata
// for publication and exclude only that specific empty element from evaluation.
fn metadata(xml: &str) -> Result<(bool, Option<String>)> {
    let doc = roxmltree::Document::parse(xml)?;
    let strict = doc.root_element().tag_name().namespace() == Some(STRICT);
    let mut projected = None;
    for marker in doc.descendants().filter(|n| {
        n.has_tag_name((X14, "workbookPr"))
            && n.attributes().len() == 0
            && !n.has_children()
            && n.parent().is_some_and(|p| {
                p.has_tag_name("ext")
                    && p.attribute("uri") == Some("{79F54976-1DA5-4618-B147-4CDE4B953A38}")
            })
    }) {
        if projected.is_some() {
            return Err(invalid("ambiguous workbook extensions"));
        }
        let mut copy = xml.to_owned();
        copy.replace_range(marker.range(), "");
        projected = Some(copy);
    }
    Ok((strict, projected))
}

// The preserving reader currently refuses structured references in defined
// names. Only project entire, unambiguous table subsets, never rewrite formula
// literals. The original workbook part is restored on every save.
fn table_names(zip: &mut package::Archive<'_>, xml: &str) -> Result<Option<String>> {
    use super::{Address, arrays, layout, sheets};
    if !xml.contains('[') || !xml.contains("definedName") {
        return Ok(None);
    }
    let doc = roxmltree::Document::parse(xml)?;
    let ns = doc
        .root_element()
        .tag_name()
        .namespace()
        .unwrap_or_default();
    let mut requests = Vec::new();
    for node in doc
        .root_element()
        .children()
        .filter(|n| n.has_tag_name((ns, "definedNames")))
        .flat_map(|n| n.children())
        .filter(|n| n.has_tag_name((ns, "definedName")))
    {
        if node.children().count() != 1 {
            continue;
        }
        let Some(text) = node.first_child().filter(|n| n.is_text()) else {
            continue;
        };
        let Some((name, section)) = text.text().unwrap_or("").trim().split_once('[') else {
            continue;
        };
        if !name.is_empty()
            && name.len() <= 1024
            && matches!(section, "#All]" | "#Headers]" | "#Data]" | "#Totals]")
        {
            requests.push((text.range(), name.to_lowercase(), section));
        }
    }
    if requests.is_empty() {
        return Ok(None);
    }
    let mut tables = HashMap::new();
    for (sheet, path) in sheets(zip)? {
        let data = package::xml(zip, &path, 128 << 20)?;
        if !data.contains("tableParts") {
            continue;
        }
        let doc = roxmltree::Document::parse(&data)?;
        let info = layout::tables::inspect(zip, &path, doc.root_element());
        let Some(items) = info.as_array() else {
            return Ok(None);
        };
        for table in items {
            let Some(name) = table["name"].as_str() else {
                continue;
            };
            let Some((a, b)) = table["range"].as_str().and_then(|v| v.split_once(':')) else {
                continue;
            };
            let area = (
                sheet.clone(),
                Address::parse(a)?,
                Address::parse(b)?,
                table["header"] == true,
                table["totals"] == true,
            );
            if tables.insert(name.to_lowercase(), area).is_some() {
                return Ok(None);
            }
        }
    }
    let mut edits = Vec::new();
    for (range, name, section) in requests {
        let Some((sheet, mut a, mut b, header, totals)) = tables.get(&name).cloned() else {
            continue;
        };
        match section {
            "#All]" => (),
            "#Headers]" if header => b.row = a.row,
            "#Totals]" if totals => a.row = b.row,
            "#Data]" => {
                a.row += u32::from(header);
                b.row -= u32::from(totals);
                if a.row > b.row {
                    continue;
                }
            }
            _ => continue,
        }
        let abs = |p: Address| {
            rust_xlsxwriter::utility::row_col_to_cell_absolute(p.row - 1, (p.column - 1) as u16)
        };
        let reference = format!("'{}'!{}:{}", sheet.replace('\'', "''"), abs(a), abs(b));
        edits.push((range, quick_xml::escape::escape(&reference).into_owned()));
    }
    if edits.is_empty() {
        Ok(None)
    } else {
        arrays::splice(xml, edits).map(Some)
    }
}

// Some older Office packages carry Info-ZIP's Unix UID/GID (0x7855)
// alongside an extended timestamp. The calculation reader rejects that
// obsolete container metadata. Repack just these entries after the standard
// OPC limits, name and encryption checks. Do not normalize other unknown tags.
fn legacy_unix(extra: &[u8]) -> bool {
    let mut fields = extra;
    let mut found = false;
    while let [tag_lo, tag_hi, n_lo, n_hi, rest @ ..] = fields {
        let n = usize::from(u16::from_le_bytes([*n_lo, *n_hi]));
        if rest.len() < n {
            return false;
        }
        match (u16::from_le_bytes([*tag_lo, *tag_hi]), n) {
            (0x7855, 0 | 4) => found = true,
            (0x5455, 5 | 9 | 13) => (),
            _ => return false,
        }
        fields = &rest[n..];
    }
    found && fields.is_empty()
}

fn normalize_owner(bytes: Arc<[u8]>) -> Result<Arc<[u8]>> {
    use std::io::Read;
    use zip::write::SimpleFileOptions;
    let mut zip = ZipArchive::new(Cursor::new(&*bytes))?;
    let mut normalize = Vec::with_capacity(zip.len());
    for i in 0..zip.len() {
        let part = zip.by_index_raw(i)?;
        normalize.push(part.extra_data().as_deref().is_some_and(legacy_unix));
    }
    if !normalize.contains(&true) {
        return Ok(bytes);
    }
    let mut out = zip::ZipWriter::new(Cursor::new(Vec::new()));
    for (i, repack) in normalize.into_iter().enumerate() {
        if repack {
            let part = zip.by_index(i)?;
            let len = part.size();
            out.start_file(part.name()?.as_ref(), SimpleFileOptions::default())?;
            if std::io::copy(&mut part.take(len + 1), &mut out)? != len {
                return Err(invalid("unexpected package entry size"));
            }
        } else {
            out.raw_copy_file(zip.by_index_raw(i)?)?;
        }
    }
    let data = out.finish()?.into_inner();
    package::check_size(data.len())?;
    Ok(data.into())
}

#[derive(Default)]
pub(super) struct Projection {
    original: Option<Arc<[u8]>>,
    projected_hashes: HashMap<String, String>,
}

impl Projection {
    pub fn prepare(bytes: Arc<[u8]>) -> Result<(Self, Arc<[u8]>)> {
        let bytes = normalize_owner(bytes)?;
        let mut zip = ZipArchive::new(Cursor::new(&*bytes))?;
        let workbook = package::xml(&mut zip, BOOK, 8 << 20)?;
        let (strict, metadata) = metadata(&workbook)?;
        let metadata =
            table_names(&mut zip, metadata.as_deref().unwrap_or(&workbook))?.or(metadata);
        if !strict && metadata.is_none() {
            return Ok((Self::default(), bytes));
        }
        let mut updates = HashMap::new();
        if let Some(xml) = metadata {
            updates.insert(BOOK.to_string(), xml);
        }
        if strict {
            for i in 0..zip.len() {
                let name = zip.by_index_raw(i)?.name()?.into_owned();
                let rels = name.ends_with(".rels");
                if !rels && !(name.starts_with("xl/") && name.ends_with(".xml")) {
                    continue;
                }
                let xml = match updates.get(&name) {
                    Some(data) => std::borrow::Cow::Borrowed(data.as_str()),
                    None => std::borrow::Cow::Owned(package::xml(&mut zip, &name, 128 << 20)?),
                };
                if let Some(new) = map_namespaces(&xml, rels, false)? {
                    updates.insert(name, new);
                }
            }
        }
        let projected_hashes = updates
            .iter()
            .map(|(k, v)| (k.clone(), digest(v.as_bytes())))
            .collect();
        let data = package::patch(&bytes, updates)?;
        Ok((
            Self {
                original: Some(bytes),
                projected_hashes,
            },
            data.into(),
        ))
    }

    pub fn restore(&self, bytes: Vec<u8>) -> Result<Vec<u8>> {
        let Some(original) = self.original.as_ref() else {
            return Ok(bytes);
        };
        let mut source = ZipArchive::new(Cursor::new(&**original))?;
        let mut result = ZipArchive::new(Cursor::new(bytes.as_slice()))?;
        let mut updates = HashMap::new();
        for (name, hash) in &self.projected_hashes {
            let current = package::xml(&mut result, name, 128 << 20)?;
            let xml = if &digest(current.as_bytes()) == hash {
                package::xml(&mut source, name, 128 << 20)?
            } else if name.starts_with("xl/worksheets/") && name.ends_with(".xml") {
                map_namespaces(&current, false, true)?
                    .ok_or_else(|| invalid("missing worksheet namespace"))?
            } else {
                return Err(invalid(format!(
                    "cannot preserve changed metadata in {name}"
                )));
            };
            updates.insert(name.to_owned(), xml);
        }
        package::patch(&bytes, updates)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use namespaces::{R_NORMAL, R_STRICT};
    const NORMAL: &str = namespaces::SHEET.1;

    #[test]
    fn user_literals_survive_namespace_projection() {
        let xml = format!(
            r#"<worksheet xmlns="{STRICT}" xmlns:r='{R_STRICT}'><t Type="{R_STRICT}/worksheet" value="{STRICT}">{STRICT} &amp; {NORMAL}</t><f>="{R_NORMAL}"</f></worksheet>"#
        );
        let data = map_namespaces(&xml, false, false).unwrap().unwrap();
        assert_eq!(
            data,
            xml.replacen(STRICT, NORMAL, 1)
                .replacen(R_STRICT, R_NORMAL, 1)
        );
        assert_eq!(map_namespaces(&data, false, true).unwrap().unwrap(), xml);
    }

    #[test]
    fn relationship_targets_are_not_namespace_declarations() {
        let xml = format!(
            r#"<Relationships><Relationship Type="{R_STRICT}/officeDocument" Target="{R_STRICT}/external"/></Relationships>"#
        );
        let data = map_namespaces(&xml, true, false).unwrap().unwrap();
        assert_eq!(data, xml.replacen(R_STRICT, R_NORMAL, 1));
        assert_eq!(map_namespaces(&data, true, true).unwrap().unwrap(), xml);
        let mixed = format!(r#"<worksheet xmlns="{STRICT}" xmlns:m="{NORMAL}"/>"#);
        assert!(map_namespaces(&mixed, false, false).is_err());
    }
}
