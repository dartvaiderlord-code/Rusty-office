//! Targeted text and formatting edits against the imported package. Never serialize the projected
//! model back to disk: producer extensions and relationship IDs can be lost.
mod comments;
mod equation;
mod fields;
mod format;
mod links;
mod page;
mod relocate;
mod resize;
mod stories;
mod tables;
use super::Edit;
use crate::{Error, Result, invalid, namespaces, package};
use format::Formatting;
use roxmltree::Node;
use std::collections::{HashMap, HashSet};
use std::io::Cursor;
use std::ops::Range;
pub(crate) use stories::word_stories;
pub(crate) use tables::properties::table_properties;
pub(crate) use tables::table_styles;
pub use tables::{
    TableStyle,
    properties::{
        Border as TableBorder, Cell as CellProperties, Side as TableSide, TableProperties,
    },
};

const PART: &str = "word/document.xml";
const MAX_XML: usize = 32 << 20;
const SPACE: (&str, &str) = ("http://www.w3.org/XML/1998/namespace", "space");
type Patch = (Range<usize>, String);

#[derive(Hash, Eq, PartialEq)]
enum Target {
    Paragraph(usize),
    Cell(usize, usize, usize),
}

struct Change<'a> {
    from: &'a str,
    text: &'a str,
    fragments: Option<&'a [(String, String)]>,
    style: Option<Formatting<'a>>,
}

pub(crate) fn is_patch(edit: &Edit) -> bool {
    matches!(
        edit,
        Edit::PatchPageSetup { .. }
            | Edit::PatchParagraphLayout { .. }
            | Edit::PatchStory { .. }
            | Edit::PatchText { .. }
            | Edit::PatchCell { .. }
            | Edit::PatchFormat { .. }
            | Edit::PatchCellFormat { .. }
            | Edit::PatchTableStyle { .. }
            | Edit::PatchTableProperties { .. }
            | Edit::PatchPictureSize { .. }
            | Edit::PatchPictureMove { .. }
            | Edit::PatchEquation { .. }
            | Edit::PatchLink { .. }
            | Edit::PatchComment { .. }
    )
}

#[derive(Default)]
struct BlockLayouts<'a> {
    tables: HashMap<usize, &'a TableProperties>,
    paragraphs: HashMap<usize, &'a super::ParagraphLayout>,
}
impl BlockLayouts<'_> {
    fn is_empty(&self) -> bool {
        self.tables.is_empty() && self.paragraphs.is_empty()
    }
}

pub(crate) fn patch_text(bytes: &[u8], strict: bool, edits: &[Edit]) -> Result<Vec<u8>> {
    let mut pending = HashMap::new();
    let mut page_setup = None;
    let mut formatting = HashMap::new();
    let mut styles = HashMap::new();
    let mut layouts = BlockLayouts::default();
    let mut pictures = resize::Pictures::new();
    let mut equations = equation::Changes::new();
    let mut moves = 0;
    let mut links = false;
    let mut comments = false;
    let mut stories = false;
    let mut size = 0;
    for edit in edits {
        let (target, from, text, fragments) = match edit {
            Edit::PatchParagraphLayout { paragraph, layout } => {
                if layouts.paragraphs.insert(*paragraph, layout).is_some() {
                    return Err(invalid("duplicate paragraph layout target"));
                }
                continue;
            }
            Edit::PatchEquation {
                paragraph,
                index,
                from_mathml,
                latex,
            } => {
                if from_mathml.is_empty()
                    || from_mathml.len() > 128 << 10
                    || equations
                        .entry(*paragraph)
                        .or_default()
                        .insert(*index, (from_mathml, latex))
                        .is_some()
                {
                    return Err(invalid("duplicate or invalid equation patch"));
                }
                continue;
            }
            Edit::PatchPictureMove {
                paragraph,
                offset,
                from_width_px,
                from_height_px,
                to_paragraph,
                to_offset,
            } => {
                let key = (*offset, resize::extent(*from_width_px, *from_height_px)?);
                let request = pictures
                    .entry(*paragraph)
                    .or_default()
                    .entry(key)
                    .or_default();
                if moves >= 256
                    || request
                        .destination
                        .replace(relocate::Destination {
                            paragraph: *to_paragraph,
                            offset: *to_offset,
                            order: moves,
                        })
                        .is_some()
                {
                    return Err(invalid("duplicate or excessive picture moves"));
                }
                moves += 1;
                continue;
            }
            Edit::PatchPictureSize {
                paragraph,
                offset,
                from_width_px,
                from_height_px,
                width_px,
                height_px,
            } => {
                let key = (*offset, resize::extent(*from_width_px, *from_height_px)?);
                if pictures
                    .entry(*paragraph)
                    .or_default()
                    .entry(key)
                    .or_default()
                    .size
                    .replace(resize::extent(*width_px, *height_px)?)
                    .is_some()
                {
                    return Err(invalid("duplicate inline picture size patch"));
                }
                continue;
            }
            Edit::PatchTableProperties { table, properties } => {
                if layouts.tables.insert(*table, properties.as_ref()).is_some() {
                    return Err(invalid("duplicate table property patch"));
                }
                continue;
            }
            Edit::PatchTableStyle { table, style } => {
                if styles.insert(*table, style).is_some() {
                    return Err(invalid("duplicate table style patch"));
                }
                continue;
            }
            Edit::PatchPageSetup { setup } => {
                if page_setup.replace(setup).is_some() {
                    return Err(invalid("duplicate page setup patch"));
                }
                continue;
            }
            Edit::PatchStory { .. } => {
                stories = true;
                continue;
            }
            Edit::PatchComment { .. } => {
                comments = true;
                continue;
            }
            Edit::PatchLink { .. } => {
                links = true;
                continue;
            }
            Edit::PatchText {
                paragraph,
                from,
                text,
                fragments,
            } => (
                Target::Paragraph(*paragraph),
                from,
                text,
                fragments.as_deref(),
            ),
            Edit::PatchCell {
                table,
                row,
                column,
                from,
                text,
            } => (Target::Cell(*table, *row, *column), from, text, None),
            Edit::PatchFormat {
                from,
                spans,
                format,
                style,
                page_break,
                ..
            }
            | Edit::PatchCellFormat {
                from,
                spans,
                format,
                style,
                page_break,
                ..
            } => {
                let target = match edit {
                    Edit::PatchFormat { paragraph, .. } => Target::Paragraph(*paragraph),
                    Edit::PatchCellFormat {
                        table, row, column, ..
                    } => Target::Cell(*table, *row, *column),
                    _ => unreachable!(),
                };
                let change = Change {
                    from,
                    text: from,
                    fragments: None,
                    style: Some(Formatting {
                        spans,
                        format: format.as_ref(),
                        style: style.as_deref(),
                        page_break: *page_break,
                    }),
                };
                if formatting.insert(target, change).is_some() {
                    return Err(invalid("duplicate formatting patch target"));
                }
                continue;
            }
            _ => return Err(invalid("Word patches cannot be mixed with model edits")),
        };
        size += text.len();
        if size > MAX_XML
            || text
                .chars()
                .any(|c| (c < ' ' && c != '\t') || matches!(c, '\u{fffe}' | '\u{ffff}'))
        {
            return Err(invalid(
                "expected inline text within the Word XML size limit",
            ));
        }
        let change = Change {
            from,
            text,
            fragments,
            style: None,
        };
        if pending.insert(target, change).is_some() {
            return Err(invalid("duplicate text patch target"));
        }
    }

    // Coordinates for formatting and links refer to the final text. Commit
    // only after every phase has succeeded and the resulting model reopens.
    let mut edited = None;
    if !pending.is_empty() || !pictures.is_empty() || page_setup.is_some() {
        edited = Some(patch(
            bytes,
            strict,
            pending,
            HashMap::new(),
            pictures,
            BlockLayouts::default(),
            page_setup,
        )?);
    }
    if !equations.is_empty() {
        edited = Some(equation::apply(
            edited.as_deref().unwrap_or(bytes),
            strict,
            equations,
        )?);
    }
    if !formatting.is_empty() || !styles.is_empty() {
        edited = Some(patch(
            edited.as_deref().unwrap_or(bytes),
            strict,
            formatting,
            styles,
            HashMap::new(),
            BlockLayouts::default(),
            None,
        )?);
    }
    // A selected cell can override a newly applied table palette.
    if !layouts.is_empty() {
        edited = Some(patch(
            edited.as_deref().unwrap_or(bytes),
            strict,
            HashMap::new(),
            HashMap::new(),
            HashMap::new(),
            layouts,
            None,
        )?);
    }
    if links {
        edited = Some(links::apply(
            edited.as_deref().unwrap_or(bytes),
            strict,
            edits,
        )?);
    }
    if stories {
        edited = Some(stories::apply(
            edited.as_deref().unwrap_or(bytes),
            strict,
            edits,
        )?);
    }
    if comments {
        return comments::apply(edited.as_deref().unwrap_or(bytes), strict, edits);
    }
    Ok(edited.unwrap_or_else(|| bytes.to_vec()))
}

fn patch(
    bytes: &[u8],
    strict: bool,
    mut pending: HashMap<Target, Change<'_>>,
    mut styles: HashMap<usize, &TableStyle>,
    mut pictures: resize::Pictures,
    mut layouts: BlockLayouts<'_>,
    page_setup: Option<&super::pages::Setup>,
) -> Result<Vec<u8>> {
    let mut rows = HashSet::new();
    let mut tables = HashSet::new();
    for target in pending.keys() {
        if let Target::Cell(table, row, _) = target {
            rows.insert((*table, *row));
            tables.insert(*table);
        }
    }
    let ns = if strict {
        namespaces::WORD.0
    } else {
        namespaces::WORD.1
    };
    let mut zip = zip::ZipArchive::new(Cursor::new(bytes))?;
    let rels = package::xml(&mut zip, "_rels/.rels", 4 << 20)?;
    let links = roxmltree::Document::parse(&rels)?;
    if !links.root_element().children().any(|n| {
        n.has_tag_name("Relationship")
            && n.attribute("Type")
                .is_some_and(|s| s.ends_with("/officeDocument"))
            && n.attribute("Target")
                .is_some_and(|s| s.trim_start_matches('/') == PART)
    }) {
        return Err(invalid("nonstandard Word main part"));
    }
    let xml = package::xml(&mut zip, PART, MAX_XML as u64)?;
    let dom = roxmltree::Document::parse(&xml)?;
    let body = dom
        .root_element()
        .children()
        .find(|n| n.has_tag_name((ns, "body")))
        .ok_or_else(|| invalid("missing Word body"))?;

    // Visit each source block only once. Unchanged blocks (including complex
    // fields, shapes and equations) are copied verbatim without interpretation.
    let mut patches = Vec::new();
    if let Some(setup) = page_setup {
        page::apply(&xml, ns, body, setup, &mut patches)?;
    }
    let mut budget = MAX_XML;
    let mut moved = relocate::Drawings::default();
    let (mut paragraph, mut table) = (0, 0);
    for block in body.children().filter(Node::is_element) {
        if pending.is_empty() && styles.is_empty() && pictures.is_empty() && layouts.is_empty() {
            break;
        }
        if block.has_tag_name((ns, "p")) {
            if let Some(layout) = layouts.paragraphs.remove(&paragraph) {
                let item = format::layout(&xml, ns, block, layout)?;
                budget = budget
                    .checked_sub(item.1.len())
                    .ok_or_else(|| invalid("Word layout exceeds XML limit"))?;
                patches.push(item);
            }
            if let Some(requests) = pictures.remove(&paragraph) {
                resize::apply(ns, paragraph, block, &requests, &mut patches, &mut moved)?;
            }
            if let Some(change) = pending.remove(&Target::Paragraph(paragraph)) {
                update(&xml, ns, block, change, &mut patches, &mut budget)?;
            }
            paragraph += 1;
        } else if block.has_tag_name((ns, "tbl")) {
            if let Some(layout) = layouts.tables.remove(&table) {
                tables::properties::apply(&xml, ns, block, layout, &mut patches, &mut budget)?;
            }
            if let Some(style) = styles.remove(&table) {
                tables::apply(&xml, ns, block, style, &mut patches, &mut budget)?;
            }
            if !tables.contains(&table) {
                table += 1;
                continue;
            }
            if block.children().any(|n| {
                !n.has_tag_name((ns, "tr")) && n.descendants().any(|c| c.has_tag_name((ns, "tr")))
            }) {
                return Err(invalid("ambiguous table row indices"));
            }
            for (row, tr) in block
                .children()
                .filter(|n| n.has_tag_name((ns, "tr")))
                .enumerate()
            {
                if !rows.contains(&(table, row)) {
                    continue;
                }
                check_row(ns, tr)?;
                for (column, tc) in tr
                    .children()
                    .filter(|n| n.has_tag_name((ns, "tc")))
                    .enumerate()
                {
                    if let Some(change) = pending.remove(&Target::Cell(table, row, column)) {
                        let p = cell_paragraph(ns, tc)?;
                        update(&xml, ns, p, change, &mut patches, &mut budget)?;
                    }
                }
            }
            table += 1;
        } else if block
            .descendants()
            .any(|n| n.has_tag_name((ns, "p")) || n.has_tag_name((ns, "tbl")))
        {
            return Err(invalid(
                "ambiguous body indices inside a Word content control",
            ));
        }
    }
    if !pending.is_empty() || !styles.is_empty() || !pictures.is_empty() || !layouts.is_empty() {
        return Err(invalid("unknown Word patch target"));
    }
    if patches.is_empty() {
        return Ok(bytes.to_vec());
    }
    let mut output = assemble(&xml, ns, body, patches)?;
    if !moved.is_empty() {
        output = moved.place(&output, ns)?;
    }
    if output == xml {
        return Ok(bytes.to_vec());
    }
    roxmltree::Document::parse(&output)?;
    package::patch(bytes, HashMap::from([(PART.into(), output)]))
}

fn assemble(xml: &str, ns: &str, body: Node<'_, '_>, mut patches: Vec<Patch>) -> Result<String> {
    // A table's properties and its cell text can be patched in one request.
    patches.sort_by_key(|(range, _)| (range.start, range.end));
    check_fields(ns, body, &patches)?;
    let mut output = String::with_capacity(xml.len());
    let mut cursor = 0;
    for (range, value) in patches {
        if range.start < cursor {
            return Err(invalid("overlapping Word text patches"));
        }
        output.push_str(&xml[cursor..range.start]);
        output.push_str(&value);
        cursor = range.end;
    }
    output.push_str(&xml[cursor..]);
    if output.len() > MAX_XML {
        return Err(invalid("edited Word XML exceeds 32 MiB"));
    }
    Ok(output)
}

// A complex field such as a table of contents can span several paragraphs.
// A text-only paragraph between its delimiters may be a cached field result.
fn check_fields(ns: &str, body: Node<'_, '_>, patches: &[Patch]) -> Result<()> {
    let mut depth = 0usize;
    let mut changes = patches.iter().peekable();
    for field in body
        .descendants()
        .filter(|n| n.has_tag_name((ns, "fldChar")))
    {
        while changes
            .peek()
            .is_some_and(|(span, _)| span.start < field.range().start)
        {
            if depth != 0 {
                return Err(invalid("cannot edit the result of a Word field"));
            }
            changes.next();
        }
        if changes.peek().is_none() {
            return Ok(());
        }
        match field.attribute((ns, "fldCharType")) {
            Some("begin") => depth += 1,
            Some("end") if depth > 0 => depth -= 1,
            Some("separate") if depth > 0 => (),
            _ => return Err(invalid("ambiguous complex field boundaries")),
        }
    }
    if depth > 0 && changes.next().is_some() {
        return Err(invalid("unterminated Word field"));
    }
    Ok(())
}

fn check_row(ns: &str, tr: Node<'_, '_>) -> Result<()> {
    if tr.descendants().any(|n| {
        n.tag_name().namespace() == Some(ns)
            && matches!(
                n.tag_name().name(),
                "gridBefore" | "gridSpan" | "vMerge" | "hMerge" | "sdt" | "customXml"
            )
    }) {
        return Err(invalid("text patches require unmerged table rows"));
    }
    Ok(())
}

fn cell_paragraph<'a>(ns: &str, tc: Node<'a, 'a>) -> Result<Node<'a, 'a>> {
    let mut contents = tc
        .children()
        .filter(|n| n.is_element() && !n.has_tag_name((ns, "tcPr")));
    let p = contents.next().filter(|n| n.has_tag_name((ns, "p")));
    p.filter(|_| contents.next().is_none())
        .ok_or_else(|| invalid("cell must contain exactly one paragraph"))
}

// Field results count towards offsets but are never editable. Retain the
// original relationship, tooltip and run styles of ordinary hyperlinks.
fn update(
    xml: &str,
    ns: &str,
    p: Node<'_, '_>,
    change: Change<'_>,
    out: &mut Vec<Patch>,
    budget: &mut usize,
) -> Result<()> {
    let fields = fields::ranges(ns, p)?;
    let mut nodes = Vec::new();
    let mut actual = String::new();
    let mut math_end = 0;
    for n in p.descendants().filter(Node::is_element) {
        // Embedded w:r, w:t and legacy symbols are equation content, not
        // text runs addressed by the surrounding paragraph's offsets.
        if n.range().start < math_end {
            continue;
        }
        if n.has_tag_name((namespaces::MATH.1, "oMath"))
            || n.has_tag_name((namespaces::MATH.0, "oMath"))
        {
            math_end = n.range().end;
            continue;
        }
        if n.tag_name().namespace() != Some(ns) {
            continue;
        }
        match n.tag_name().name() {
            "t" => {
                let container = n
                    .parent()
                    .filter(|r| r.has_tag_name((ns, "r")))
                    .and_then(|r| r.parent());
                if !container.is_some_and(|c| {
                    c == p
                        || ((c.has_tag_name((ns, "hyperlink"))
                            || c.has_tag_name((ns, "fldSimple")))
                            && c.parent() == Some(p))
                }) || n.children().any(|child| !child.is_text())
                {
                    return Err(invalid("unsupported text inside a Word object"));
                }
                let s = n.text().unwrap_or_default();
                if s.contains(['\n', '\r', '\t']) {
                    return Err(invalid(
                        "expected tab and break elements, not raw control characters",
                    ));
                }
                if !s.is_empty() {
                    actual.push_str(s);
                    nodes.push(n);
                }
            }
            "tab" if n.parent().is_some_and(|r| r.has_tag_name((ns, "r"))) => {
                actual.push('\t');
                nodes.push(n);
            }
            "ins" | "del" | "moveFrom" | "moveTo" | "sdt" | "br" | "cr" | "sym"
            | "noBreakHyphen" | "softHyphen" => {
                return Err(invalid(
                    "cannot patch a paragraph containing revisions or non-text content",
                ));
            }
            _ => (),
        }
    }
    if actual != change.from {
        return Err(Error::Conflict);
    }
    let locked = fields::locks(&nodes, &fields)?;
    if let Some(style) = change.style {
        if !fields.is_empty() {
            fields::check_spans(&nodes, &locked, &style)?;
        }
        return format::apply(xml, ns, p, style, &nodes, out, budget);
    }
    if actual == change.text {
        return Ok(());
    }
    if actual.is_empty() {
        if change.text.contains('\t') || change.fragments.is_some() {
            return Err(invalid("expected plain text for an empty paragraph"));
        }
        return fill_empty(xml, ns, p, change.text, out);
    }
    if let Some(fragments) = change.fragments {
        let mut before = change.from;
        let mut after = change.text;
        let mut remaining = nodes.as_slice();
        let mut protected = locked.as_slice();
        for (old, new) in fragments {
            before = before.strip_prefix(old).ok_or(Error::Conflict)?;
            after = after.strip_prefix(new).ok_or(Error::Conflict)?;
            let mut size = 0;
            let mut count = 0;
            while size < old.len() {
                let n = remaining.get(count).ok_or(Error::Conflict)?;
                size += if n.tag_name().name() == "tab" {
                    1
                } else {
                    n.text().unwrap_or_default().len()
                };
                count += 1;
            }
            if size != old.len() || count == 0 {
                return Err(invalid("fragment must follow Word text boundaries"));
            }
            fields::patch(
                xml,
                &remaining[..count],
                &protected[..count],
                old,
                new,
                out,
                budget,
            )?;
            protected = &protected[count..];
            remaining = &remaining[count..];
        }
        if !before.is_empty() || !after.is_empty() {
            return Err(Error::Conflict);
        }
    } else {
        fields::patch(xml, &nodes, &locked, change.from, change.text, out, budget)?;
    }
    Ok(())
}

fn fill_empty(
    xml: &str,
    ns: &str,
    p: Node<'_, '_>,
    text: &str,
    out: &mut Vec<Patch>,
) -> Result<()> {
    // A picture-only paragraph may receive text in the same transaction
    // that moves its last drawing elsewhere. Never write into a removed run.
    let removed = |node: Node<'_, '_>| {
        out.iter()
            .rev()
            .take_while(|(span, _)| span.start >= p.range().start)
            .any(|(span, value)| value.is_empty() && *span == node.range())
    };
    let mut run = None;
    for child in p.children().filter(Node::is_element) {
        if child.has_tag_name((ns, "pPr")) {
            continue;
        }
        if !child.has_tag_name((ns, "r")) {
            return Err(invalid("cannot insert text into an object-only paragraph"));
        }
        if child.children().any(|n| n.has_tag_name((ns, "drawing"))) && removed(child) {
            continue;
        }
        if child.children().any(|n| {
            n.is_element()
                && !n.has_tag_name((ns, "rPr"))
                && !n.has_tag_name((ns, "t"))
                && !(n.has_tag_name((ns, "drawing")) && removed(n))
        }) {
            return Err(invalid("cannot insert text into an object-only paragraph"));
        }
        run.get_or_insert(child);
    }
    let parent = run.unwrap_or(p);
    let r = parent.range();
    let escaped = quick_xml::escape::escape(text);
    let addition = if run.is_some() {
        format!(r#"<w:t xmlns:w="{ns}" xml:space="preserve">{escaped}</w:t>"#)
    } else {
        format!(r#"<w:r xmlns:w="{ns}"><w:t xml:space="preserve">{escaped}</w:t></w:r>"#)
    };
    let tag = &xml[r.clone()];
    if tag.ends_with("/>") {
        let name = tag[1..]
            .split(|c: char| c.is_ascii_whitespace() || c == '/')
            .next()
            .unwrap();
        out.push((r.end - 2..r.end, format!(">{addition}</{name}>")));
    } else {
        let at = r.start + tag.rfind("</").ok_or_else(|| invalid("missing end tag"))?;
        out.push((at..at, addition));
    }
    Ok(())
}

// Retain actual tab elements. Changing the number of tabs is a structural edit.
fn segment(
    xml: &str,
    nodes: &[Node<'_, '_>],
    old: &str,
    new: &str,
    out: &mut Vec<Patch>,
) -> Result<()> {
    let mut before = old.split('\t');
    let mut after = new.split('\t');
    for group in nodes.split(|n| n.tag_name().name() == "tab") {
        let old = before.next().ok_or(Error::Conflict)?;
        let new = after.next().ok_or_else(|| invalid("cannot remove a tab"))?;
        if old != new {
            if group.is_empty() {
                return Err(invalid("missing text beside tab"));
            }
            replace(xml, group, old, new, out)?;
        }
    }
    if before.next().is_some() || after.next().is_some() {
        return Err(invalid("cannot insert a tab"));
    }
    Ok(())
}

// Keep the unchanged prefix and suffix in their original runs. Use scalar
// boundaries throughout, including when a replacement spans several text nodes.
fn replace(
    xml: &str,
    nodes: &[Node<'_, '_>],
    old: &str,
    new: &str,
    out: &mut Vec<Patch>,
) -> Result<()> {
    let prefix: usize = old
        .chars()
        .zip(new.chars())
        .take_while(|(a, b)| a == b)
        .map(|(c, _)| c.len_utf8())
        .sum();
    let suffix: usize = old[prefix..]
        .chars()
        .rev()
        .zip(new[prefix..].chars().rev())
        .take_while(|(a, b)| a == b)
        .map(|(c, _)| c.len_utf8())
        .sum();
    let end = old.len() - suffix;
    let mut replacement = &new[prefix..new.len() - suffix];
    let mut pos = 0;
    let mut context = None;
    for &node in nodes {
        let original = node.text().unwrap_or_default();
        let next = pos + original.len();
        if next < prefix || (next == prefix && end > prefix) {
            pos = next;
            continue;
        }
        let parent = node.parent().and_then(|r| r.parent());
        if context.is_some() && context != parent {
            return Err(invalid("replacement crosses a hyperlink boundary"));
        }
        context = parent;
        let start = prefix.saturating_sub(pos);
        let stop = end.min(next) - pos;
        let cut = if end <= next {
            replacement.len()
        } else {
            let width = original[start..stop].chars().count();
            replacement
                .char_indices()
                .nth(width)
                .map_or(replacement.len(), |(i, _)| i)
        };
        let value = format!(
            "{}{}{}",
            &original[..start],
            &replacement[..cut],
            &original[stop..]
        );
        if value != original {
            write_text(xml, node, &value, out)?;
        }
        if end <= next {
            break;
        }
        replacement = &replacement[cut..];
        pos = next;
    }
    Ok(())
}

fn write_text(xml: &str, n: Node<'_, '_>, value: &str, out: &mut Vec<Patch>) -> Result<()> {
    if value.starts_with(' ') || value.ends_with(' ') {
        if let Some(space) = n.attribute_node(SPACE) {
            if space.value() != "preserve" {
                out.push((space.range_value(), "preserve".into()));
            }
        } else {
            let at = n.range().start
                + xml[n.range()]
                    .find(|c: char| c.is_ascii_whitespace() || c == '>')
                    .ok_or_else(|| invalid("missing Word text tag"))?;
            out.push((at..at, r#" xml:space="preserve""#.into()));
        }
    }
    let text = n
        .first_child()
        .ok_or_else(|| invalid("missing Word text content"))?;
    out.push((text.range(), quick_xml::escape::escape(value).into_owned()));
    Ok(())
}
