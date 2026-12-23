//! Guarded direct formatting in the original WordprocessingML story.
//! Keep property order, namespace bindings and unrelated attributes from the producer.
use super::{MAX_XML, Patch, Result, invalid};
use crate::namespaces;
use crate::word::{Align, Font, FormatSpan, ParagraphFormat, Script};
use roxmltree::Node;
use std::collections::BTreeMap;

pub(super) struct Formatting<'a> {
    pub spans: &'a [FormatSpan],
    pub format: Option<&'a ParagraphFormat>,
    pub style: Option<&'a str>,
    pub page_break: Option<bool>,
}

// CT_PPr and CT_RPr sequence order. Existing extensions and property revisions
// remain in the document even when the editor has no model for them.
const P_ORDER: &[&str] = &[
    "pStyle",
    "keepNext",
    "keepLines",
    "pageBreakBefore",
    "framePr",
    "widowControl",
    "numPr",
    "suppressLineNumbers",
    "pBdr",
    "shd",
    "tabs",
    "suppressAutoHyphens",
    "kinsoku",
    "wordWrap",
    "overflowPunct",
    "topLinePunct",
    "autoSpaceDE",
    "autoSpaceDN",
    "bidi",
    "adjustRightInd",
    "snapToGrid",
    "spacing",
    "ind",
    "contextualSpacing",
    "mirrorIndents",
    "suppressOverlap",
    "jc",
    "textDirection",
    "textAlignment",
    "textboxTightWrap",
    "outlineLvl",
    "divId",
    "cnfStyle",
    "rPr",
    "sectPr",
    "pPrChange",
];
const R_ORDER: &[&str] = &[
    "rStyle",
    "rFonts",
    "b",
    "bCs",
    "i",
    "iCs",
    "caps",
    "smallCaps",
    "strike",
    "dstrike",
    "outline",
    "shadow",
    "emboss",
    "imprint",
    "noProof",
    "snapToGrid",
    "vanish",
    "webHidden",
    "color",
    "spacing",
    "w",
    "kern",
    "position",
    "sz",
    "szCs",
    "highlight",
    "u",
    "effect",
    "bdr",
    "shd",
    "fitText",
    "vertAlign",
    "rtl",
    "cs",
    "em",
    "lang",
    "eastAsianLayout",
    "specVanish",
    "oMath",
    "rPrChange",
];

pub(super) type Attrs = BTreeMap<&'static str, Option<String>>;
#[derive(Default)]
struct Props(
    BTreeMap<&'static str, Attrs>,
    BTreeMap<&'static str, String>,
);
impl Props {
    fn set(&mut self, tag: &'static str, name: &'static str, value: impl ToString) {
        self.0
            .entry(tag)
            .or_default()
            .insert(name, Some(value.to_string()));
    }
    fn clear(&mut self, tag: &'static str, names: &[&'static str]) {
        for &name in names {
            self.0.entry(tag).or_default().insert(name, None);
        }
    }
    fn value(&mut self, name: &'static str, value: impl ToString) {
        self.set(name, "val", value);
    }
    fn flag(&mut self, name: &'static str, enable: Option<bool>) {
        if let Some(on) = enable {
            self.value(name, u8::from(on));
        }
    }
}

fn valid_name(s: &str, max: usize) -> bool {
    !s.trim().is_empty()
        && s.encode_utf16().count() <= max
        && !s
            .chars()
            .any(|c| c.is_control() || matches!(c, '\u{fffe}' | '\u{ffff}'))
}

fn font_props(font: &Font) -> Result<Props> {
    let mut props = Props::default();
    for (name, state) in [
        ("b", font.bold),
        ("bCs", font.bold),
        ("i", font.italic),
        ("iCs", font.italic),
        ("strike", font.strike),
        ("caps", font.all_caps),
        ("smallCaps", font.small_caps),
    ] {
        props.flag(name, state);
    }
    if font.all_caps == Some(true) && font.small_caps == Some(true) {
        return Err(invalid("conflicting Word caps styles"));
    }
    if let Some(v) = font.underline {
        props.value("u", if v { "single" } else { "none" });
    }
    if let Some(name) = &font.family {
        if !valid_name(name, 128) {
            return Err(invalid("invalid font name"));
        }
        for slot in ["ascii", "hAnsi", "eastAsia", "cs"] {
            props.set("rFonts", slot, name);
        }
        props.clear(
            "rFonts",
            &[
                "asciiTheme",
                "hAnsiTheme",
                "eastAsiaTheme",
                "cstheme",
                "csTheme",
            ],
        );
    }
    if let Some(points) = font.points {
        if !(1.0..=1638.0).contains(&points) {
            return Err(invalid("invalid font size"));
        }
        let size = (points * 2.0).round() as u32;
        props.value("sz", size);
        props.value("szCs", size);
    }
    if let Some(color) = &font.color {
        if color != "auto" && (color.len() != 6 || !color.bytes().all(|b| b.is_ascii_hexdigit())) {
            return Err(invalid("expected RRGGBB or auto"));
        }
        props.value("color", color);
        props.clear("color", &["themeColor", "themeTint", "themeShade"]);
    }
    if let Some(color) = font.highlight.as_deref() {
        if !matches!(
            color,
            "black"
                | "blue"
                | "cyan"
                | "green"
                | "magenta"
                | "red"
                | "yellow"
                | "white"
                | "darkBlue"
                | "darkCyan"
                | "darkGreen"
                | "darkMagenta"
                | "darkRed"
                | "darkYellow"
                | "darkGray"
                | "lightGray"
                | "none"
        ) {
            return Err(invalid("invalid Word highlight color"));
        }
        props.value("highlight", color);
    }
    if let Some(script) = font.script {
        props.value(
            "vertAlign",
            match script {
                Script::Baseline => "baseline",
                Script::Subscript => "subscript",
                Script::Superscript => "superscript",
            },
        );
    }
    if props.0.is_empty() {
        return Err(invalid("missing font changes"));
    }
    Ok(props)
}

fn paragraph_props(ns: &str, change: &Formatting<'_>) -> Result<Props> {
    let mut props = Props::default();
    if let Some(style) = change.style {
        if !valid_name(style, 253) {
            return Err(invalid("invalid Word style ID"));
        }
        props.value("pStyle", style);
    }
    props.flag("pageBreakBefore", change.page_break);
    let Some(fmt) = change.format else {
        return Ok(props);
    };
    props.flag("keepNext", fmt.keep_next);
    props.flag("keepLines", fmt.keep_together);
    props.flag("widowControl", fmt.widow_control);
    let strict = ns == namespaces::WORD.0;
    if let Some(align) = &fmt.align {
        props.value(
            "jc",
            match align {
                Align::Left if strict => "start",
                Align::Right if strict => "end",
                Align::Left => "left",
                Align::Right => "right",
                Align::Center => "center",
                Align::Justify => "both",
            },
        );
    }
    if let Some(line) = fmt.line_spacing {
        if !(0.1..=100.0).contains(&line) {
            return Err(invalid("invalid line spacing"));
        }
        props.set("spacing", "line", (line * 240.0).round() as u32);
        props.set("spacing", "lineRule", "auto");
    }
    for (value, field, auto, lines) in [
        (fmt.before_pt, "before", "beforeAutospacing", "beforeLines"),
        (fmt.after_pt, "after", "afterAutospacing", "afterLines"),
    ] {
        if let Some(pt) = value {
            if !(0.0..=1584.0).contains(&pt) {
                return Err(invalid("invalid paragraph spacing"));
            }
            props.set("spacing", field, (pt * 20.0).round() as u32);
            props.set("spacing", auto, 0);
            props.clear("spacing", &[lines]);
        }
    }
    for pt in [fmt.left_pt, fmt.right_pt, fmt.first_line_pt]
        .into_iter()
        .flatten()
    {
        if !(-1584.0..=1584.0).contains(&pt) {
            return Err(invalid("invalid paragraph indentation"));
        }
    }
    if let Some(pt) = fmt.left_pt {
        props.clear("ind", &["left", "leftChars", "start", "startChars"]);
        props.set(
            "ind",
            if strict { "start" } else { "left" },
            (pt * 20.0).round() as i32,
        );
    }
    if let Some(pt) = fmt.right_pt {
        props.clear("ind", &["right", "rightChars", "end", "endChars"]);
        props.set(
            "ind",
            if strict { "end" } else { "right" },
            (pt * 20.0).round() as i32,
        );
    }
    if let Some(pt) = fmt.first_line_pt {
        props.clear(
            "ind",
            &["firstLine", "firstLineChars", "hanging", "hangingChars"],
        );
        props.set(
            "ind",
            if pt < 0.0 { "hanging" } else { "firstLine" },
            (pt.abs() * 20.0).round() as u32,
        );
    }
    Ok(props)
}

// The producer may use a default namespace, arbitrary prefixes, or local
// namespace bindings. Never assume that the literal prefix "w" is available.
pub(super) fn prefix<'a>(ns: &str, node: Node<'a, 'a>) -> Result<(&'a str, String)> {
    if let Some(name) = node.lookup_prefix(ns) {
        return Ok((name, String::new()));
    }
    for name in ["w", "fmtW"] {
        if node.lookup_namespace_uri(Some(name)).is_none() {
            return Ok((name, format!(r#" xmlns:{name}="{ns}""#)));
        }
    }
    Err(invalid("cannot bind Word formatting namespace"))
}

pub(super) fn fresh(ns: &str, parent: Node<'_, '_>, name: &str, attrs: &Attrs) -> Result<String> {
    let (w, extra) = prefix(ns, parent)?;
    let mut tag = format!("<{w}:{name}{extra}");
    for (key, value) in attrs {
        if let Some(v) = value {
            let v = quick_xml::escape::escape(v.as_str());
            tag.push_str(&format!(r#" {w}:{key}="{v}""#));
        }
    }
    tag.push_str("/>");
    Ok(tag)
}

pub(super) fn alter(xml: &str, ns: &str, node: Node<'_, '_>, attrs: &Attrs) -> Result<String> {
    let (w, mut addition) = prefix(ns, node)?;
    let mut edits = Vec::new();
    for (key, value) in attrs {
        let v = value
            .as_deref()
            .map(|s| quick_xml::escape::escape(s).into_owned());
        match (node.attribute_node((ns, *key)), v) {
            (Some(attr), Some(text)) => edits.push((attr.range_value(), text)),
            (Some(attr), None) => edits.push((attr.range(), String::new())),
            (None, Some(text)) => addition.push_str(&format!(r#" {w}:{key}="{text}""#)),
            (None, None) => (),
        }
    }
    if !addition.is_empty() {
        let at = tag_name_end(xml, node)?;
        edits.push((at..at, addition));
    }
    edits.sort_by_key(|(span, _)| span.start);
    let mut output = String::new();
    let mut pos = node.range().start;
    for (span, value) in edits {
        output.push_str(&xml[pos..span.start]);
        output.push_str(&value);
        pos = span.end;
    }
    output.push_str(&xml[pos..node.range().end]);
    Ok(output)
}

fn tag_name_end(xml: &str, node: Node<'_, '_>) -> Result<usize> {
    xml[node.range()]
        .find(|c: char| c.is_ascii_whitespace() || c == '>' || c == '/')
        .map(|n| node.range().start + n)
        .ok_or_else(|| invalid("missing Word tag"))
}

// Return the property element only. The caller either inserts it in place
// or puts it into a new text-only run cut at a selection boundary.
// Keep property ordering and arbitrary namespace prefixes even when the
// paragraph is empty or contains drawings instead of ordinary text.
pub(super) fn layout(
    xml: &str,
    ns: &str,
    owner: Node<'_, '_>,
    layout: &crate::word::ParagraphLayout,
) -> Result<Patch> {
    use crate::word::LineHeight;
    let mut props = Props::default();
    if let Some(line) = &layout.line {
        let (rule, units) = match line {
            LineHeight::ExactPt(n) if (0.05..=1584.).contains(n) => ("exact", n * 20.),
            LineHeight::MinimumPt(n) if (0.05..=1584.).contains(n) => ("atLeast", n * 20.),
            LineHeight::Multiple(n) if (0.1..=100.).contains(n) => ("auto", n * 240.),
            _ => return Err(invalid("invalid line height")),
        };
        props.set("spacing", "line", units.round() as u32);
        props.set("spacing", "lineRule", rule);
    }
    let old = group(ns, owner)?;
    let base = old.unwrap_or(owner);
    if let Some(tabs) = &layout.tabs {
        if tabs.len() > 128 {
            return Err(invalid("too many tab stops"));
        }
        let (w, extra) = prefix(ns, base)?;
        let mut content = format!("<{w}:tabs{extra}>");
        let mut last = None;
        for tab in tabs {
            let at = (tab.position_pt * 20.).round() as u32;
            let align = tab.align.as_str();
            if !(0.0..=1584.0).contains(&tab.position_pt)
                || last.is_some_and(|p| at <= p)
                || !matches!(
                    align,
                    "left" | "right" | "center" | "decimal" | "clear" | "bar"
                )
            {
                return Err(invalid("invalid or unordered tab stop"));
            }
            last = Some(at);
            content.push_str(&format!(r#"<{w}:tab {w}:val="{align}" {w}:pos="{at}"/>"#));
        }
        content.push_str(&format!("</{w}:tabs>"));
        props.0.entry("tabs").or_default();
        props.1.insert(
            "tabs",
            if tabs.is_empty() {
                String::new()
            } else {
                content
            },
        );
    }
    if let Some(mark) = &layout.mark {
        let existing = old
            .map(|p| {
                p.children()
                    .filter(|n| n.has_tag_name((ns, "rPr")))
                    .collect::<Vec<_>>()
            })
            .unwrap_or_default();
        if existing.len() > 1 {
            return Err(invalid("ambiguous paragraph mark"));
        }
        let changes = font_props(mark)?;
        // A new pPr must generate a nested rPr. With an existing pPr the
        // normal run property writer can also preserve unknown mark attributes.
        let nested = if let Some(group) = old {
            properties(xml, ns, group, existing.first().copied(), &changes)?
        } else {
            let (w, extra) = prefix(ns, owner)?;
            let mut out = format!("<{w}:rPr{extra}>");
            for name in R_ORDER {
                if let Some(attrs) = changes.0.get(name) {
                    out.push_str(&fresh(ns, owner, name, attrs)?);
                }
            }
            out.push_str(&format!("</{w}:rPr>"));
            out
        };
        props.0.entry("rPr").or_default();
        props.1.insert("rPr", nested);
    }
    if props.0.is_empty() {
        return Err(invalid("empty paragraph layout"));
    }
    direct(xml, ns, owner, &props)
}

fn properties(
    xml: &str,
    ns: &str,
    owner: Node<'_, '_>,
    old: Option<Node<'_, '_>>,
    requested: &Props,
) -> Result<String> {
    let (name, order) = if owner.has_tag_name((ns, "p")) {
        ("pPr", P_ORDER)
    } else {
        ("rPr", R_ORDER)
    };
    let base = old.unwrap_or(owner);
    let mut pending = BTreeMap::new();
    for (&tag, attrs) in &requested.0 {
        let rank = order
            .iter()
            .position(|v| *v == tag)
            .ok_or_else(|| invalid("unknown Word property"))?;
        pending.insert(rank, (tag, attrs));
    }
    let render = |name: &str, attrs: &Attrs, child: Option<Node<'_, '_>>| -> Result<String> {
        if let Some(nested) = requested.1.get(name) {
            return Ok(nested.clone());
        }
        match child {
            Some(c) => alter(xml, ns, c, attrs),
            None => fresh(ns, base, name, attrs),
        }
    };
    let mut inner = String::new();
    if let Some(group) = old {
        let raw = &xml[group.range()];
        if !raw.ends_with("/>") {
            let close = group.range().start
                + raw
                    .rfind("</")
                    .ok_or_else(|| invalid("invalid Word property group"))?;
            let mut cursor = group.range().start;
            for child in group.children().filter(Node::is_element) {
                if child.tag_name().namespace() != Some(ns) {
                    continue;
                }
                let tag = child.tag_name().name();
                let Some(rank) = order.iter().position(|v| *v == tag) else {
                    continue;
                };
                inner.push_str(&xml[cursor..child.range().start]);
                while pending
                    .first_key_value()
                    .is_some_and(|(key, _)| *key < rank)
                {
                    let (_, (name, attrs)) = pending.pop_first().unwrap();
                    inner.push_str(&render(name, attrs, None)?);
                }
                if let Some((_, attrs)) = pending.remove(&rank) {
                    inner.push_str(&render(tag, attrs, Some(child))?);
                } else if requested.0.contains_key(tag) {
                    return Err(invalid("duplicate or misordered Word property"));
                } else if (tag == "dstrike" && requested.0.contains_key("strike"))
                    || (tag == "smallCaps" && active(requested, "caps"))
                    || (tag == "caps" && active(requested, "smallCaps"))
                {
                    // Word forbids both members of each mutually exclusive pair.
                    // Drop the former choice only when the user replaces it.
                } else {
                    inner.push_str(&xml[child.range()]);
                }
                cursor = child.range().end;
            }
            inner.push_str(&xml[cursor..close]);
            for (_, (tag, attrs)) in pending {
                inner.push_str(&render(tag, attrs, None)?);
            }
            inner.push_str(&xml[close..group.range().end]);
            return Ok(inner);
        }
    }
    for (_, (tag, attrs)) in pending {
        inner.push_str(&render(tag, attrs, None)?);
    }
    if let Some(group) = old {
        return expand(xml, group, &inner);
    }
    let (w, extra) = prefix(ns, owner)?;
    Ok(format!("<{w}:{name}{extra}>{inner}</{w}:{name}>"))
}

fn active(props: &Props, key: &str) -> bool {
    props
        .0
        .get(key)
        .and_then(|a| a.get("val"))
        .and_then(Option::as_deref)
        == Some("1")
}

pub(super) fn expand(xml: &str, node: Node<'_, '_>, inner: &str) -> Result<String> {
    let tag = &xml[node.range().start + 1..tag_name_end(xml, node)?];
    let start = &xml[node.range().start..node.range().end - 2];
    Ok(format!("{start}>{inner}</{tag}>"))
}

fn group<'a>(ns: &str, owner: Node<'a, 'a>) -> Result<Option<Node<'a, 'a>>> {
    let name = if owner.has_tag_name((ns, "p")) {
        "pPr"
    } else {
        "rPr"
    };
    let mut groups = owner.children().filter(|n| n.has_tag_name((ns, name)));
    let item = groups.next();
    if groups.next().is_some() || item.is_some_and(|n| owner.first_element_child() != Some(n)) {
        return Err(invalid("ambiguous Word property group"));
    }
    Ok(item)
}

fn direct(xml: &str, ns: &str, owner: Node<'_, '_>, changes: &Props) -> Result<Patch> {
    let old = group(ns, owner)?;
    let value = properties(xml, ns, owner, old, changes)?;
    if let Some(node) = old {
        return Ok((node.range(), value));
    }
    if xml[owner.range()].ends_with("/>") {
        return Ok((owner.range(), expand(xml, owner, &value)?));
    }
    let at = owner
        .first_child()
        .map(|n| n.range().start)
        .or_else(|| {
            xml[owner.range()]
                .rfind("</")
                .map(|i| owner.range().start + i)
        })
        .ok_or_else(|| invalid("missing Word closing tag"))?;
    Ok((at..at, value))
}

pub(super) fn length(node: Node<'_, '_>) -> usize {
    if node.tag_name().name() == "tab" {
        1
    } else {
        node.text().unwrap_or_default().chars().count()
    }
}

pub(super) fn clipped(xml: &str, n: Node<'_, '_>, text: &str, output: &mut String) -> Result<()> {
    let mut edits = Vec::new();
    super::write_text(xml, n, text, &mut edits)?;
    let mut pos = n.range().start;
    for (range, replacement) in edits {
        output.push_str(&xml[pos..range.start]);
        output.push_str(&replacement);
        pos = range.end;
    }
    output.push_str(&xml[pos..n.range().end]);
    Ok(())
}

// These objects have no text offset in Blue. When a selection splits a
// run, retain the original XML and its original formatting in a separate
// run at the very same position, exactly once.
fn isolated(ns: &str, node: Node<'_, '_>) -> bool {
    node.tag_name().namespace() == Some(ns)
        && matches!(
            node.tag_name().name(),
            "drawing"
                | "footnoteReference"
                | "endnoteReference"
                | "commentReference"
                | "lastRenderedPageBreak"
        )
}

fn split_run(
    xml: &str,
    ns: &str,
    run: Node<'_, '_>,
    nodes: &[Node<'_, '_>],
    pieces: &[(usize, Option<&Props>)],
    budget: usize,
) -> Result<Patch> {
    let old = group(ns, run)?;
    if run.descendants().any(|n| n.has_tag_name((ns, "rPrChange"))) {
        return Err(invalid("cannot split a tracked Word run"));
    }
    let start = run.range().start;
    let opening = &xml[start
        ..run
            .first_child()
            .ok_or_else(|| invalid("empty Word run"))?
            .range()
            .start];
    let closing = &xml[start
        + xml[run.range()]
            .rfind("</")
            .ok_or_else(|| invalid("missing Word run end"))?
        ..run.range().end];
    let mut result = String::new();
    let mut position = 0;
    let mut piece = 0;
    let mut seen = 0;
    let mut active = false;
    let original_props = old.map_or("", |n| &xml[n.range()]);
    for node in run.children() {
        if Some(node) == old || (node.is_text() && node.text().is_some_and(|s| s.trim().is_empty()))
        {
            continue;
        }
        if isolated(ns, node)
            || (node.has_tag_name((ns, "t")) && node.text().unwrap_or_default().is_empty())
        {
            if active {
                result.push_str(closing);
                active = false;
            }
            result.push_str(opening);
            result.push_str(original_props);
            result.push_str(&xml[node.range()]);
            result.push_str(closing);
            if result.len() > budget {
                return Err(invalid("formatted Word content exceeds size limit"));
            }
            continue;
        }
        if !(node.has_tag_name((ns, "t")) || node.has_tag_name((ns, "tab")))
            || nodes.get(seen) != Some(&node)
        {
            return Err(invalid("cannot split a non-text Word run"));
        }
        seen += 1;
        let mut text = node.text().unwrap_or_default();
        let size = length(node);
        let mut left = size;
        while left > 0 {
            let &(limit, style) = pieces
                .get(piece)
                .ok_or_else(|| invalid("missing Word format interval"))?;
            if !active {
                result.push_str(opening);
                if let Some(props) = style {
                    result.push_str(&properties(xml, ns, run, old, props)?);
                } else {
                    result.push_str(original_props);
                }
                active = true;
            }
            if limit <= position {
                return Err(invalid("invalid Word format interval"));
            }
            let take = (limit - position).min(left);
            if take == size {
                result.push_str(&xml[node.range()]);
            } else if take == left {
                clipped(xml, node, text, &mut result)?;
            } else {
                let cut = text
                    .char_indices()
                    .nth(take)
                    .ok_or_else(|| invalid("invalid Word text boundary"))?
                    .0;
                clipped(xml, node, &text[..cut], &mut result)?;
                text = &text[cut..];
            }
            position += take;
            left -= take;
            if position == limit {
                result.push_str(closing);
                active = false;
                piece += 1;
            }
            if result.len() > budget {
                return Err(invalid("formatted Word content exceeds size limit"));
            }
        }
    }
    if seen != nodes.len() || active || piece != pieces.len() {
        return Err(invalid("incomplete Word format coverage"));
    }
    Ok((run.range(), result))
}

pub(super) fn apply(
    xml: &str,
    ns: &str,
    paragraph: Node<'_, '_>,
    change: Formatting<'_>,
    mut nodes: &[Node<'_, '_>],
    out: &mut Vec<Patch>,
    budget: &mut usize,
) -> Result<()> {
    let mut add = |patch: Patch| -> Result<()> {
        *budget = budget
            .checked_sub(patch.1.len())
            .ok_or_else(|| invalid("Word formatting exceeds XML limit"))?;
        out.push(patch);
        Ok(())
    };
    let p = paragraph_props(ns, &change)?;
    if !p.0.is_empty() {
        add(direct(xml, ns, paragraph, &p)?)?;
    }
    if change.spans.is_empty() {
        return Ok(());
    }
    let end = nodes.iter().copied().map(length).sum::<usize>();
    let mut last = 0;
    let mut changes = Vec::new();
    for span in change.spans {
        if span.start < last || span.end > end || span.start >= span.end {
            return Err(invalid("invalid or overlapping Word format spans"));
        }
        changes.push((span.start, span.end, font_props(&span.font)?));
        last = span.end;
    }
    let mut start = 0;
    while let Some(node) = nodes.first() {
        let run = node.parent().ok_or_else(|| invalid("missing Word run"))?;
        let count = nodes.iter().take_while(|n| n.parent() == Some(run)).count();
        let fragment = &nodes[..count];
        nodes = &nodes[count..];
        let size = fragment.iter().copied().map(length).sum::<usize>();
        let stop = start + size;
        let mut pieces = Vec::new();
        let mut pos = start;
        let after = changes.partition_point(|(_, b, _)| *b <= start);
        for (a, b, props) in &changes[after..] {
            if *a >= stop {
                break;
            }
            if *a > pos {
                pieces.push((*a - start, None));
            }
            pos = (*b).min(stop);
            pieces.push((pos - start, Some(props)));
        }
        if !pieces.is_empty() {
            if pos < stop {
                pieces.push((size, None));
            }
            if run
                .children()
                .any(|n| n.has_tag_name((ns, "fldChar")) || n.has_tag_name((ns, "instrText")))
            {
                return Err(invalid("cannot format text sharing a field marker run"));
            }
            if let [(.., Some(props))] = pieces.as_slice()
                && !run.children().any(|n| isolated(ns, n))
            {
                add(direct(xml, ns, run, props)?)?;
            } else {
                add(split_run(xml, ns, run, fragment, &pieces, MAX_XML)?)?;
            }
        }
        start = stop;
    }
    Ok(())
}

/// Make run boundaries for hyperlink wrappers, copying the original rPr
/// verbatim. Offsets are relative to the run, including its final length.
pub(super) fn split_plain(
    xml: &str,
    ns: &str,
    run: Node<'_, '_>,
    nodes: &[Node<'_, '_>],
    ends: &[usize],
) -> Result<Patch> {
    let pieces: Vec<_> = ends.iter().map(|&end| (end, None)).collect();
    split_run(xml, ns, run, nodes, &pieces, MAX_XML)
}
