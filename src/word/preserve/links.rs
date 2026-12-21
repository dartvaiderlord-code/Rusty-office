//! Local edits to external Word hyperlinks. No network or launcher calls.
use super::{
    Edit, Error, MAX_XML, PART, Patch, Result, check_fields, format, invalid, namespaces, package,
};
use roxmltree::{Document, Node};
use std::collections::{HashMap, HashSet};
use std::io::Cursor;

pub(super) const RELS: &str = "word/_rels/document.xml.rels";
pub(super) const PR: &str = "http://schemas.openxmlformats.org/package/2006/relationships";

pub(super) struct Request<'a> {
    pub(super) from: &'a str,
    pub(super) start: usize,
    pub(super) end: usize,
    pub(super) action: Action<'a>,
}

#[derive(Clone, Copy)]
pub(super) enum Action<'a> {
    Link {
        url: Option<&'a str>,
        expected: Option<&'a str>,
    },
    Comment {
        id: i32,
        new: bool,
        remove: bool,
    },
}

fn valid_authority(authority: &str) -> bool {
    if authority.is_empty() || authority.contains('@') {
        return false;
    }
    let host = if let Some((host, port)) = authority.rsplit_once(':')
        && !authority.ends_with(']')
    {
        if port.parse::<u16>().is_err() || !port.bytes().all(|b| b.is_ascii_digit()) {
            return false;
        }
        host
    } else {
        authority
    };
    if host.starts_with('[') && host.ends_with(']') {
        return host[1..host.len() - 1]
            .parse::<std::net::Ipv6Addr>()
            .is_ok();
    }
    !host.is_empty()
        && host.trim_end_matches('.').split('.').all(|label| {
            !label.is_empty()
                && !label.starts_with('-')
                && !label.ends_with('-')
                && label
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b == b'-')
        })
}

fn validate_url(url: &str) -> Result<()> {
    let bad = || invalid("invalid HTTP, HTTPS or mailto hyperlink");
    if url.len() > 4096
        || !url
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"-._~:/?#[]@!$&'()*+,;=%".contains(&b))
    {
        return Err(bad());
    }
    for (i, _) in url.match_indices('%') {
        let value = url.get(i + 1..i + 3).ok_or_else(bad)?;
        if !value.bytes().all(|b| b.is_ascii_hexdigit())
            || u8::from_str_radix(value, 16).is_ok_and(|b| b.is_ascii_control() || b == b'\\')
        {
            return Err(bad());
        }
    }
    let (scheme, body) = url.split_once(':').ok_or_else(bad)?;
    if scheme.eq_ignore_ascii_case("mailto") {
        let email = body.split('?').next().unwrap_or_default();
        let (user, host) = email.split_once('@').ok_or_else(bad)?;
        if user.is_empty()
            || user.contains(['/', '#'])
            || host.contains(':')
            || !valid_authority(host)
        {
            return Err(bad());
        }
    } else {
        let host = body
            .strip_prefix("//")
            .and_then(|b| b.split(['/', '?', '#']).next())
            .ok_or_else(bad)?;
        if !(scheme.eq_ignore_ascii_case("https") || scheme.eq_ignore_ascii_case("http"))
            || !valid_authority(host)
        {
            return Err(bad());
        }
    }
    Ok(())
}

#[derive(Default)]
pub(super) struct Relationships<'a> {
    ns: &'static str,
    ids: HashSet<&'a str>,
    targets: HashMap<&'a str, &'a str>,
    retired: HashSet<String>,
    added: String,
    next: usize,
}

impl<'a> Relationships<'a> {
    pub(super) fn new(root: Node<'a, 'a>, strict: bool) -> Result<Self> {
        if !root.has_tag_name((PR, "Relationships")) {
            return Err(invalid("invalid Word relationships"));
        }
        let ns = if strict {
            namespaces::R_STRICT
        } else {
            namespaces::R_NORMAL
        };
        let hyperlink = format!("{ns}/hyperlink");
        let mut this = Self {
            ns,
            ..Self::default()
        };
        for node in root
            .children()
            .filter(|n| n.has_tag_name((PR, "Relationship")))
        {
            let id = node
                .attribute("Id")
                .ok_or_else(|| invalid("missing Word relationship ID"))?;
            if !this.ids.insert(id) {
                return Err(invalid("duplicate Word relationship ID"));
            }
            if node.attribute("Type") == Some(hyperlink.as_str())
                && node.attribute("TargetMode") == Some("External")
                && let Some(url) = node.attribute("Target")
            {
                this.targets.insert(id, url);
            }
        }
        Ok(this)
    }

    fn add(&mut self, url: &str) -> Result<String> {
        let id = loop {
            self.next += 1;
            let name = format!("rIdRustyLink{}", self.next);
            if !self.ids.contains(name.as_str()) {
                break name;
            }
        };
        let target = quick_xml::escape::escape(url);
        self.added.push_str(&format!(r#"<Relationship xmlns="{PR}" Id="{id}" Type="{}/hyperlink" Target="{target}" TargetMode="External"/>"#,self.ns));
        if self.added.len() > 4 << 20 {
            return Err(invalid("Word relationships too large"));
        }
        Ok(id)
    }

    fn finish(mut self, rels: &str, root: Node<'_, '_>, updated: &Document<'_>) -> Result<String> {
        // Shared relationships stay alive when another hyperlink or extension
        // still references them. Never rewrite a shared destination in place.
        for attr in updated.descendants().flat_map(|node| node.attributes()) {
            self.retired.remove(attr.value());
        }
        let mut edits = Vec::new();
        for n in root
            .children()
            .filter(|n| n.has_tag_name((PR, "Relationship")))
        {
            if n.attribute("Id")
                .is_some_and(|id| self.retired.contains(id))
            {
                edits.push((n.range(), String::new()));
            }
        }
        if !self.added.is_empty() {
            edits.push(append(rels, root, &self.added)?);
        }
        splice(rels, edits, 4 << 20)
    }
}

pub(super) fn append(rels: &str, root: Node<'_, '_>, value: &str) -> Result<Patch> {
    let source = &rels[root.range()];
    if source.ends_with("/>") {
        let name = source[1..]
            .split(|c: char| c.is_ascii_whitespace() || c == '/')
            .next()
            .unwrap();
        Ok((
            root.range().end - 2..root.range().end,
            format!(">{value}</{name}>"),
        ))
    } else {
        let at = root.range().start
            + source
                .rfind("</")
                .ok_or_else(|| invalid("missing relationships end"))?;
        Ok((at..at, value.to_owned()))
    }
}

pub(super) fn splice(xml: &str, edits: Vec<Patch>, limit: usize) -> Result<String> {
    let mut result = String::new();
    let mut pos = 0;
    for (range, replacement) in edits {
        if pos > range.start {
            return Err(invalid("overlapping hyperlink changes"));
        }
        result.push_str(&xml[pos..range.start]);
        result.push_str(&replacement);
        pos = range.end;
    }
    result.push_str(&xml[pos..]);
    if result.len() > limit {
        return Err(invalid("Word hyperlink output too large"));
    }
    Document::parse(&result)?;
    Ok(result)
}

pub(super) struct Chunk<'a> {
    pub(super) node: Node<'a, 'a>,
    pub(super) start: usize,
    pub(super) end: usize,
}

fn paragraph<'a>(
    xml: &str,
    ns: &str,
    p: Node<'a, 'a>,
    changes: &[Request<'_>],
    split: bool,
    rels: &mut Relationships<'_>,
    edits: &mut Vec<Patch>,
) -> Result<()> {
    let mut position = 0;
    let mut text = String::new();
    let mut chunks = Vec::new();
    let boundaries: Vec<_> = changes.iter().flat_map(|op| [op.start, op.end]).collect();
    for child in p.children().filter(Node::is_element) {
        if child.has_tag_name((ns, "pPr")) {
            continue;
        }
        let is_link = child.has_tag_name((ns, "hyperlink"));
        let start = position;
        if !is_link && !child.has_tag_name((ns, "r")) {
            if child.tag_name().namespace() != Some(ns)
                || !matches!(
                    child.tag_name().name(),
                    "bookmarkStart"
                        | "bookmarkEnd"
                        | "commentRangeStart"
                        | "commentRangeEnd"
                        | "proofErr"
                        | "permStart"
                        | "permEnd"
                )
            {
                return Err(invalid("expected a simple Word paragraph for hyperlinks"));
            }
        } else {
            let mut nodes = Vec::new();
            for node in child.descendants().skip(1).filter(Node::is_element) {
                if node.has_tag_name((ns, "rPr"))
                    || node.ancestors().any(|a| a.has_tag_name((ns, "rPr")))
                {
                    continue;
                }
                if is_link && node.has_tag_name((ns, "r")) && node.parent() == Some(child) {
                    continue;
                }
                if !node.parent().is_some_and(|r| r.has_tag_name((ns, "r"))) {
                    return Err(invalid("unsupported markup in hyperlink range"));
                }
                if node.has_tag_name((ns, "t")) && node.children().all(|n| n.is_text()) {
                    let s = node.text().unwrap_or_default();
                    if s.is_empty() {
                        continue;
                    }
                    text.push_str(s);
                } else if node.has_tag_name((ns, "tab")) {
                    text.push('\t');
                } else if node.has_tag_name((ns, "commentReference")) && !is_link {
                    continue;
                } else {
                    return Err(invalid("cannot change links in a complex Word paragraph"));
                }
                position += format::length(node);
                nodes.push(node);
            }
            if split && !is_link {
                let left = boundaries.partition_point(|v| *v <= start);
                let right = boundaries.partition_point(|v| *v < position);
                if left < right {
                    let mut cuts: Vec<_> =
                        boundaries[left..right].iter().map(|n| n - start).collect();
                    cuts.dedup();
                    cuts.push(position - start);
                    edits.push(format::split_plain(xml, ns, child, &nodes, &cuts)?);
                }
            }
        }
        chunks.push(Chunk {
            node: child,
            start,
            end: position,
        });
    }
    if changes.iter().any(|c| c.from != text || c.end > position) {
        return Err(Error::Conflict);
    }
    if split {
        return Ok(());
    }
    for op in changes {
        let start = chunks.partition_point(|c| c.end <= op.start);
        let stop = chunks.partition_point(|c| c.start < op.end);
        if start >= stop || chunks[start].start != op.start || chunks[stop - 1].end != op.end {
            return Err(invalid("select the whole Word hyperlink"));
        }
        let selected = &chunks[start..stop];
        let (url, expected) = match op.action {
            Action::Comment { id, new, remove } => {
                super::comments::anchor(ns, &chunks, start..stop, id, new, remove, edits)?;
                continue;
            }
            Action::Link { url, expected } => (url, expected),
        };
        let first = selected[0].node;
        if selected.len() == 1 && first.has_tag_name((ns, "hyperlink")) {
            if first.attribute((ns, "anchor")).is_some()
                || first.attribute((ns, "docLocation")).is_some()
            {
                return Err(invalid("cannot retarget bookmark links"));
            }
            let attr = first
                .attribute_node((rels.ns, "id"))
                .ok_or_else(|| invalid("missing Word link ID"))?;
            let old = *rels
                .targets
                .get(attr.value())
                .ok_or_else(|| invalid("missing Word link relationship"))?;
            if expected.is_some_and(|expected| expected != old) {
                return Err(Error::Conflict);
            }
            if Some(old) == url {
                continue;
            }
            rels.retired.insert(attr.value().to_owned());
            if let Some(url) = url {
                edits.push((attr.range_value(), rels.add(url)?));
            } else {
                let left = first
                    .first_child()
                    .ok_or_else(|| invalid("empty Word link"))?
                    .range()
                    .start;
                let right = first.last_child().unwrap().range().end;
                edits.push((first.range().start..left, String::new()));
                edits.push((right..first.range().end, String::new()));
            }
        } else {
            if expected.is_some() {
                return Err(Error::Conflict);
            }
            let url = url.ok_or_else(|| invalid("no hyperlink in selection"))?;
            if selected
                .iter()
                .any(|c| !c.node.has_tag_name((ns, "r")) || c.start == c.end)
            {
                return Err(invalid("hyperlinks cannot cross bookmarks or other links"));
            }
            let id = rels.add(url)?;
            let a = first.range().start;
            let b = selected.last().unwrap().node.range().end;
            // Do not rebind prefixes used by the original children.
            let w = p.lookup_prefix(ns).unwrap_or("w");
            let r = p.lookup_prefix(rels.ns).unwrap_or("r");
            if w == r
                || p.lookup_namespace_uri(Some(w)).is_some_and(|uri| uri != ns)
                || p.lookup_namespace_uri(Some(r))
                    .is_some_and(|uri| uri != rels.ns)
            {
                return Err(invalid("Word hyperlink prefix collision"));
            }
            edits.push((
                a..a,
                format!(
                    r#"<{w}:hyperlink xmlns:{w}="{ns}" xmlns:{r}="{}" {r}:id="{id}">"#,
                    rels.ns
                ),
            ));
            edits.push((b..b, format!("</{w}:hyperlink>")));
        }
    }
    Ok(())
}

pub(super) fn process(
    xml: &str,
    ns: &str,
    changes: &HashMap<usize, Vec<Request<'_>>>,
    split: bool,
    rels: &mut Relationships<'_>,
) -> Result<String> {
    let dom = Document::parse(xml)?;
    let body = dom
        .root_element()
        .children()
        .find(|c| c.has_tag_name((ns, "body")))
        .ok_or_else(|| invalid("missing Word body"))?;
    let mut index = 0;
    let mut seen = 0;
    let mut edits = Vec::new();
    let mut guards = Vec::new();
    let mut growth = 0;
    for block in body.children().filter(Node::is_element) {
        if seen == changes.len() {
            break;
        }
        if block.has_tag_name((ns, "p")) {
            if let Some(ops) = changes.get(&index) {
                guards.push((block.range(), String::new()));
                let before = edits.len();
                paragraph(xml, ns, block, ops, split, rels, &mut edits)?;
                for (range, value) in &edits[before..] {
                    growth += value.len().saturating_sub(range.len());
                }
                if growth > MAX_XML {
                    return Err(invalid("hyperlink document too large"));
                }
                seen += 1;
            }
            index += 1;
        } else if !block.has_tag_name((ns, "tbl"))
            && block.descendants().any(|n| n.has_tag_name((ns, "p")))
        {
            return Err(invalid("ambiguous Word paragraph indices"));
        }
    }
    if seen != changes.len() {
        return Err(invalid("unknown Word hyperlink paragraph"));
    }
    check_fields(ns, body, &guards)?;
    splice(xml, edits, MAX_XML)
}

pub(super) fn apply(bytes: &[u8], strict: bool, edits: &[Edit]) -> Result<Vec<u8>> {
    let mut groups = HashMap::<usize, Vec<Request<'_>>>::new();
    for edit in edits {
        let Edit::PatchLink {
            paragraph,
            from,
            start,
            end,
            url,
            expected_url,
        } = edit
        else {
            continue;
        };
        if *start >= *end {
            return Err(invalid("empty Word hyperlink selection"));
        }
        if let Some(target) = url {
            validate_url(target)?;
        }
        groups.entry(*paragraph).or_default().push(Request {
            from,
            start: *start,
            end: *end,
            action: Action::Link {
                url: url.as_deref(),
                expected: expected_url.as_deref(),
            },
        });
    }
    for changes in groups.values_mut() {
        changes.sort_by_key(|op| op.start);
        if changes.windows(2).any(|w| w[0].end > w[1].start) {
            return Err(invalid("overlapping Word hyperlink selections"));
        }
    }
    let ns = if strict {
        namespaces::WORD.0
    } else {
        namespaces::WORD.1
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
    let has_part = zip.index_for_name(RELS).is_some();
    let rel_xml = if has_part {
        package::xml(&mut zip, RELS, 4 << 20)?
    } else {
        format!(r#"<Relationships xmlns="{PR}"/>"#)
    };
    let rel_doc = Document::parse(&rel_xml)?;
    let mut rels = Relationships::new(rel_doc.root_element(), strict)?;
    let split = process(&xml, ns, &groups, true, &mut rels)?;
    let updated = process(&split, ns, &groups, false, &mut rels)?;
    if xml == updated {
        return Ok(bytes.to_vec());
    }
    let relationships = rels.finish(
        &rel_xml,
        rel_doc.root_element(),
        &Document::parse(&updated)?,
    )?;
    let mut changes = HashMap::from([(PART.to_owned(), updated)]);
    if has_part {
        changes.insert(RELS.to_owned(), relationships);
        package::patch(bytes, changes)
    } else {
        package::patch_with_new_part(bytes, changes, Some((RELS, &relationships)))
    }
}
