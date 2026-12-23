//! Direct table formatting. Keep the table, its style ID, grid, cell contents,
//! relationships and producer-specific markup in the original document.
use super::{MAX_XML, PART, Patch, Result, format, invalid, namespaces, package};
use roxmltree::{Document, Node};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::io::Cursor;

#[derive(Debug, Clone, Deserialize, Serialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct TableStyle {
    pub header: bool,
    pub banded: bool,
    pub border: String,
    pub header_fill: String,
    pub row_fill: String,
    pub fill: String,
}

fn rgb(s: &str) -> bool {
    s.len() == 6 && s.bytes().all(|c| c.is_ascii_hexdigit())
}

impl TableStyle {
    fn color(&self, row: usize) -> &str {
        if self.header && row == 0 {
            &self.header_fill
        } else if self.banded && (row - usize::from(self.header)).is_multiple_of(2) {
            &self.row_fill
        } else {
            &self.fill
        }
    }

    fn validate(&self) -> Result<()> {
        if (self.border != "none" && !rgb(&self.border))
            || !rgb(&self.fill)
            || !rgb(&self.row_fill)
            || !rgb(&self.header_fill)
        {
            return Err(invalid("expected RRGGBB table colors or border none"));
        }
        Ok(())
    }
}

const BORDERS: &[&str] = &[
    "top", "left", "start", "bottom", "right", "end", "insideH", "insideV",
];
const TABLE: &[&str] = &[
    "tblStyle",
    "tblpPr",
    "tblOverlap",
    "bidiVisual",
    "tblStyleRowBandSize",
    "tblStyleColBandSize",
    "tblW",
    "jc",
    "tblCellSpacing",
    "tblInd",
    "tblBorders",
    "shd",
    "tblLayout",
    "tblCellMar",
    "tblLook",
    "tblCaption",
    "tblDescription",
    "tblPrChange",
];
const ROW: &[&str] = &[
    "cnfStyle",
    "divId",
    "gridBefore",
    "gridAfter",
    "wBefore",
    "wAfter",
    "cantSplit",
    "trHeight",
    "tblHeader",
    "tblCellSpacing",
    "jc",
    "hidden",
    "ins",
    "del",
    "trPrChange",
];
const CELL: &[&str] = &[
    "cnfStyle",
    "tcW",
    "gridSpan",
    "hMerge",
    "vMerge",
    "tcBorders",
    "shd",
    "noWrap",
    "tcMar",
    "textDirection",
    "tcFitText",
    "vAlign",
    "hideMark",
    "headers",
    "cellIns",
    "cellDel",
    "cellMerge",
    "tcPrChange",
];

fn child<'a>(parent: Node<'a, 'a>, ns: &str, name: &str) -> Option<Node<'a, 'a>> {
    parent.children().find(|c| c.has_tag_name((ns, name)))
}

// The owner and each property group may bind different namespace prefixes.
struct Group<'a> {
    owner: Node<'a, 'a>,
    ns: &'a str,
    old: Option<Node<'a, 'a>>,
    name: &'static str,
    order: &'static [&'static str],
    values: Vec<(&'static str, String)>,
}

impl<'a> Group<'a> {
    fn new(ns: &'a str, owner: Node<'a, 'a>) -> Result<Self> {
        let (name, order) = match owner.tag_name().name() {
            "tbl" => ("tblPr", TABLE),
            "tblPr" => ("tblBorders", BORDERS),
            "tr" => ("trPr", ROW),
            "tc" => ("tcPr", CELL),
            _ => return Err(invalid("unknown Word table element")),
        };
        let mut matches = owner.children().filter(|n| n.has_tag_name((ns, name)));
        let old = matches.next();
        if matches.next().is_some()
            || old.is_some_and(|group| {
                group.children().any(|n| {
                    n.tag_name().namespace() == Some(ns)
                        && matches!(
                            n.tag_name().name(),
                            "tblPrChange"
                                | "tcPrChange"
                                | "trPrChange"
                                | "cellIns"
                                | "cellDel"
                                | "cellMerge"
                                | "ins"
                                | "del"
                        )
                })
            })
        {
            return Err(invalid("ambiguous or tracked Word table properties"));
        }
        Ok(Self {
            owner,
            ns,
            old,
            name,
            order,
            values: Vec::new(),
        })
    }

    fn find(&self, name: &str) -> Option<Node<'a, 'a>> {
        child(self.old?, self.ns, name)
    }

    fn scope(&self) -> Node<'a, 'a> {
        self.old.unwrap_or(self.owner)
    }

    fn fill(&mut self, xml: &str, color: &str) -> Result<()> {
        let tag = if let Some(old) = self.find("shd") {
            format::alter(
                xml,
                self.ns,
                old,
                &[
                    ("val", Some("clear".into())),
                    ("fill", Some(color.into())),
                    ("themeFill", None),
                    ("themeFillTint", None),
                    ("themeFillShade", None),
                ]
                .into(),
            )?
        } else {
            let (w, extra) = format::prefix(self.ns, self.scope())?;
            format!(r#"<{w}:shd{extra} {w}:val="clear" {w}:fill="{color}"/>"#)
        };
        self.values.push(("shd", tag));
        Ok(())
    }

    fn write(self, xml: &str, patches: &mut Vec<Patch>) -> Result<()> {
        if self.values.is_empty() {
            return Ok(());
        }
        if let Some(group) = self.old
            && !xml[group.range()].ends_with("/>")
        {
            let close = group.range().start
                + xml[group.range()]
                    .rfind("</")
                    .ok_or_else(|| invalid("missing Word table property end"))?;
            for (name, value) in self.values {
                let rank = |tag: &str| self.order.iter().position(|v| *v == tag);
                let mut at = close;
                let mut existing = None;
                for node in group
                    .children()
                    .filter(|n| n.tag_name().namespace() == Some(self.ns))
                {
                    let tag = node.tag_name().name();
                    if tag == name {
                        if existing.replace(node.range()).is_some() {
                            return Err(invalid("duplicate table property"));
                        }
                    } else if rank(tag) > rank(name) {
                        at = at.min(node.range().start);
                    }
                }
                patches.push((existing.unwrap_or(at..at), value));
            }
        } else {
            let mut inner = String::new();
            for (_, value) in self.values {
                inner.push_str(&value);
            }
            if let Some(group) = self.old {
                patches.push((group.range(), format::expand(xml, group, &inner)?));
            } else {
                let (w, extra) = format::prefix(self.ns, self.owner)?;
                let name = self.name;
                let at = if self.name == "trPr"
                    && let Some(ex) = child(self.owner, self.ns, "tblPrEx")
                {
                    ex.range().end
                } else {
                    self.owner
                        .first_child()
                        .ok_or_else(|| invalid("empty Word table element"))?
                        .range()
                        .start
                };
                patches.push((at..at, format!("<{w}:{name}{extra}>{inner}</{w}:{name}>")));
            }
        }
        Ok(())
    }
}

fn edges(ns: &str, old: Option<Node<'_, '_>>) -> [&'static str; 6] {
    let logical = ns == namespaces::WORD.0;
    let side = |physical, relative| {
        if let Some(b) = old {
            if child(b, ns, relative).is_some() {
                return relative;
            }
            if child(b, ns, physical).is_some() {
                return physical;
            }
        }
        if logical { relative } else { physical }
    };
    [
        "top",
        side("left", "start"),
        "bottom",
        side("right", "end"),
        "insideH",
        "insideV",
    ]
}

fn update_edge(xml: &str, ns: &str, node: Node<'_, '_>, color: &str) -> Result<String> {
    let visible = color != "none";
    format::alter(
        xml,
        ns,
        node,
        &[
            ("val", Some(if visible { "single" } else { "nil" }.into())),
            ("sz", visible.then(|| "6".into())),
            ("color", visible.then(|| color.into())),
            ("themeColor", None),
            ("themeTint", None),
            ("themeShade", None),
            ("shadow", None),
            ("frame", None),
        ]
        .into(),
    )
}

fn border(w: &str, extra: &str, edge: &str, color: &str) -> String {
    if color == "none" {
        format!(r#"<{w}:{edge}{extra} {w}:val="nil"/>"#)
    } else {
        format!(r#"<{w}:{edge}{extra} {w}:val="single" {w}:sz="6" {w}:color="{color}"/>"#)
    }
}

fn table_properties(
    xml: &str,
    ns: &str,
    table: Node<'_, '_>,
    style: &TableStyle,
    out: &mut Vec<Patch>,
) -> Result<()> {
    let mut group = Group::new(ns, table)?;
    let (w, extra) = format::prefix(ns, group.scope())?;
    if let Some(old) = group.find("tblBorders") {
        let mut borders = Group::new(ns, group.scope())?;
        let (prefix, extra) = format::prefix(ns, old)?;
        for edge in edges(ns, Some(old)) {
            let value = if let Some(node) = borders.find(edge) {
                update_edge(xml, ns, node, &style.border)?
            } else {
                border(prefix, &extra, edge, &style.border)
            };
            borders.values.push((edge, value));
        }
        borders.write(xml, out)?;
    } else {
        let mut borders = format!("<{w}:tblBorders{extra}>");
        for edge in edges(ns, None) {
            borders.push_str(&border(w, "", edge, &style.border));
        }
        borders.push_str(&format!("</{w}:tblBorders>"));
        group.values.push(("tblBorders", borders));
    }
    group.fill(xml, &style.fill)?;
    let look = group.find("tblLook");
    let mut flags = look
        .and_then(|n| n.attribute((ns, "val")))
        .and_then(|v| u16::from_str_radix(v, 16).ok())
        .unwrap_or(0x0400);
    flags &= !0x0220;
    flags |= if style.header { 0x0020 } else { 0 };
    flags |= if style.banded { 0 } else { 0x0200 };
    let first = u8::from(style.header);
    let no_band = u8::from(!style.banded);
    let tag = if let Some(old) = look {
        format::alter(
            xml,
            ns,
            old,
            &[
                ("val", Some(format!("{flags:04X}"))),
                ("firstRow", Some(first.to_string())),
                ("noHBand", Some(no_band.to_string())),
            ]
            .into(),
        )?
    } else {
        format!(
            r#"<{w}:tblLook{extra} {w}:val="{flags:04X}" {w}:firstRow="{first}" {w}:noHBand="{no_band}"/>"#
        )
    };
    group.values.push(("tblLook", tag));
    group.write(xml, out)
}

fn row_cells<'a>(ns: &str, row: Node<'a, 'a>) -> Result<Vec<Node<'a, 'a>>> {
    let mut cells = Vec::new();
    for node in row.children().filter(Node::is_element) {
        if node.has_tag_name((ns, "tc")) {
            cells.push(node);
        } else if !node.has_tag_name((ns, "trPr"))
            && node.descendants().any(|n| n.has_tag_name((ns, "tc")))
        {
            return Err(invalid("unsupported Word table row markup"));
        }
    }
    if cells.is_empty() || cells.len() > 63 {
        return Err(invalid("unsupported Word table width"));
    }
    Ok(cells)
}

fn rows<'a>(ns: &str, table: Node<'a, 'a>) -> Result<Vec<Node<'a, 'a>>> {
    let mut rows = Vec::new();
    for node in table.children().filter(Node::is_element) {
        if node.has_tag_name((ns, "tr")) {
            rows.push(node);
        } else if node.descendants().any(|n| n.has_tag_name((ns, "tr"))) {
            return Err(invalid("unsupported Word table markup"));
        }
    }
    if rows.is_empty() || rows.len() > 100_000 {
        return Err(invalid("unsupported Word table height"));
    }
    Ok(rows)
}

pub(super) fn apply(
    xml: &str,
    ns: &str,
    table: Node<'_, '_>,
    style: &TableStyle,
    out: &mut Vec<Patch>,
    budget: &mut usize,
) -> Result<()> {
    style.validate()?;
    let first = out.len();
    table_properties(xml, ns, table, style, out)?;
    let mut count = 0;
    for (index, row) in rows(ns, table)?.into_iter().enumerate() {
        let mut group = Group::new(ns, row)?;
        // Row-level border and shading exceptions take precedence over
        // table settings. Remove those overrides, leaving widths and margins.
        if let Some(ex) = child(row, ns, "tblPrEx") {
            if child(ex, ns, "tblPrExChange").is_some() {
                return Err(invalid("tracked Word table row exceptions"));
            }
            for n in ex
                .children()
                .filter(|n| n.has_tag_name((ns, "tblBorders")) || n.has_tag_name((ns, "shd")))
            {
                out.push((n.range(), String::new()));
            }
        }
        if index == 0 || group.find("tblHeader").is_some() {
            let (w, extra) = format::prefix(ns, group.scope())?;
            // tblHeader uses ST_OnOffOnly. Numeric booleans are invalid here.
            let value = if style.header && index == 0 {
                "on"
            } else {
                "off"
            };
            let header = if let Some(old) = group.find("tblHeader") {
                format::alter(xml, ns, old, &[("val", Some(value.to_string()))].into())?
            } else {
                format!(r#"<{w}:tblHeader{extra} {w}:val="{value}"/>"#)
            };
            group.values.push(("tblHeader", header));
            group.write(xml, out)?;
        }
        for cell in row_cells(ns, row)? {
            count += 1;
            if count > 100_000 {
                return Err(invalid("table too large"));
            }
            let mut group = Group::new(ns, cell)?;
            // Direct cell borders override even explicit table borders.
            if let Some(borders) = group.find("tcBorders") {
                for edge in borders.children().filter(|n| {
                    n.tag_name().namespace() == Some(ns) && BORDERS.contains(&n.tag_name().name())
                }) {
                    out.push((edge.range(), update_edge(xml, ns, edge, &style.border)?));
                }
            }
            group.fill(xml, style.color(index))?;
            group.write(xml, out)?;
        }
    }
    for (_, value) in &out[first..] {
        *budget = budget
            .checked_sub(value.len())
            .ok_or_else(|| invalid("table formatting exceeds XML limit"))?;
    }
    Ok(())
}

fn edge_color<'a>(ns: &str, n: Node<'a, 'a>) -> Option<&'a str> {
    match n.attribute((ns, "val"))? {
        "nil" | "none" => Some("none"),
        "single"
            if !n.has_attribute((ns, "themeColor")) && n.attribute((ns, "sz")) == Some("6") =>
        {
            n.attribute((ns, "color"))
        }
        _ => None,
    }
}

fn read_fill<'a>(ns: &str, node: Node<'a, 'a>) -> Option<&'a str> {
    if node.has_attribute((ns, "themeFill")) || node.attribute((ns, "val")) != Some("clear") {
        return None;
    }
    node.attribute((ns, "fill"))
}

fn read(ns: &str, table: Node<'_, '_>) -> Option<TableStyle> {
    let props = Group::new(ns, table).ok()?;
    let look = props.find("tblLook")?;
    let flags = u16::from_str_radix(look.attribute((ns, "val"))?, 16).ok()?;
    let header = flags & 0x20 != 0;
    let banded = flags & 0x200 == 0;
    let borders = props.find("tblBorders")?;
    let mut border = None;
    for edge in edges(ns, Some(borders)) {
        let node = child(borders, ns, edge)?;
        let value = edge_color(ns, node)?;
        if border
            .replace(value)
            .is_some_and(|previous| previous != value)
        {
            return None;
        }
    }
    let fill = read_fill(ns, props.find("shd")?)?.to_owned();
    let mut style = TableStyle {
        header,
        banded,
        border: border?.to_owned(),
        header_fill: fill.clone(),
        row_fill: fill.clone(),
        fill,
    };
    for (index, row) in rows(ns, table).ok()?.into_iter().enumerate() {
        let row_props = Group::new(ns, row).ok()?;
        if let Some(ex) = child(row, ns, "tblPrEx")
            && ["tblPrExChange", "tblBorders", "shd"]
                .iter()
                .any(|name| child(ex, ns, name).is_some())
        {
            return None;
        }
        let is_header = row_props
            .find("tblHeader")
            .is_some_and(|n| !matches!(n.attribute((ns, "val")), Some("0" | "false" | "off")));
        if is_header != (header && index == 0) {
            return None;
        }
        for (col, cell) in row_cells(ns, row).ok()?.into_iter().enumerate() {
            let group = Group::new(ns, cell).ok()?;
            if let Some(borders) = group.find("tcBorders")
                && borders.children().any(|n| {
                    n.tag_name().namespace() == Some(ns)
                        && BORDERS.contains(&n.tag_name().name())
                        && edge_color(ns, n) != Some(style.border.as_str())
                })
            {
                return None;
            }
            let fill = read_fill(ns, group.find("shd")?)?;
            if col == 0 && index == 0 && header {
                style.header_fill = fill.to_owned();
            } else if col == 0 && index == usize::from(header) && banded {
                style.row_fill = fill.to_owned();
            }
            if style.color(index) != fill {
                return None;
            }
        }
    }
    style.validate().ok()?;
    Some(style)
}

pub(crate) fn table_styles(bytes: &[u8], strict: bool) -> Result<Value> {
    let ns = if strict {
        namespaces::WORD.0
    } else {
        namespaces::WORD.1
    };
    let mut zip = zip::ZipArchive::new(Cursor::new(bytes))?;
    let xml = package::xml(&mut zip, PART, MAX_XML as u64)?;
    let dom = Document::parse(&xml)?;
    let body = child(dom.root_element(), ns, "body").ok_or_else(|| invalid("missing Word body"))?;
    let result: Vec<_> = body
        .children()
        .filter(|n| n.has_tag_name((ns, "tbl")))
        .map(|table| read(ns, table))
        .collect();
    Ok(json!(result))
}
