//! Replace the contents of a single direct inline or display equation.
//! Adjacent expressions, display alignment and all other OPC parts stay intact.
use super::{Error, HashMap, MAX_XML, PART, Result, assemble, invalid, namespaces, package};
use crate::word::{equations, open};
use rdocx_oxml::math::CT_OMath;
use roxmltree::{Document, Node};
use std::io::Cursor;

pub(super) type Changes<'a> = HashMap<usize, HashMap<usize, (&'a str, &'a str)>>;

pub(super) fn apply(bytes: &[u8], strict: bool, mut pending: Changes<'_>) -> Result<Vec<u8>> {
    let (word, math) = if strict {
        (namespaces::WORD.0, namespaces::MATH.0)
    } else {
        (namespaces::WORD.1, namespaces::MATH.1)
    };
    let model = open(bytes, strict)?;
    let mut zip = zip::ZipArchive::new(Cursor::new(bytes))?;
    let xml = package::xml(&mut zip, PART, MAX_XML as u64)?;
    let doc = Document::parse(&xml)?;
    let body = doc
        .root_element()
        .children()
        .find(|n| n.has_tag_name((word, "body")))
        .ok_or_else(|| invalid("missing Word body"))?;
    let mut patches = Vec::new();
    let mut budget = MAX_XML;
    let mut index = 0;
    for block in body.children().filter(Node::is_element) {
        if pending.is_empty() {
            break;
        }
        if !block.has_tag_name((word, "p")) {
            if !block.has_tag_name((word, "tbl"))
                && block.descendants().any(|n| n.has_tag_name((word, "p")))
            {
                return Err(invalid("ambiguous Word paragraph indices"));
            }
            continue;
        }
        let paragraph = index;
        index += 1;
        let Some(changes) = pending.remove(&paragraph) else {
            continue;
        };
        let mut nodes = Vec::new();
        for child in block.children().filter(Node::is_element) {
            if child.has_tag_name((math, "oMath")) {
                nodes.push(child);
            } else if child.has_tag_name((math, "oMathPara")) {
                nodes.extend(child.children().filter(|n| n.has_tag_name((math, "oMath"))));
            } else if child.descendants().any(|n| n.has_tag_name((math, "oMath"))) {
                return Err(invalid("ambiguous nested OfficeMath equations"));
            }
        }
        let projected = equations::read(&model.paragraph(paragraph).ok_or(Error::Conflict)?);
        if nodes.len() != projected.len() {
            return Err(Error::Conflict);
        }
        for (i, (from, latex)) in changes {
            let item = projected.get(i).ok_or(Error::Conflict)?;
            if item["mathml"] != from {
                return Err(Error::Conflict);
            }
            if item["latex"] == latex && !item["limited"].as_bool().unwrap_or(true) {
                continue;
            }
            let generated = CT_OMath::new(equations::parse(latex)?.expressions)
                .to_xml()
                .map_err(|_| invalid("cannot serialize OfficeMath"))?;
            let generated =
                std::str::from_utf8(&generated).map_err(|_| invalid("invalid OfficeMath text"))?;
            let replacement = Document::parse(generated)?;
            let inner = replacement.root_element();
            let first = inner
                .first_element_child()
                .ok_or_else(|| invalid("empty equation"))?;
            let last = inner
                .last_element_child()
                .ok_or_else(|| invalid("empty equation"))?;
            let content = &generated[first.range().start..last.range().end];
            let node = nodes[i];
            let start = node
                .first_child()
                .ok_or_else(|| invalid("missing equation contents"))?
                .range()
                .start;
            let end = node.last_child().ok_or(Error::Conflict)?.range().end;
            budget = budget
                .checked_sub(content.len())
                .ok_or_else(|| invalid("equation XML exceeds limit"))?;
            // Generated children use the prefix m. A producer can have used a
            // different prefix, or even a default math namespace.
            match node.lookup_namespace_uri(Some("m")) {
                Some(ns) if ns != math => {
                    return Err(invalid("conflicting math namespace binding"));
                }
                None => patches.push((start - 1..start - 1, format!(r#" xmlns:m="{math}""#))),
                _ => (),
            }
            patches.push((start..end, content.to_owned()));
        }
    }
    if !pending.is_empty() {
        return Err(Error::Conflict);
    }
    if patches.is_empty() {
        return Ok(bytes.to_vec());
    }
    let output = assemble(&xml, word, body, patches)?;
    Document::parse(&output)?;
    package::patch(bytes, HashMap::from([(PART.into(), output)]))
}
