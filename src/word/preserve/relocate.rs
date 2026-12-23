//! Cut embedded DrawingML runs at the original offsets, then place them in
//! the final text. Reuse the image part, relationship, docPr and run style.
use super::{MAX_XML, Node, Patch, Result, assemble, format, invalid};
use std::collections::{BTreeMap, HashMap};

#[derive(Clone, Copy, PartialOrd, Ord, PartialEq, Eq)]
pub(super) struct Destination {
    pub paragraph: usize,
    pub offset: usize,
    pub order: usize,
}

#[derive(Default)]
pub(super) struct Drawings {
    entries: BTreeMap<Destination, (usize, String)>,
    bytes: usize,
}

struct Run<'a> {
    opening: &'a str,
    properties: &'a str,
    closing: &'a str,
}

fn wrapper<'a>(ns: &str, run: Node<'a, 'a>) -> Result<Run<'a>> {
    let source = run.document().input_text();
    let range = run.range();
    let first = run
        .first_child()
        .ok_or_else(|| invalid("empty picture run"))?;
    let end = source[range.clone()]
        .rfind("</")
        .ok_or_else(|| invalid("missing Word run end"))?;
    if run.descendants().any(|n| n.has_tag_name((ns, "rPrChange"))) {
        return Err(invalid("cannot split a tracked Word run"));
    }
    Ok(Run {
        opening: &source[range.start..first.range().start],
        properties: run
            .children()
            .find(|n| n.has_tag_name((ns, "rPr")))
            .map_or("", |n| &source[n.range()]),
        closing: &source[range.start + end..range.end],
    })
}

impl Drawings {
    pub(super) fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    pub(super) fn take(
        &mut self,
        ns: &str,
        index: usize,
        drawing: Node<'_, '_>,
        to: Destination,
        mut edits: Vec<Patch>,
    ) -> Result<Patch> {
        let run = drawing
            .parent()
            .ok_or_else(|| invalid("missing picture run"))?;
        let source = drawing.document().input_text();
        let alone = run.children().all(|n| {
            n == drawing
                || n.has_tag_name((ns, "rPr"))
                || n.is_text() && n.text().is_some_and(|s| s.trim().is_empty())
        });
        let span = if alone { run.range() } else { drawing.range() };
        let mut raw = source[span.clone()].to_owned();
        edits.sort_by_key(|(r, _)| r.start);
        for (r, value) in edits.into_iter().rev() {
            raw.replace_range(r.start - span.start..r.end - span.start, &value);
        }
        // A producer can put text and several drawings in one run. Only
        // detach the requested drawing and leave all other children in place.
        if !alone {
            let r = wrapper(ns, run)?;
            raw = format!("{}{}{}{}", r.opening, r.properties, raw, r.closing);
        }
        self.bytes += raw.len();
        if self.bytes > MAX_XML {
            return Err(invalid("moved pictures exceed Word XML limit"));
        }
        self.entries.insert(to, (index, raw));
        Ok((span, String::new()))
    }

    pub(super) fn place(self, xml: &str, ns: &str) -> Result<String> {
        let doc = roxmltree::Document::parse(xml)?;
        let body = doc
            .root_element()
            .children()
            .find(|n| n.has_tag_name((ns, "body")))
            .ok_or_else(|| invalid("missing Word body"))?;
        let mut needed = HashMap::new();
        for (target, (from, _)) in &self.entries {
            needed.insert(*from, None);
            needed.insert(target.paragraph, None);
        }
        let mut index = 0;
        let mut missing = needed.len();
        for block in body.children().filter(Node::is_element) {
            if block.has_tag_name((ns, "p")) {
                if let Some(slot) = needed.get_mut(&index) {
                    *slot = Some(block);
                    missing -= 1;
                    if missing == 0 {
                        break;
                    }
                }
                index += 1;
            } else if !block.has_tag_name((ns, "tbl"))
                && block.descendants().any(|n| n.has_tag_name((ns, "p")))
            {
                return Err(invalid("ambiguous Word paragraph indices"));
            }
        }
        if missing != 0 {
            return Err(invalid("unknown picture destination"));
        }
        let mut batches: BTreeMap<usize, BTreeMap<usize, String>> = BTreeMap::new();
        for (target, (from, run)) in self.entries {
            let before = needed[&from].unwrap();
            let after = needed[&target.paragraph].unwrap();
            if before.default_namespace() != after.default_namespace()
                || before
                    .namespaces()
                    .any(|n| after.lookup_namespace_uri(n.name()) != Some(n.uri()))
            {
                return Err(invalid(
                    "picture namespace bindings differ between paragraphs",
                ));
            }
            batches
                .entry(target.paragraph)
                .or_default()
                .entry(target.offset)
                .or_default()
                .push_str(&run);
        }
        let mut edits = Vec::new();
        let mut budget = MAX_XML;
        for (index, mut batch) in batches {
            insert(
                xml,
                ns,
                needed[&index].unwrap(),
                &mut batch,
                &mut edits,
                &mut budget,
            )?;
        }
        assemble(xml, ns, body, edits)
    }
}

fn insert(
    xml: &str,
    ns: &str,
    paragraph: Node<'_, '_>,
    batch: &mut BTreeMap<usize, String>,
    edits: &mut Vec<Patch>,
    budget: &mut usize,
) -> Result<()> {
    let mut add = |range, value: String| -> Result<()> {
        *budget = budget
            .checked_sub(value.len())
            .ok_or_else(|| invalid("picture insertion exceeds Word XML limit"))?;
        edits.push((range, value));
        Ok(())
    };
    let mut offset = 0;
    for node in paragraph.descendants().filter(Node::is_element) {
        if node.tag_name().namespace() != Some(ns) {
            continue;
        }
        let name = node.tag_name().name();
        if matches!(
            name,
            "sdt"
                | "txbxContent"
                | "ins"
                | "del"
                | "moveFrom"
                | "moveTo"
                | "sym"
                | "softHyphen"
                | "noBreakHyphen"
        ) {
            return Err(invalid("ambiguous picture destination"));
        }
        let Some(run) = node.parent().filter(|n| n.has_tag_name((ns, "r"))) else {
            continue;
        };
        let length = match name {
            "t" => format::length(node),
            "tab" | "br" | "cr" => 1,
            _ => continue,
        };
        let start = offset;
        offset += length;
        if !batch
            .first_key_value()
            .is_some_and(|(&pos, _)| pos < offset)
        {
            continue;
        }
        if run.parent() != Some(paragraph) {
            return Err(invalid("cannot insert a picture into a hyperlink or field"));
        }
        // At a run boundary the entire adjacent text XML stays untouched.
        let first = run
            .children()
            .find(|n| n.is_element() && !n.has_tag_name((ns, "rPr")));
        if first == Some(node)
            && let Some(raw) = batch.remove(&start)
        {
            let at = run.range().start;
            add(at..at, raw)?;
        }
        if !batch
            .first_key_value()
            .is_some_and(|(&pos, _)| pos < offset)
        {
            continue;
        }
        let shell = wrapper(ns, run)?;
        let text = node.text().unwrap_or_default();
        let mut rest = text;
        let mut at = start;
        let mut value = String::new();
        if name == "t"
            && node
                .children()
                .any(|c| !c.is_text() || c.next_sibling().is_some())
        {
            return Err(invalid("ambiguous Word text boundary"));
        }
        while batch
            .first_key_value()
            .is_some_and(|(&pos, _)| pos < offset)
        {
            let (pos, raw) = batch.pop_first().unwrap();
            if pos > at {
                let split = rest
                    .char_indices()
                    .nth(pos - at)
                    .ok_or_else(|| invalid("invalid picture position"))?
                    .0;
                format::clipped(xml, node, &rest[..split], &mut value)?;
                rest = &rest[split..];
            }
            value.push_str(shell.closing);
            value.push_str(&raw);
            value.push_str(shell.opening);
            value.push_str(shell.properties);
            if value.len() > MAX_XML {
                return Err(invalid("picture insertion exceeds Word XML limit"));
            }
            at = pos;
        }
        if at == start {
            value.push_str(&xml[node.range()]);
        } else {
            format::clipped(xml, node, rest, &mut value)?;
        }
        add(node.range(), value)?;
    }
    if let Some(raw) = batch.remove(&offset) {
        let span = paragraph.range();
        let source = &xml[span.clone()];
        if source.ends_with("/>") {
            add(span, format::expand(xml, paragraph, &raw)?)?;
        } else {
            let at = span.start
                + source
                    .rfind("</")
                    .ok_or_else(|| invalid("missing paragraph end"))?;
            add(at..at, raw)?;
        }
    }
    if !batch.is_empty() {
        return Err(invalid("picture position beyond paragraph text"));
    }
    Ok(())
}
