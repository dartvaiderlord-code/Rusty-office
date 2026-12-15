//! Reversible projection for the calculation reader. Only namespace
//! declarations and relationship types are mapped. Never substitute arbitrary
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

#[derive(Default)]
pub(super) struct Projection {
    original: Option<Arc<[u8]>>,
    projected_hashes: HashMap<String, String>,
}

impl Projection {
    pub fn prepare(bytes: Arc<[u8]>) -> Result<(Self, Arc<[u8]>)> {
        let mut zip = ZipArchive::new(Cursor::new(&*bytes))?;
        let workbook = package::xml(&mut zip, BOOK, 8 << 20)?;
        let (strict, metadata) = metadata(&workbook)?;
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
