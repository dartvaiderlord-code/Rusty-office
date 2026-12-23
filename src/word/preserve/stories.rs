//! Word's auxiliary stories live in separate OPC parts. Never use a caller's
//! part name to open a ZIP entry. Follow only the main document relationships
//! and allow edits only to nodes returned by the exact same traversal as read.
use super::links::{PR, RELS, splice};
use super::{Edit, Error, MAX_XML, PART, Result, invalid, namespaces, package, write_text};
use roxmltree::{Document, Node};
use serde::Serialize;
use serde_json::Value;
use std::collections::{BTreeMap, HashMap, HashSet};
use std::io::Cursor;
use zip::ZipArchive;

const MAX_FRAGMENTS: usize = 20_000;
const MAX_TEXT: usize = 4 << 20;

#[derive(Serialize)]
struct Section {
    section: usize,
    variant: String,
}

#[derive(Serialize)]
struct Story {
    kind: String,
    part: String,
    sections: Vec<Section>,
    fragments: Vec<Fragment>,
}

#[derive(Serialize)]
struct Fragment {
    index: usize,
    paragraph: usize,
    note_id: Option<i32>,
    text: String,
}

fn stories(zip: &mut package::Archive<'_>, ns: &str, rel: &str) -> Result<Vec<Story>> {
    let source = package::xml(zip, "_rels/.rels", 4 << 20)?;
    if !Document::parse(&source)?
        .root_element()
        .children()
        .any(|r| {
            r.has_tag_name((PR, "Relationship"))
                && r.attribute("Type")
                    .and_then(|t| t.strip_suffix("/officeDocument"))
                    == Some(rel)
                && r.attribute("Target")
                    .is_some_and(|p| p.trim_start_matches('/') == PART)
        })
    {
        return Err(invalid("nonstandard Word main part"));
    }
    if zip.index_for_name(RELS).is_none() {
        return Ok(Vec::new());
    }
    let xml = package::xml(zip, RELS, 4 << 20)?;
    let dom = Document::parse(&xml)?;
    let mut parts = BTreeMap::new();
    let mut ids = HashSet::new();
    let mut targets = HashMap::new();
    for r in dom
        .root_element()
        .children()
        .filter(|r| r.has_tag_name((PR, "Relationship")))
    {
        let id = r
            .attribute("Id")
            .ok_or_else(|| invalid("missing relationship ID"))?;
        if !ids.insert(id) {
            return Err(invalid("duplicate relationship ID"));
        }
        let Some((base, kind)) = r.attribute("Type").and_then(|t| t.rsplit_once('/')) else {
            continue;
        };
        if base != rel
            || !matches!(kind, "header" | "footer" | "footnotes" | "endnotes")
            || r.attribute("TargetMode").unwrap_or("Internal") != "Internal"
        {
            continue;
        }
        let target = r.attribute("Target").unwrap_or_default();
        let name = target.strip_prefix("/word/").unwrap_or(target);
        if name.len() > 255 || name.contains(['/', '\\', ':', '#', '?']) || !name.ends_with(".xml")
        {
            continue;
        }
        let part = format!("word/{name}");
        targets.insert(id, part.clone());
        let story = parts.entry(part.clone()).or_insert_with(|| Story {
            kind: kind.to_owned(),
            part,
            sections: Vec::new(),
            fragments: Vec::new(),
        });
        if story.kind != kind {
            return Err(invalid("ambiguous Word story relationship"));
        }
    }
    if parts.len() > 512 {
        return Err(invalid("too many linked Word stories"));
    }
    let main = package::xml(zip, PART, MAX_XML as u64)?;
    let document = Document::parse(&main)?;
    let body = document
        .root_element()
        .children()
        .find(|n| n.has_tag_name((ns, "body")))
        .ok_or_else(|| invalid("missing Word body"))?;
    // Record explicit references only. A subsequent section can inherit the
    // same part, so do not present its contents as a separate editable copy.
    for (section, properties) in body
        .descendants()
        .filter(|n| {
            n.has_tag_name((ns, "sectPr"))
                && (n.parent() == Some(body)
                    || n.parent().is_some_and(|p| {
                        p.has_tag_name((ns, "pPr"))
                            && p.parent().is_some_and(|para| {
                                para.has_tag_name((ns, "p")) && para.parent() == Some(body)
                            })
                    }))
        })
        .enumerate()
    {
        for reference in properties.children().filter(Node::is_element) {
            let Some(name) = reference
                .attribute((rel, "id"))
                .and_then(|id| targets.get(id))
            else {
                continue;
            };
            let Some(story) = parts.get_mut(name) else {
                continue;
            };
            if (story.kind == "header" && reference.has_tag_name((ns, "headerReference")))
                || (story.kind == "footer" && reference.has_tag_name((ns, "footerReference")))
            {
                let variant = reference.attribute((ns, "type")).unwrap_or("default");
                if !matches!(variant, "default" | "even" | "first") {
                    continue;
                }
                story.sections.push(Section {
                    section,
                    variant: variant.into(),
                });
            }
        }
    }
    Ok(parts
        .into_values()
        .filter(|s| !s.sections.is_empty() || matches!(s.kind.as_str(), "footnotes" | "endnotes"))
        .collect())
}

// A literal must be in an ordinary run in a paragraph, possibly in a table
// or hyperlink. Skip cached fields, tracked revisions, shapes, controls,
// alternate content, note separators and other unknown containers.
fn location(node: Node<'_, '_>, ns: &str, root: Node<'_, '_>, kind: &str) -> Option<Option<i32>> {
    let run = node.parent().filter(|r| r.has_tag_name((ns, "r")))?;
    let mut p = run.parent()?;
    if p.has_tag_name((ns, "hyperlink")) {
        p = p.parent()?;
    }
    if !p.has_tag_name((ns, "p")) {
        return None;
    }
    let mut parent = p.parent()?;
    while parent.has_tag_name((ns, "tc")) {
        parent = parent
            .parent()
            .filter(|r| r.has_tag_name((ns, "tr")))?
            .parent()
            .filter(|t| t.has_tag_name((ns, "tbl")))?
            .parent()?;
    }
    if matches!(kind, "header" | "footer") {
        return (parent == root).then_some(None);
    }
    if parent.parent() != Some(root)
        || !parent.has_tag_name((ns, kind.strip_suffix('s')?))
        || parent.attribute((ns, "type")).unwrap_or("normal") != "normal"
    {
        return None;
    }
    let id = parent.attribute((ns, "id"))?.parse::<i32>().ok()?;
    (id >= 0).then_some(Some(id))
}

fn inline(text: &str) -> bool {
    !text
        .chars()
        .any(|c| c.is_control() || matches!(c, '\u{fffe}' | '\u{ffff}'))
}

type Pending<'a> = HashMap<&'a str, HashMap<usize, (&'a str, &'a str)>>;

fn process(
    bytes: &[u8],
    strict: bool,
    mut pending: Pending<'_>,
) -> Result<(Vec<Story>, HashMap<String, String>)> {
    let (ns, rel) = if strict {
        (namespaces::WORD.0, namespaces::R_STRICT)
    } else {
        (namespaces::WORD.1, namespaces::R_NORMAL)
    };
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    let mut list = stories(&mut zip, ns, rel)?;
    let mut updated = HashMap::new();
    let reading = pending.is_empty();
    let (mut count, mut length, mut size) = (0, 0, 0);
    let (mut final_text, mut final_size) = (0, 0);
    for story in &mut list {
        let mut changes = pending.remove(story.part.as_str()).unwrap_or_default();
        let xml = package::xml(&mut zip, &story.part, MAX_XML as u64)?;
        size += xml.len();
        if size > MAX_XML {
            return Err(invalid("Word story XML exceeds 32 MiB"));
        }
        let dom = Document::parse(&xml)?;
        let root = dom.root_element();
        let tag = match story.kind.as_str() {
            "header" => "hdr",
            "footer" => "ftr",
            other => other,
        };
        if !root.has_tag_name((ns, tag)) {
            return Err(invalid("unexpected Word story root"));
        }
        let (mut depth, mut index, mut paragraph) = (0usize, 0usize, 0usize);
        let mut patches = Vec::new();
        for n in root.descendants().filter(Node::is_element) {
            if n.tag_name().namespace() != Some(ns) {
                continue;
            }
            match n.tag_name().name() {
                "fldChar" => match n.attribute((ns, "fldCharType")) {
                    Some("begin") => depth += 1,
                    Some("end") if depth > 0 => depth -= 1,
                    Some("separate") if depth > 0 => (),
                    _ => return Err(invalid("ambiguous Word field boundaries")),
                },
                "p" => paragraph += 1,
                "t" => {
                    let current = index;
                    index += 1;
                    if depth != 0
                        || n.children().count() != 1
                        || !n.first_child().is_some_and(|c| c.is_text())
                    {
                        continue;
                    }
                    let Some(note_id) = location(n, ns, root, &story.kind) else {
                        continue;
                    };
                    let value = n.text().unwrap_or_default();
                    if value.is_empty() || !inline(value) {
                        continue;
                    }
                    count += 1;
                    length += value.len();
                    if count > MAX_FRAGMENTS || length > MAX_TEXT {
                        return Err(invalid("too much text in Word stories"));
                    }
                    if let Some((from, text)) = changes.remove(&current) {
                        final_text += text.len();
                        if value != from {
                            return Err(Error::Conflict);
                        }
                        if value != text {
                            write_text(&xml, n, text, &mut patches)?;
                        }
                    } else {
                        final_text += value.len();
                    }
                    if reading {
                        story.fragments.push(Fragment {
                            index: current,
                            paragraph: paragraph - 1,
                            note_id,
                            text: value.to_owned(),
                        });
                    }
                }
                _ => (),
            }
        }
        if depth != 0 {
            return Err(invalid("unterminated Word field in story"));
        }
        if !changes.is_empty() {
            return Err(invalid("unknown or protected Word story fragment"));
        }
        if patches.is_empty() {
            final_size += xml.len();
        } else {
            let output = splice(&xml, patches, MAX_XML)?;
            final_size += output.len();
            updated.insert(story.part.clone(), output);
        }
    }
    // A successful write must not push the next read beyond either limit.
    if final_size > MAX_XML || final_text > MAX_TEXT {
        return Err(invalid("edited Word stories exceed the size limits"));
    }
    if !pending.is_empty() {
        return Err(invalid("unknown or protected Word story fragment"));
    }
    Ok((list, updated))
}

pub(crate) fn word_stories(bytes: &[u8], strict: bool) -> Result<Value> {
    Ok(serde_json::to_value(
        process(bytes, strict, HashMap::new())?.0,
    )?)
}

pub(super) fn apply(bytes: &[u8], strict: bool, edits: &[Edit]) -> Result<Vec<u8>> {
    let mut pending = Pending::new();
    let mut size = 0;
    for edit in edits {
        if let Edit::PatchStory {
            part,
            index,
            from,
            text,
        } = edit
        {
            size += text.len();
            if size > MAX_TEXT || !inline(text) {
                return Err(invalid("expected single-line Word story text, up to 4 MiB"));
            }
            if pending
                .entry(part.as_str())
                .or_default()
                .insert(*index, (from.as_str(), text.as_str()))
                .is_some()
            {
                return Err(invalid("duplicate Word story patch target"));
            }
        }
    }
    let (_, updates) = process(bytes, strict, pending)?;
    if updates.is_empty() {
        Ok(bytes.to_vec())
    } else {
        package::patch(bytes, updates)
    }
}
