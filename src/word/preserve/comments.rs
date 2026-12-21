//! Classic range comments. Never rebuild a comments part from a text projection.
use super::links::{self, Action, Chunk, PR, RELS, Relationships, Request, append, splice};
use super::{Edit, Error, MAX_XML, PART, Patch, Result, invalid, namespaces, package};
use quick_xml::escape::escape;
use roxmltree::{Document, Node};
use std::collections::{HashMap, HashSet};
use std::io::Cursor;
use std::ops::Range;

const PART_COMMENTS: &str = "word/comments.xml";
const TYPES: &str = "[Content_Types].xml";
const CT: &str = "http://schemas.openxmlformats.org/package/2006/content-types";
const MIME: &str = "application/vnd.openxmlformats-officedocument.wordprocessingml.comments+xml";
const START: &str = "commentRangeStart";
const END: &str = "commentRangeEnd";
const REF: &str = "commentReference";

fn number(n: Node<'_, '_>, ns: &str) -> Result<i32> {
    n.attribute((ns, "id"))
        .and_then(|v| v.parse().ok())
        .ok_or_else(|| invalid("missing Word comment ID"))
}

pub(super) fn anchor(
    ns: &str,
    chunks: &[Chunk<'_>],
    range: Range<usize>,
    id: i32,
    new: bool,
    remove: bool,
    edits: &mut Vec<Patch>,
) -> Result<()> {
    let selected = &chunks[range.clone()];
    if new {
        if selected.iter().any(|c| {
            c.start == c.end
                || !c.node.has_tag_name((ns, "r"))
                || c.node.children().any(|n| n.has_tag_name((ns, REF)))
        }) {
            return Err(invalid(
                "comments require a contiguous selection of plain runs",
            ));
        }
        let a = selected[0].node.range().start;
        let b = selected.last().unwrap().node.range().end;
        edits.push((
            a..a,
            format!(r#"<w:commentRangeStart xmlns:w="{ns}" w:id="{id}"/>"#),
        ));
        edits.push((b..b,format!(r#"<w:commentRangeEnd xmlns:w="{ns}" w:id="{id}"/><w:r xmlns:w="{ns}"><w:rPr><w:rStyle w:val="CommentReference"/></w:rPr><w:commentReference w:id="{id}"/></w:r>"#)));
        return Ok(());
    }
    let before = range.start.checked_sub(1).ok_or(Error::Conflict)?;
    let start = chunks[before].node;
    let end = chunks.get(range.end).ok_or(Error::Conflict)?.node;
    let reference = chunks.get(range.end + 1).ok_or(Error::Conflict)?.node;
    if !start.has_tag_name((ns, START))
        || !end.has_tag_name((ns, END))
        || number(start, ns)? != id
        || number(end, ns)? != id
        || !reference.has_tag_name((ns, "r"))
    {
        return Err(Error::Conflict);
    }
    let marker = reference
        .children()
        .find(|n| n.has_tag_name((ns, REF)))
        .ok_or(Error::Conflict)?;
    if number(marker, ns)? != id {
        return Err(Error::Conflict);
    }
    if remove {
        for node in [start, end, marker] {
            if node.has_children() || node.attributes().len() != 1 {
                return Err(invalid("extended comment markers are protected"));
            }
        }
        for node in [start, end] {
            edits.push((node.range(), String::new()));
        }
        // Keep a producer's run, attributes and other content if it was shared.
        let simple = reference.attributes().len() == 0
            && reference.children().all(|n| {
                n == marker
                    || (n.has_tag_name((ns, "rPr"))
                        && n.attributes().len() == 0
                        && n.children().all(|c| {
                            c.has_tag_name((ns, "rStyle"))
                                && c.attributes().len() == 1
                                && c.attribute((ns, "val")) == Some("CommentReference")
                                && !c.has_children()
                        }))
            });
        edits.push((
            if simple {
                reference.range()
            } else {
                marker.range()
            },
            String::new(),
        ));
    }
    Ok(())
}

fn plain<'a>(node: Node<'a, 'a>, ns: &str, expected: &str) -> Result<Node<'a, 'a>> {
    let mut text = None;
    for n in node.descendants().skip(1) {
        if n.is_text()
            && (n.parent().is_some_and(|p| p.has_tag_name((ns, "t")))
                || n.text().unwrap_or_default().trim().is_empty())
        {
            continue;
        }
        if n.has_tag_name((ns, "t")) && text.is_none() {
            text = Some(n);
        } else if n.tag_name().namespace() != Some(ns)
            || !matches!(
                n.tag_name().name(),
                "p" | "pPr"
                    | "pStyle"
                    | "r"
                    | "rPr"
                    | "rStyle"
                    | "annotationRef"
                    | "b"
                    | "i"
                    | "u"
                    | "color"
                    | "lang"
                    | "sz"
                    | "rFonts"
            )
        {
            return Err(invalid("extended or rich comments are protected"));
        }
    }
    let t = text.ok_or(Error::Conflict)?;
    if t.text() != Some(expected)
        || t.children().count() != 1
        || node
            .children()
            .filter(|n| n.has_tag_name((ns, "p")))
            .count()
            != 1
    {
        return Err(Error::Conflict);
    }
    Ok(t)
}

fn check(value: &str, limit: usize) -> Result<()> {
    if value.trim().is_empty()
        || value.len() > limit
        || value
            .chars()
            .any(|c| c.is_control() || matches!(c, '\u{fffe}' | '\u{ffff}'))
    {
        return Err(invalid("invalid single-line Word comment or author"));
    }
    Ok(())
}

pub(super) fn apply(bytes: &[u8], strict: bool, edits: &[Edit]) -> Result<Vec<u8>> {
    let (ns, rns) = if strict {
        (namespaces::WORD.0, namespaces::R_STRICT)
    } else {
        (namespaces::WORD.1, namespaces::R_NORMAL)
    };
    let mut zip = zip::ZipArchive::new(Cursor::new(bytes))?;
    let root = package::xml(&mut zip, "_rels/.rels", 4 << 20)?;
    if !Document::parse(&root)?.root_element().children().any(|r| {
        r.has_tag_name((PR, "Relationship"))
            && r.attribute("Type")
                .is_some_and(|t| t.ends_with("/officeDocument"))
            && r.attribute("Target")
                .is_some_and(|t| t.trim_start_matches('/') == PART)
    }) {
        return Err(invalid("nonstandard Word main part"));
    }
    let xml = package::xml(&mut zip, PART, MAX_XML as u64)?;
    let exists = zip.index_for_name(PART_COMMENTS).is_some();
    let linked = zip.index_for_name(RELS).is_some();
    let rel_xml = if linked {
        package::xml(&mut zip, RELS, 4 << 20)?
    } else {
        format!(r#"<Relationships xmlns="{PR}"/>"#)
    };
    let comment_xml = if exists {
        package::xml(&mut zip, PART_COMMENTS, MAX_XML as u64)?
    } else {
        format!(r#"<w:comments xmlns:w="{ns}"/>"#)
    };
    let types = package::xml(&mut zip, TYPES, 4 << 20)?;
    let types_doc = Document::parse(&types)?;
    let root_types = types_doc.root_element();
    let overrides: Vec<_> = root_types
        .children()
        .filter(|n| n.attribute("PartName") == Some("/word/comments.xml"))
        .collect();
    if !root_types.has_tag_name((CT, "Types"))
        || overrides.len() != usize::from(exists)
        || overrides
            .iter()
            .any(|n| !n.has_tag_name((CT, "Override")) || n.attribute("ContentType") != Some(MIME))
    {
        return Err(invalid("inconsistent comments content type"));
    }
    let rel_dom = Document::parse(&rel_xml)?;
    let root_rel = rel_dom.root_element();
    let mut rels = Relationships::new(root_rel, strict)?;
    let mut related = 0;
    let mut extended = false;
    for rel in root_rel
        .children()
        .filter(|n| n.has_tag_name((PR, "Relationship")))
    {
        let kind = rel.attribute("Type").unwrap_or_default();
        if kind.ends_with("/comments") {
            if kind != format!("{rns}/comments")
                || !matches!(
                    rel.attribute("Target"),
                    Some("comments.xml" | "/word/comments.xml")
                )
                || rel.attribute("TargetMode").is_some_and(|m| m != "Internal")
            {
                return Err(invalid("unsupported comments relationship"));
            }
            related += 1;
        } else if kind.to_ascii_lowercase().contains("/comments") {
            extended = true;
        }
    }
    if related != usize::from(exists) {
        return Err(invalid("inconsistent comments relationship"));
    }
    for i in 0..zip.len() {
        let name = zip.by_index_raw(i)?.name()?.to_ascii_lowercase();
        if name.starts_with("word/comments") && name != PART_COMMENTS {
            extended = true;
        }
    }
    let dom = Document::parse(&comment_xml)?;
    let root = dom.root_element();
    if !root.has_tag_name((ns, "comments")) {
        return Err(invalid("invalid Word comments part"));
    }
    let mut entries = HashMap::new();
    let mut used = HashSet::new();
    for n in root.children().filter(|n| n.has_tag_name((ns, "comment"))) {
        let id = number(n, ns)?;
        if entries.insert(id, n).is_some() {
            return Err(invalid("duplicate comment ID"));
        }
        used.insert(id);
    }
    let main = Document::parse(&xml)?;
    let mut counts = HashMap::new();
    for n in main.descendants().filter(|n| {
        n.tag_name().namespace() == Some(ns) && matches!(n.tag_name().name(), START | END | REF)
    }) {
        let id = number(n, ns)?;
        used.insert(id);
        *counts.entry((id, n.tag_name().name())).or_insert(0usize) += 1;
    }

    let mut groups = HashMap::<usize, Vec<Request<'_>>>::new();
    let mut patches = Vec::new();
    let mut additions = String::new();
    let mut next = 0;
    let mut modified = HashSet::new();
    for edit in edits {
        let Edit::PatchComment {
            paragraph,
            from,
            start,
            end,
            id,
            author,
            expected_text,
            text,
        } = edit
        else {
            continue;
        };
        if start >= end {
            return Err(invalid("empty comment range"));
        }
        if let Some(value) = text {
            check(value, 32767)?;
        }
        let key = if let Some(expected) = expected_text {
            let key = id.ok_or(Error::Conflict)?;
            if extended || author.is_some() {
                return Err(invalid(
                    "threaded comments and author changes are protected",
                ));
            }
            if [START, END, REF]
                .iter()
                .any(|&tag| counts.get(&(key, tag)) != Some(&1))
            {
                return Err(Error::Conflict);
            }
            let node = *entries.get(&key).ok_or(Error::Conflict)?;
            let t = plain(node, ns, expected)?;
            if let Some(value) = text {
                if value.trim() != value && t.attribute(super::SPACE) != Some("preserve") {
                    return Err(invalid("comment spacing requires xml:space"));
                }
                patches.push((t.first_child().unwrap().range(), escape(value).into_owned()));
            } else {
                if node.descendants().filter(Node::is_element).any(|n| {
                    n.attributes()
                        .any(|a| a.namespace() != Some(ns) && a.namespace() != Some(super::SPACE.0))
                }) {
                    return Err(invalid("foreign comment markup is protected"));
                }
                patches.push((node.range(), String::new()));
            }
            key
        } else {
            let author = author
                .as_deref()
                .ok_or_else(|| invalid("missing comment author"))?;
            check(author, 255)?;
            let value = text
                .as_deref()
                .ok_or_else(|| invalid("missing comment text"))?;
            while used.contains(&next) {
                next += 1;
            }
            let key = id.unwrap_or(next);
            if key < 0 || !used.insert(key) {
                return Err(Error::Conflict);
            }
            additions.push_str(&format!(r#"<w:comment xmlns:w="{ns}" w:id="{key}" w:author="{}"><w:p><w:r><w:rPr><w:rStyle w:val="CommentReference"/></w:rPr><w:annotationRef/></w:r><w:r><w:t xml:space="preserve">{}</w:t></w:r></w:p></w:comment>"#,escape(author),escape(value)));
            if additions.len() > MAX_XML {
                return Err(invalid("comments too large"));
            }
            key
        };
        if !modified.insert(key) {
            return Err(invalid("duplicate comment patch"));
        }
        groups.entry(*paragraph).or_default().push(Request {
            from,
            start: *start,
            end: *end,
            action: Action::Comment {
                id: key,
                new: expected_text.is_none(),
                remove: text.is_none(),
            },
        });
    }
    for changes in groups.values_mut() {
        changes.sort_by_key(|r| r.start);
        if changes.windows(2).any(|w| w[0].end > w[1].start) {
            return Err(invalid("overlapping comment edits"));
        }
    }
    let split = links::process(&xml, ns, &groups, true, &mut rels)?;
    let updated = links::process(&split, ns, &groups, false, &mut rels)?;
    patches.sort_by_key(|(r, _)| r.start);
    if !additions.is_empty() {
        patches.push(append(&comment_xml, root, &additions)?);
    }
    let comments = splice(&comment_xml, patches, MAX_XML)?;
    let mut changes = HashMap::from([(PART.to_owned(), updated)]);
    let mut new_parts = Vec::new();
    let relationships;
    if exists {
        changes.insert(PART_COMMENTS.to_owned(), comments);
    } else {
        new_parts.push((PART_COMMENTS, comments.as_bytes()));
        let mut i = 1;
        let ids: HashSet<_> = root_rel
            .children()
            .filter_map(|r| r.attribute("Id"))
            .collect();
        while ids.contains(format!("rIdRustyComments{i}").as_str()) {
            i += 1;
        }
        let rel = format!(
            r#"<Relationship xmlns="{PR}" Id="rIdRustyComments{i}" Target="comments.xml" Type="{rns}/comments"/>"#
        );
        relationships = splice(&rel_xml, vec![append(&rel_xml, root_rel, &rel)?], 4 << 20)?;
        if linked {
            changes.insert(RELS.to_owned(), relationships);
        } else {
            new_parts.push((RELS, relationships.as_bytes()));
        }
        let entry = format!(
            r#"<Override xmlns="{CT}" PartName="/word/comments.xml" ContentType="{MIME}"/>"#
        );
        changes.insert(
            TYPES.to_owned(),
            splice(&types, vec![append(&types, root_types, &entry)?], 4 << 20)?,
        );
    }
    package::patch_with_parts(bytes, changes, new_parts)
}
