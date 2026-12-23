//! Review text revisions in the original Word main part. Only the affected
//! wrappers and runs are rewritten. The decoded model is refreshed on commit.
use crate::{Error, Model, Result, Session, invalid, namespaces, package};
use quick_xml::escape::escape;
use roxmltree::{Document, Node};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::{HashMap, HashSet};
use std::io::Cursor;
use std::sync::Arc;

const PART: &str = "word/document.xml";
const MAX_XML: usize = 32 << 20;
const MAX_CHANGES: usize = 50_000;

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct TrackedEdit {
    pub paragraph: usize,
    pub from: String,
    /// Half-open selection, measured in Unicode scalar values.
    pub start: usize,
    pub end: usize,
    pub text: String,
    pub author: String,
    /// Ask for one uniform source run when recording an editor's plain-text diff.
    #[serde(default)]
    pub single_run: bool,
}

impl Session {
    fn review_source(&self, edit: bool) -> Result<(String, &'static str)> {
        if !self.format.is_word() || (edit && self.read_only) {
            return Err(invalid("expected a Word document with sufficient access"));
        }
        let mut zip = zip::ZipArchive::new(Cursor::new(self.bytes()))?;
        let rels = package::xml(&mut zip, "_rels/.rels", 4 << 20)?;
        if !Document::parse(&rels)?.root_element().children().any(|n| {
            n.has_tag_name("Relationship")
                && n.attribute("Type")
                    .is_some_and(|t| t.ends_with("/officeDocument"))
                && n.attribute("Target")
                    .is_some_and(|t| t.trim_start_matches('/') == PART)
        }) {
            return Err(invalid("nonstandard Word main part"));
        }
        let ns = if self.strict {
            namespaces::WORD.0
        } else {
            namespaces::WORD.1
        };
        Ok((package::xml(&mut zip, PART, MAX_XML as u64)?, ns))
    }

    fn commit_review(&mut self, xml: String, ns: &str) -> Result<Value> {
        if xml.len() > MAX_XML {
            return Err(invalid("reviewed document too large"));
        }
        let remaining = list(&xml, ns)?;
        let changes = HashMap::from([(PART.to_string(), xml)]);
        let data: Arc<[u8]> = package::patch(self.bytes(), changes)?.into();
        let model = Model::load(self.format, self.strict, data.clone())?;
        self.commit(model, data)?;
        Ok(remaining)
    }

    pub fn review_changes(&self) -> Result<Value> {
        let (xml, ns) = self.review_source(false)?;
        list(&xml, ns)
    }

    /// Resolve one Word revision by w:id, or the entire supported set atomically.
    pub fn review_decision(&mut self, id: Option<i64>, accept: bool) -> Result<Value> {
        let (xml, ns) = self.review_source(true)?;
        let doc = Document::parse(&xml)?;
        let items = revisions(body(&doc, ns)?, ns)?;
        let mut updated = String::new();
        let mut pos = 0;
        for change in items {
            if id.is_some() && change.id != id {
                continue;
            }
            if !change.supported {
                return Err(invalid("ambiguous or unsupported Word revision"));
            }
            let node = change.node;
            let range = node.range();
            updated.push_str(&xml[pos..range.start]);
            if accept == change.insert {
                unwrap(&xml, node, ns, &mut updated)?;
            }
            pos = range.end;
        }
        if pos == 0 {
            return if id.is_some() {
                Err(Error::Conflict)
            } else {
                Ok(json!([]))
            };
        }
        updated.push_str(&xml[pos..]);
        self.commit_review(updated, ns)
    }

    pub fn track_change(&mut self, change: &TrackedEdit) -> Result<Value> {
        let (xml, ns) = self.review_source(true)?;
        let doc = Document::parse(&xml)?;
        let root = body(&doc, ns)?;
        let p = root
            .children()
            .filter(|n| n.has_tag_name((ns, "p")))
            .nth(change.paragraph)
            .ok_or_else(|| invalid("unknown paragraph"))?;
        let mut ids = HashSet::new();
        let mut depth = 0usize;
        for n in root.descendants().filter(Node::is_element) {
            if n == p && depth != 0 {
                return Err(invalid("paragraph inside a field"));
            }
            field_depth(n, ns, &mut depth);
            if let Some(id) = word_id(n, ns) {
                ids.insert(id);
            }
        }
        let mut free = (1..).filter(|id| !ids.contains(id));
        let content = replacement(&xml, ns, p, change, &mut free)?;
        self.commit_review(content, ns)
    }
}

fn body<'a>(doc: &'a Document<'_>, ns: &str) -> Result<Node<'a, 'a>> {
    doc.root_element()
        .children()
        .find(|n| n.has_tag_name((ns, "body")))
        .ok_or_else(|| invalid("missing Word body"))
}

fn word_id(n: Node<'_, '_>, ns: &str) -> Option<i64> {
    n.attribute((ns, "id"))?.parse().ok()
}

fn field_depth(n: Node<'_, '_>, ns: &str, depth: &mut usize) {
    if n.has_tag_name((ns, "fldChar")) {
        match n.attribute((ns, "fldCharType")) {
            Some("begin") => *depth += 1,
            Some("end") => *depth = depth.saturating_sub(1),
            _ => {}
        }
    }
}

struct Revision<'a> {
    node: Node<'a, 'a>,
    id: Option<i64>,
    insert: bool,
    paragraph: Option<usize>,
    supported: bool,
    text: String,
}

fn list(xml: &str, ns: &str) -> Result<Value> {
    let doc = Document::parse(xml)?;
    let records = revisions(body(&doc, ns)?, ns)?;
    Ok(Value::Array(
        records
            .into_iter()
            .map(|r| {
                json!({
                    "id":r.id,
                    "kind":if r.insert {"insert"} else {"delete"},
                    "paragraph":r.paragraph,
                    "text":r.text,
                    "author":r.node.attribute((ns, "author")).unwrap_or_default(),
                    "date":r.node.attribute((ns, "date")).unwrap_or_default(),
                    "supported":r.supported
                })
            })
            .collect(),
    ))
}

fn revisions<'a>(body: Node<'a, 'a>, ns: &str) -> Result<Vec<Revision<'a>>> {
    let mut items = Vec::new();
    let mut depth = 0;
    let mut ids = HashSet::new();
    let mut duplicates = HashSet::new();
    let mut paragraph = None;
    for n in body.descendants().filter(Node::is_element) {
        field_depth(n, ns, &mut depth);
        if n.has_tag_name((ns, "p")) && n.parent() == Some(body) {
            paragraph = Some(paragraph.map_or(0, |i| i + 1));
        }
        let insert = n.has_tag_name((ns, "ins"));
        if !insert && !n.has_tag_name((ns, "del")) {
            continue;
        }
        if items.len() >= MAX_CHANGES {
            return Err(invalid("too many revisions"));
        }
        let id = word_id(n, ns);
        if !ids.insert(id) {
            duplicates.insert(id);
        }
        // A paragraph mark and a row deletion use the same names as run
        // changes. Never unwrap them or a nested/field revision as text.
        let parent = n
            .parent()
            .ok_or_else(|| invalid("missing revision parent"))?;
        let direct = parent.has_tag_name((ns, "p")) && parent.parent() == Some(body);
        let in_cell = parent.has_tag_name((ns, "p"))
            && parent.parent().is_some_and(|p| p.has_tag_name((ns, "tc")))
            && parent
                .ancestors()
                .skip(1)
                .take_while(|a| *a != body)
                .all(|a| {
                    a.tag_name().namespace() == Some(ns)
                        && matches!(a.tag_name().name(), "tc" | "tr" | "tbl")
                });
        let mut text = String::new();
        let plain = revision_text(n, ns, insert, &mut text);
        let supported = (direct || in_cell)
            && depth == 0
            && id.is_some_and(|i| (0..=i32::MAX as i64).contains(&i))
            && plain
            && n.namespaces()
                .all(|d| parent.lookup_namespace_uri(d.name()) == Some(d.uri()));
        items.push(Revision {
            node: n,
            id,
            insert,
            paragraph: if direct { paragraph } else { None },
            supported,
            text,
        });
    }
    for item in &mut items {
        item.supported &= !duplicates.contains(&item.id);
    }
    Ok(items)
}

fn run_style(n: Node<'_, '_>, ns: &str) -> bool {
    n.has_tag_name((ns, "rPr"))
        && !n.descendants().any(|c| {
            c.tag_name().namespace() == Some(ns)
                && matches!(
                    c.tag_name().name(),
                    "rPrChange" | "ins" | "del" | "moveFrom" | "moveTo" | "delText" | "fldChar"
                )
        })
}

fn revision_text(n: Node<'_, '_>, ns: &str, insert: bool, text: &mut String) -> bool {
    let expected = if insert { "t" } else { "delText" };
    let mut valid = true;
    for run in n.children().filter(Node::is_element) {
        if !run.has_tag_name((ns, "r")) {
            valid = false;
            continue;
        }
        for item in run.children().filter(Node::is_element) {
            if item.has_tag_name((ns, expected)) && item.children().all(|c| c.is_text()) {
                text.push_str(item.text().unwrap_or_default());
            } else if item.has_tag_name((ns, "tab")) && !item.has_children() {
                text.push('\t');
            } else if (item.has_tag_name((ns, "br")) || item.has_tag_name((ns, "cr")))
                && !item.has_children()
            {
                text.push('\n');
            } else if !run_style(item, ns) {
                valid = false;
            }
        }
    }
    valid && !text.is_empty()
}

// Keep original runs, attributes, whitespace and namespace prefixes. Only
// delText tag names change when a deleted run becomes live text again.
fn unwrap(xml: &str, node: Node<'_, '_>, ns: &str, out: &mut String) -> Result<()> {
    let mut children = node.children();
    let first = children.next().ok_or_else(|| invalid("empty revision"))?;
    let end = children.next_back().unwrap_or(first).range().end;
    let mut pos = first.range().start;
    for t in node
        .descendants()
        .filter(|n| n.has_tag_name((ns, "delText")))
    {
        let range = t.range();
        let tag = &xml[range.clone()];
        let start = local_name(tag)?;
        out.push_str(&xml[pos..range.start + start]);
        out.push('t');
        pos = range.start + start + "delText".len();
        if let Some(close) = tag.rfind("</") {
            let at = range.start + close + local_name(&tag[close..])?;
            out.push_str(&xml[pos..at]);
            out.push('t');
            pos = at + "delText".len();
        }
    }
    out.push_str(&xml[pos..end]);
    Ok(())
}

// Do not match the prefix, attribute values or character data, even when
// the producer has used "delText" itself as a namespace prefix.
fn local_name(tag: &str) -> Result<usize> {
    let end = tag
        .char_indices()
        .skip(2)
        .find(|(_, ch)| ch.is_ascii_whitespace() || matches!(*ch, '/' | '>'))
        .map(|(i, _)| i)
        .ok_or_else(|| invalid("invalid deletion tag"))?;
    tag[..end]
        .strip_suffix("delText")
        .map(str::len)
        .ok_or_else(|| invalid("invalid deletion name"))
}

// Bookmark and comment boundaries occupy no characters in a plain-text
// selection. They may stay outside a patch, but never be silently moved by it.
fn anchor(node: Node<'_, '_>, ns: &str) -> bool {
    if node.tag_name().namespace() != Some(ns) {
        return false;
    }
    match node.tag_name().name() {
        "bookmarkStart" | "bookmarkEnd" | "proofErr" | "commentRangeStart" | "commentRangeEnd" => {
            !node.has_children()
        }
        "r" => {
            let mut items = node.children().filter(Node::is_element).peekable();
            let _ = items.next_if(|item| item.has_tag_name((ns, "rPr")));
            items.next().is_some_and(|item| {
                item.has_tag_name((ns, "commentReference")) && !item.has_children()
            }) && items.next().is_none()
        }
        _ => false,
    }
}

fn replacement(
    xml: &str,
    ns: &str,
    p: Node<'_, '_>,
    edit: &TrackedEdit,
    ids: &mut impl Iterator<Item = i64>,
) -> Result<String> {
    let bad = |s: &str| {
        s.chars()
            .any(|c| c.is_control() || matches!(c, '\u{fffe}' | '\u{ffff}'))
    };
    if edit.author.trim().is_empty()
        || edit.author.len() > 1024
        || bad(&edit.author)
        || bad(&edit.text)
        || edit.text.len() > (1 << 20)
        || edit.start > edit.end
    {
        return Err(invalid("invalid revision author, text or selection"));
    }
    let prefix = p
        .lookup_prefix(ns)
        .ok_or_else(|| invalid("missing Word prefix"))?;
    let mut actual = String::new();
    let mut runs = Vec::new();
    let mut anchors = Vec::new();
    for run in p.children() {
        if run.is_text() && run.text().unwrap_or_default().trim().is_empty() {
            continue;
        }
        if run.has_tag_name((ns, "pPr")) && runs.is_empty() {
            if run
                .descendants()
                .any(|n| n.has_tag_name((ns, "ins")) || n.has_tag_name((ns, "del")))
            {
                return Err(invalid("paragraph mark under review"));
            }
            continue;
        }
        if !edit.single_run && anchor(run, ns) {
            anchors.push(actual.len());
            continue;
        }
        if edit.single_run && !runs.is_empty() {
            return Err(invalid("expected one uniformly formatted text run"));
        }
        if !run.has_tag_name((ns, "r")) || run.lookup_namespace_uri(Some(prefix)) != Some(ns) {
            return Err(invalid("expected an ordinary paragraph of text runs"));
        }
        let offset = actual.len();
        let mut text_range = None;
        for t in run.children() {
            if t.is_text() && t.text().unwrap_or_default().trim().is_empty() {
                continue;
            }
            if text_range.is_none() && run_style(t, ns) {
                continue;
            }
            if !t.has_tag_name((ns, "t"))
                || !t.children().all(|n| n.is_text())
                || t.attributes().any(|a| {
                    a.namespace() != Some("http://www.w3.org/XML/1998/namespace")
                        || a.name() != "space"
                })
            {
                return Err(invalid("unsupported markup in selected paragraph"));
            }
            let value = t.text().unwrap_or_default();
            if bad(value) {
                return Err(invalid("expected single-line text"));
            }
            actual.push_str(value);
            text_range.get_or_insert(t.range()).end = t.range().end;
        }
        let range = text_range.ok_or_else(|| invalid("expected simple text run"))?;
        runs.push((run, range, offset..actual.len()));
    }
    if edit.from != actual {
        return Err(Error::Conflict);
    }
    let index = |i| {
        actual
            .char_indices()
            .map(|(at, _)| at)
            .chain([actual.len()])
            .nth(i)
            .ok_or_else(|| invalid("selection outside paragraph"))
    };
    let start = index(edit.start)?;
    let end = index(edit.end)?;
    if anchors
        .iter()
        .any(|&at| (start < at && at < end) || (start == end && at == start))
    {
        return Err(invalid("selection crosses a bookmark or comment boundary"));
    }
    if actual[start..end] == edit.text {
        return Err(invalid("empty revision"));
    }
    let mut deleted = String::new();
    let mut inserted = String::new();
    let mut before = String::new();
    let mut after = String::new();
    let mut span = None;
    for (run, t, range) in runs {
        let insertion = start == end
            && span.is_none()
            && (range.contains(&start) || (start == actual.len() && range.end == start));
        if !insertion && (start == end || range.end <= start || range.start >= end) {
            continue;
        }
        let part = |name: &str, value: &str| {
            format!(
                "{}<{prefix}:{name} xml:space=\"preserve\">{}</{prefix}:{name}>{}",
                &xml[run.range().start..t.start],
                escape(value),
                &xml[t.end..run.range().end],
            )
        };
        // For an insertion between runs retain the neighbouring runs exactly.
        // This includes empty formatted runs in otherwise blank paragraphs.
        if insertion && (start == range.start || start == range.end) {
            inserted = part("t", &edit.text);
            let pos = if start == range.start {
                run.range().start
            } else {
                run.range().end
            };
            span = Some(pos..pos);
            break;
        }
        let left = start.max(range.start);
        let right = end.min(range.end);
        if left > range.start {
            before = part("t", &actual[range.start..left]);
        }
        if span.is_none() && !edit.text.is_empty() {
            inserted = part("t", &edit.text);
        }
        if left < right || !insertion {
            deleted.push_str(&part("delText", &actual[left..right]));
        }
        if right < range.end {
            after = part("t", &actual[right..range.end]);
        }
        let pos = span.get_or_insert(run.range());
        pos.end = run.range().end;
    }
    let range = match span {
        Some(range) => range,
        None if actual.is_empty() => {
            inserted = format!(
                "<{prefix}:r><{prefix}:t xml:space=\"preserve\">{}</{prefix}:t></{prefix}:r>",
                escape(&edit.text)
            );
            let raw = &xml[p.range()];
            if let Some(tag) = raw.strip_suffix("/>") {
                let name = tag[1..]
                    .split_whitespace()
                    .next()
                    .ok_or_else(|| invalid("invalid paragraph"))?;
                before = format!("{tag}>");
                after = format!("</{name}>");
                p.range()
            } else {
                let pos = p.range().start
                    + raw
                        .rfind("</")
                        .ok_or_else(|| invalid("invalid paragraph"))?;
                pos..pos
            }
        }
        None => return Err(invalid("selection does not match the document")),
    };

    let mut result = String::from(&xml[..range.start]);
    result.push_str(&before);
    for (name, content) in [("del", deleted), ("ins", inserted)] {
        if !content.is_empty() {
            let id = ids.next().ok_or_else(|| invalid("no free revision ID"))?;
            result.push_str(&format!(
                "<{prefix}:{name} {prefix}:id=\"{id}\" {prefix}:author=\"{}\">{content}</{prefix}:{name}>",
                escape(edit.author.as_str())
            ));
        }
    }
    result.push_str(&after);
    result.push_str(&xml[range.end..]);
    Ok(result)
}
