//! WordprocessingML §17.3.1.9 contextualSpacing. The upstream layout model
//! does not implement this flag. Resolve it in a temporary rendering copy.
//! Never change the package used for editing, history, recovery or file export.
use crate::{Result, namespaces, package};
use roxmltree::{Document, Node};
use std::collections::HashMap;
use std::io::Cursor;
use std::ops::Range;
use zip::ZipArchive;

fn child<'a>(parent: Node<'a, 'a>, name: &str) -> Option<Node<'a, 'a>> {
    let ns = parent.tag_name().namespace()?;
    parent.children().find(|c| c.has_tag_name((ns, name)))
}
fn attr<'a>(node: Node<'a, 'a>, name: &str) -> Option<&'a str> {
    node.attribute((node.tag_name().namespace()?, name))
}
fn flag(pr: Node<'_, '_>) -> Option<bool> {
    let c = child(pr, "contextualSpacing")?;
    Some(matches!(attr(c, "val"), None | Some("1" | "on" | "true")))
}

#[derive(Default)]
struct Styles {
    default: String,
    table: HashMap<String, (Option<String>, Option<bool>)>,
    base: bool,
}
impl Styles {
    fn parse(xml: &str, ns: &str) -> Result<Self> {
        let doc = Document::parse(xml)?;
        let root = doc.root_element();
        let base = child(root, "docDefaults")
            .and_then(|n| child(n, "pPrDefault"))
            .and_then(|n| child(n, "pPr"))
            .and_then(flag)
            .unwrap_or_default();
        let mut styles = Styles {
            base,
            ..Default::default()
        };
        for style in root
            .children()
            .filter(|n| n.has_tag_name((ns, "style")) && attr(*n, "type") == Some("paragraph"))
        {
            let Some(name) = attr(style, "styleId") else {
                continue;
            };
            if matches!(attr(style, "default"), Some("1" | "true" | "on")) {
                styles.default = name.to_owned();
            }
            let parent = child(style, "basedOn")
                .and_then(|b| attr(b, "val"))
                .map(str::to_owned);
            let spacing = child(style, "pPr").and_then(flag);
            styles.table.insert(name.to_owned(), (parent, spacing));
        }
        Ok(styles)
    }
    fn enabled<'a>(&'a self, mut name: &'a str) -> bool {
        for _ in 0..128 {
            match self.table.get(name) {
                Some((_, Some(v))) => return *v,
                Some((Some(parent), None)) => name = parent,
                _ => return self.base,
            }
        }
        false
    }
    fn name<'a>(&'a self, p: Node<'a, 'a>) -> &'a str {
        child(p, "pPr")
            .and_then(|pr| child(pr, "pStyle"))
            .and_then(|style| attr(style, "val"))
            .unwrap_or(&self.default)
    }
}

type Patch = (Range<usize>, String);
fn insert_child(xml: &str, n: Node<'_, '_>, name: &str, body: String, edits: &mut Vec<Patch>) {
    let r = n.range();
    if xml[r.clone()].ends_with("/>") {
        edits.push((r.end - 2..r.end, format!(">{body}</w:{name}>")));
    } else if let Some(at) = xml[r.clone()].rfind("</") {
        let end = r.start + at;
        edits.push((end..end, body));
    }
}

fn patch(xml: &str, styles: &Styles, ns: &str) -> Result<Option<(String, usize)>> {
    let doc = Document::parse(xml)?;
    let mut edits = Vec::new();
    let mut count = 0;
    for p in doc.descendants().filter(|n| n.has_tag_name((ns, "p"))) {
        if p.lookup_namespace_uri(Some("w")) != Some(ns) {
            continue;
        }
        let pr = child(p, "pPr");
        let name = styles.name(p);
        if !pr.and_then(flag).unwrap_or_else(|| styles.enabled(name)) {
            continue;
        }
        let same =
            |other: Node<'_, '_>| other.has_tag_name((ns, "p")) && styles.name(other) == name;
        let before = p.prev_sibling_element().is_some_and(same);
        let after = p.next_sibling_element().is_some_and(same);
        if !before && !after {
            continue;
        }
        let spacing = pr.and_then(|n| child(n, "spacing"));
        let mut add = String::new();
        for side in ["before", "after"] {
            if (side == "before" && !before) || (side == "after" && !after) {
                continue;
            }
            for suffix in ["", "Lines", "Autospacing"] {
                let key = format!("{side}{suffix}");
                if let Some(a) = spacing.and_then(|s| s.attribute_node((ns, key.as_str()))) {
                    edits.push((a.range_value(), "0".into()));
                } else if suffix.is_empty() {
                    add.push_str(&format!(" w:{key}=\"0\""));
                }
            }
        }
        count += 1;
        if add.is_empty() {
            continue;
        }
        if let Some(s) = spacing {
            let at = s.range().start
                + xml[s.range()]
                    .find(|c: char| c.is_ascii_whitespace() || c == '/' || c == '>')
                    .unwrap();
            edits.push((at..at, add));
        } else if let Some(pr) = pr {
            let body = format!("<w:spacing{add}/>");
            // Insert before indentation and subsequent CT_PPr properties.
            if let Some(node) = pr.children().find(|c| {
                c.is_element()
                    && matches!(
                        c.tag_name().name(),
                        "ind"
                            | "contextualSpacing"
                            | "mirrorIndents"
                            | "suppressOverlap"
                            | "jc"
                            | "textDirection"
                            | "textAlignment"
                            | "outlineLvl"
                            | "rPr"
                            | "sectPr"
                            | "pPrChange"
                    )
            }) {
                let at = node.range().start;
                edits.push((at..at, body));
            } else {
                insert_child(xml, pr, "pPr", body, &mut edits);
            }
        } else {
            let body = format!("<w:pPr><w:spacing{add}/></w:pPr>");
            if let Some(c) = p.first_child() {
                let at = c.range().start;
                edits.push((at..at, body));
            } else {
                insert_child(xml, p, "p", body, &mut edits);
            }
        }
    }
    if edits.is_empty() {
        return Ok(None);
    }
    edits.sort_by_key(|e| e.0.start);
    let mut out = String::with_capacity(xml.len());
    let mut cursor = 0;
    for (r, value) in edits {
        out.push_str(&xml[cursor..r.start]);
        out.push_str(&value);
        cursor = r.end;
    }
    out.push_str(&xml[cursor..]);
    Ok(Some((out, count)))
}

pub(super) fn project(bytes: &[u8], strict: bool) -> Result<Option<(Vec<u8>, usize)>> {
    let ns = if strict {
        namespaces::WORD.0
    } else {
        namespaces::WORD.1
    };
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    const PART: &str = "word/document.xml";
    if zip.index_for_name(PART).is_none() || zip.by_name(PART)?.size() > 16 << 20 {
        return Ok(None);
    }
    let xml = package::xml(&mut zip, PART, 16 << 20)?;
    let direct = xml.contains("contextualSpacing");
    let styles = if zip.index_for_name("word/styles.xml").is_some() {
        if zip.by_name("word/styles.xml")?.size() > 8 << 20 {
            return Ok(None);
        }
        let style_xml = package::xml(&mut zip, "word/styles.xml", 8 << 20)?;
        // A direct flag can link an implicit default to an explicit pStyle.
        if direct || style_xml.contains("contextualSpacing") {
            Styles::parse(&style_xml, ns)?
        } else {
            Styles::default()
        }
    } else {
        Styles::default()
    };
    if styles.table.is_empty() && !styles.base && !direct {
        return Ok(None);
    }
    let Some((new, count)) = patch(&xml, &styles, ns)? else {
        return Ok(None);
    };
    let data = package::patch(bytes, HashMap::from([(PART.into(), new)]))?;
    Ok(Some((data, count)))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn direct_spacing_resolves_the_implicit_default_style() -> Result<()> {
        use std::io::Write;
        use zip::{ZipWriter, write::SimpleFileOptions};
        let ns = namespaces::WORD.1;
        let mut writer = ZipWriter::new(Cursor::new(Vec::new()));
        writer.start_file("word/styles.xml", SimpleFileOptions::default())?;
        write!(
            writer,
            r#"<w:styles xmlns:w="{ns}"><w:style w:type="paragraph" w:default="1" w:styleId="Body"/></w:styles>"#
        )?;
        writer.start_file("word/document.xml", SimpleFileOptions::default())?;
        write!(
            writer,
            r#"<w:document xmlns:w="{ns}"><w:body>
            <w:p><w:pPr><w:contextualSpacing/></w:pPr></w:p>
            <w:p><w:pPr><w:pStyle w:val="Body"/></w:pPr></w:p>
            </w:body></w:document>"#
        )?;
        let bytes = writer.finish()?.into_inner();
        let (copy, count) = project(&bytes, false)?.unwrap();
        assert_eq!(count, 1);
        let mut zip = ZipArchive::new(Cursor::new(copy.as_slice()))?;
        let rendered = package::xml(&mut zip, "word/document.xml", 8192)?;
        assert!(rendered.contains(r#"<w:spacing w:after="0"/>"#));
        Ok(())
    }

    #[test]
    fn resolves_inheritance_overrides_and_boundaries() {
        let ns = namespaces::WORD.1;
        let styles=Styles::parse(&format!(r#"<w:styles xmlns:w="{ns}">
        <w:style w:type="paragraph" w:styleId="base"><w:pPr><w:contextualSpacing/></w:pPr></w:style>
        <w:style w:type="paragraph" w:styleId="child" w:default="1"><w:basedOn w:val="base"/></w:style>
        </w:styles>"#),ns).unwrap();
        let xml = format!(
            r#"<w:body xmlns:w="{ns}"><w:p/><w:p><w:pPr><w:spacing w:line="240" w:after="180"/></w:pPr></w:p>
        <w:p><w:pPr><w:contextualSpacing w:val="0"/></w:pPr></w:p><w:tbl/><w:p/>
        <w:p><w:pPr><w:pStyle w:val="base"/></w:pPr></w:p></w:body>"#
        );
        let (output, n) = patch(&xml, &styles, ns).unwrap().unwrap();
        let doc = Document::parse(&output).unwrap();
        let nodes: Vec<_> = doc
            .descendants()
            .filter(|n| n.has_tag_name((ns, "spacing")))
            .collect();
        assert_eq!(n, 2);
        assert_eq!(nodes.len(), 2);
        assert_eq!(attr(nodes[0], "before"), None);
        assert_eq!(attr(nodes[0], "after"), Some("0"));
        assert_eq!(attr(nodes[1], "before"), Some("0"));
        assert_eq!(attr(nodes[1], "after"), Some("0"));
        assert_eq!(attr(nodes[1], "line"), Some("240"));
    }
}
