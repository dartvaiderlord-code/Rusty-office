//! Geometry and direct properties of rectangular Word tables. Coordinates
//! refer to the unmodified grid. All dimensions in the XML are in twips,
//! except border widths, which use eighths of a point.
use super::{
    BORDERS, Group, Node, Patch, Result, child, edges, format, invalid, namespaces, rgb, row_cells,
    rows, views,
};
use crate::word::{Align, ParagraphFormat};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::{BTreeMap, HashMap};

#[derive(Debug, Deserialize, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
#[serde(rename_all = "snake_case")]
pub enum Side {
    Top,
    Left,
    Bottom,
    Right,
    InsideH,
    InsideV,
}
const SIDES: [Side; 6] = [
    Side::Top,
    Side::Left,
    Side::Bottom,
    Side::Right,
    Side::InsideH,
    Side::InsideV,
];
const KEYS: [&str; 6] = ["top", "left", "bottom", "right", "inside_h", "inside_v"];

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Border {
    pub style: String,
    pub color: Option<String>,
    pub width_pt: Option<f64>,
}

#[derive(Debug, Default, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Cell {
    pub row: usize,
    pub column: usize,
    pub width_cm: Option<f64>,
    pub align: Option<Align>,
    pub valign: Option<String>,
    pub fill: Option<String>,
    #[serde(default)]
    pub borders: BTreeMap<Side, Border>,
    #[serde(default)]
    pub padding_cm: BTreeMap<Side, f64>,
}

/// Sparse table patch. Null entries in dimension arrays retain the original
/// column or row. Cell addresses start at zero and must be unique.
#[derive(Debug, Default, Deserialize)]
#[serde(default, deny_unknown_fields)]
pub struct TableProperties {
    pub widths_cm: Vec<Option<f64>>,
    pub heights_cm: Vec<Option<f64>>,
    pub height_rules: Vec<Option<String>>,
    pub align: Option<Align>,
    pub autofit: Option<bool>,
    pub header: Option<bool>,
    pub padding_cm: BTreeMap<Side, f64>,
    pub borders: BTreeMap<Side, Border>,
    pub cells: Vec<Cell>,
}

const CELL_BORDER_ORDER: &[&str] = &[
    "top", "left", "start", "bottom", "right", "end", "insideH", "insideV", "tl2br", "tr2bl",
];
const TWIPS: f64 = 1440. / 2.54;
fn twips(cm: f64, min: f64, max: f64) -> Result<u32> {
    if !(min..=max).contains(&cm) {
        return Err(invalid("Word table dimension out of range"));
    }
    let value = (cm * TWIPS).round() as u32;
    if value == 0 && cm != 0. {
        return Err(invalid("Word table dimension too small"));
    }
    Ok(value)
}
fn cm(value: u32) -> f64 {
    // Restore exact decimal input when it identifies the same twip, so
    // limits (e.g. 5 cm) survive repeated reads and writes in the UI.
    let exact = f64::from(value) / TWIPS;
    let short = (exact * 100.).round() / 100.;
    if (short * TWIPS).round() == f64::from(value) {
        short
    } else {
        (exact * 10000.).round() / 10000.
    }
}

fn dimension(ns: &str, node: Node<'_, '_>, key: &str) -> Option<u32> {
    if !matches!(node.attribute((ns, "type")), None | Some("dxa")) {
        return None;
    }
    let raw = node.attribute((ns, key))?;
    if let Ok(n) = raw.parse() {
        return Some(n);
    }
    // Strict producers can use universal measures such as 20mm or 12pt.
    for (unit, factor) in [
        ("cm", TWIPS),
        ("mm", TWIPS / 10.),
        ("in", 1440.),
        ("pt", 20.),
        ("pc", 240.),
        ("pi", 240.),
    ] {
        if let Some(value) = raw.strip_suffix(unit) {
            let ticks = value.parse::<f64>().ok()? * factor;
            return (0.0..=u32::MAX as f64)
                .contains(&ticks)
                .then_some(ticks.round() as u32);
        }
    }
    None
}

fn size_attrs(value: u32) -> format::Attrs {
    [("type", Some("dxa".into())), ("w", Some(value.to_string()))].into()
}
fn val(v: &str) -> format::Attrs {
    [("val", Some(v.into()))].into()
}

impl Border {
    fn attrs(&self) -> Result<format::Attrs> {
        let visible = self.style != "none";
        if !matches!(
            self.style.as_str(),
            "none" | "single" | "double" | "dashed" | "dotted"
        ) {
            return Err(invalid("unsupported Word border style"));
        }
        let color = self.color.as_deref().unwrap_or("auto");
        if color != "auto" && !rgb(color) {
            return Err(invalid("invalid Word border color"));
        }
        let pt = self.width_pt.unwrap_or(0.75);
        if visible && !(0.25..=6.).contains(&pt) {
            return Err(invalid("border width must be 0.25..6 pt"));
        }
        Ok([
            (
                "val",
                Some(if visible {
                    self.style.clone()
                } else {
                    "nil".into()
                }),
            ),
            (
                "sz",
                visible.then(|| ((pt * 8.).round() as u32).to_string()),
            ),
            ("color", visible.then(|| color.into())),
            ("themeColor", None),
            ("themeTint", None),
            ("themeShade", None),
            ("shadow", None),
            ("frame", None),
        ]
        .into())
    }
}

impl Group<'_> {
    fn property(&mut self, xml: &str, name: &'static str, attrs: format::Attrs) -> Result<()> {
        let tag = if let Some(old) = self.find(name) {
            format::alter(xml, self.ns, old, &attrs)?
        } else {
            format::fresh(self.ns, self.scope(), name, &attrs)?
        };
        self.values.push((name, tag));
        Ok(())
    }

    // Only the specified sides change. Preserve diagonals, unknown markup
    // and untouched border or padding attributes in their original positions.
    fn sides(
        &mut self,
        xml: &str,
        name: &'static str,
        changes: Vec<(Side, format::Attrs)>,
        out: &mut Vec<Patch>,
    ) -> Result<()> {
        if changes.is_empty() {
            return Ok(());
        }
        let old = self.find(name);
        let names = edges(self.ns, old);
        if old.is_some() {
            let order = if name == "tcBorders" {
                CELL_BORDER_ORDER
            } else {
                BORDERS
            };
            let mut group = Group::named(self.ns, self.scope(), name, order)?;
            for (side, attrs) in changes {
                group.property(xml, names[side as usize], attrs)?;
            }
            group.write(xml, out)
        } else {
            let (w, extra) = format::prefix(self.ns, self.scope())?;
            let mut text = format!("<{w}:{name}{extra}>");
            for (side, attrs) in changes {
                text.push_str(&format::fresh(
                    self.ns,
                    self.scope(),
                    names[side as usize],
                    &attrs,
                )?);
            }
            text.push_str(&format!("</{w}:{name}>"));
            self.values.push((name, text));
            Ok(())
        }
    }

    fn padding(
        &mut self,
        xml: &str,
        name: &'static str,
        values: &BTreeMap<Side, f64>,
        out: &mut Vec<Patch>,
    ) -> Result<()> {
        let mut changes = Vec::new();
        for (&side, &value) in values {
            if side >= Side::InsideH {
                return Err(invalid("expected four padding sides"));
            }
            changes.push((side, size_attrs(twips(value, 0., 5.)?)));
        }
        self.sides(xml, name, changes, out)
    }
}

struct Grid<'a> {
    rows: Vec<Node<'a, 'a>>,
    cells: Vec<Vec<Node<'a, 'a>>>,
    cols: Vec<Node<'a, 'a>>,
    widths: Vec<Option<u32>>,
}

impl<'a> Grid<'a> {
    fn parse(ns: &str, table: Node<'a, 'a>) -> Result<Self> {
        let rows = rows(ns, table)?;
        let mut cells = Vec::with_capacity(rows.len());
        let mut width = 0;
        for &row in &rows {
            let props = Group::new(ns, row)?;
            let line = row_cells(ns, row)?;
            if width == 0 {
                width = line.len();
            }
            if line.len() != width
                || width.saturating_mul(rows.len()) > 100_000
                || ["gridAfter", "gridBefore"].iter().any(|tag| {
                    props
                        .find(tag)
                        .is_some_and(|n| n.attribute((ns, "val")) != Some("0"))
                })
                || row
                    .children()
                    .filter(|n| n.has_tag_name((ns, "tblPrEx")))
                    .count()
                    > 1
                || child(row, ns, "tblPrEx")
                    .is_some_and(|n| child(n, ns, "tblPrExChange").is_some())
            {
                return Err(invalid("expected a rectangular Word table"));
            }
            for &cell in &line {
                let properties = Group::new(ns, cell)?;
                if properties
                    .find("gridSpan")
                    .is_some_and(|n| n.attribute((ns, "val")) != Some("1"))
                    || properties.find("hMerge").is_some()
                    || properties.find("vMerge").is_some()
                {
                    return Err(invalid("table properties require unmerged Word cells"));
                }
            }
            cells.push(line);
        }
        let mut grids = table.children().filter(|n| n.has_tag_name((ns, "tblGrid")));
        let grid = grids.next();
        if grids.next().is_some() || grid.is_some_and(|g| child(g, ns, "tblGridChange").is_some()) {
            return Err(invalid("ambiguous Word table grid"));
        }
        let cols: Vec<_> = grid
            .into_iter()
            .flat_map(|g| g.children())
            .filter(|n| n.has_tag_name((ns, "gridCol")))
            .collect();
        if !cols.is_empty() && cols.len() != width {
            return Err(invalid("table grid width mismatch"));
        }
        let widths = (0..width)
            .map(|i| {
                cols.get(i)
                    .and_then(|n| dimension(ns, *n, "w"))
                    .filter(|v| *v > 0)
                    .or_else(|| cell_width(ns, cells[0][i]))
            })
            .collect();
        Ok(Self {
            rows,
            cells,
            cols,
            widths,
        })
    }

    fn write_widths(
        &mut self,
        xml: &str,
        ns: &str,
        table: Node<'_, '_>,
        values: &[Option<f64>],
        out: &mut Vec<Patch>,
    ) -> Result<()> {
        if values.is_empty() {
            return Ok(());
        }
        if values.len() != self.widths.len() {
            return Err(invalid("wrong Word column count"));
        }
        if values.iter().all(Option::is_none) {
            return Ok(());
        }
        for (i, &value) in values.iter().enumerate() {
            let Some(value) = value else { continue };
            let width = twips(value, 0.1, 55.)?;
            self.widths[i] = Some(width);
            if let Some(&node) = self.cols.get(i) {
                let attrs = [("w", Some(width.to_string()))].into();
                out.push((node.range(), format::alter(xml, ns, node, &attrs)?));
            }
        }
        if self.cols.is_empty() {
            let old = child(table, ns, "tblGrid");
            let scope = old.unwrap_or(table);
            let (w, extra) = format::prefix(ns, scope)?;
            let mut inner = String::new();
            for width in &self.widths {
                let width = width.ok_or_else(|| invalid("missing Word grid column width"))?;
                inner.push_str(&format!(r#"<{w}:gridCol{extra} {w}:w="{width}"/>"#));
            }
            if let Some(grid) = old {
                if xml[grid.range()].ends_with("/>") {
                    out.push((grid.range(), format::expand(xml, grid, &inner)?));
                } else {
                    let at = grid.range().start
                        + xml[grid.range()]
                            .rfind("</")
                            .ok_or_else(|| invalid("missing grid end"))?;
                    out.push((at..at, inner));
                }
            } else {
                let at = self.rows[0].range().start;
                out.push((at..at, format!("<{w}:tblGrid{extra}>{inner}</{w}:tblGrid>")));
            }
        }
        Ok(())
    }
}

fn cell_width(ns: &str, cell: Node<'_, '_>) -> Option<u32> {
    dimension(ns, child(child(cell, ns, "tcPr")?, ns, "tcW")?, "w").filter(|v| *v > 0)
}

fn height(ns: &str, props: &Group<'_>) -> (u32, &'static str) {
    let Some(node) = props.find("trHeight") else {
        return (0, "auto");
    };
    let value = dimension(ns, node, "val").unwrap_or(0);
    match node.attribute((ns, "hRule")) {
        Some("auto") => (0, "auto"),
        Some("exact") => (value, "exact"),
        _ if value > 0 => (value, "at_least"),
        _ => (0, "auto"),
    }
}

// Row exceptions override table defaults in imported Word files. Drop
// only the particular overrides the user replaces. For example, changing
// horizontal rules must not remove a custom row margin or a vertical edge.
fn inherit_changed_properties(
    ns: &str,
    row: Node<'_, '_>,
    style: &TableProperties,
    out: &mut Vec<Patch>,
) {
    if style.align.is_some()
        && let Some(local) = child(row, ns, "trPr").and_then(|p| child(p, ns, "jc"))
    {
        out.push((local.range(), String::new()));
    }
    let Some(exceptions) = child(row, ns, "tblPrEx") else {
        return;
    };
    for node in exceptions
        .children()
        .filter(|n| n.tag_name().namespace() == Some(ns))
    {
        let remove = match node.tag_name().name() {
            "tblW" => style.autofit.is_some() || style.widths_cm.iter().any(Option::is_some),
            "tblLayout" => style.autofit.is_some(),
            "jc" => style.align.is_some(),
            tag @ ("tblBorders" | "tblCellMar") => {
                for (idx, name) in edges(ns, Some(node)).into_iter().enumerate() {
                    let changed = if tag == "tblBorders" {
                        style.borders.contains_key(&SIDES[idx])
                    } else {
                        style.padding_cm.contains_key(&SIDES[idx])
                    };
                    if changed && let Some(edge) = child(node, ns, name) {
                        out.push((edge.range(), String::new()));
                    }
                }
                false
            }
            _ => false,
        };
        if remove {
            out.push((node.range(), String::new()));
        }
    }
}

fn set_row(
    xml: &str,
    ns: &str,
    row: Node<'_, '_>,
    i: usize,
    style: &TableProperties,
    out: &mut Vec<Patch>,
) -> Result<()> {
    let mut group = Group::new(ns, row)?;
    inherit_changed_properties(ns, row, style, out);
    let rule = style.height_rules.get(i).and_then(|s| s.as_deref());
    let size = style.heights_cm.get(i).copied().flatten();
    if size.is_some() || rule.is_some() {
        let value = if let Some(cm) = size {
            twips(cm, 0., 55.)?
        } else {
            height(ns, &group).0
        };
        let rule = match rule {
            Some("auto") => "auto",
            Some("exact") if value > 0 => "exact",
            Some("at_least") if value > 0 => "atLeast",
            None if value == 0 => "auto",
            None => "atLeast",
            _ => return Err(invalid("invalid Word row height rule")),
        };
        let value = if rule == "auto" { 0 } else { value };
        group.property(
            xml,
            "trHeight",
            [
                ("val", Some(value.to_string())),
                ("hRule", Some(rule.into())),
            ]
            .into(),
        )?;
    }
    if i == 0
        && let Some(enabled) = style.header
    {
        group.property(xml, "tblHeader", val(if enabled { "on" } else { "off" }))?;
    }
    group.write(xml, out)
}

fn table_side(side: Side, i: usize, j: usize, rows: usize, cols: usize) -> Side {
    match side {
        Side::Top if i > 0 => Side::InsideH,
        Side::Bottom if i + 1 < rows => Side::InsideH,
        Side::Left if j > 0 => Side::InsideV,
        Side::Right if j + 1 < cols => Side::InsideV,
        _ => side,
    }
}

fn apply_cell(
    xml: &str,
    mut group: Group<'_>,
    cell: Option<&Cell>,
    width: Option<u32>,
    borders: BTreeMap<Side, &Border>,
    out: &mut Vec<Patch>,
    budget: &mut usize,
) -> Result<()> {
    let ns = group.ns;
    if let Some(width) = width {
        let attrs = if width == 0 {
            [("type", Some("auto".into())), ("w", Some("0".into()))].into()
        } else {
            size_attrs(width)
        };
        group.property(xml, "tcW", attrs)?;
    }
    let sides = borders
        .into_iter()
        .map(|(s, b)| Ok((s, b.attrs()?)))
        .collect::<Result<Vec<_>>>()?;
    group.sides(xml, "tcBorders", sides, out)?;
    if let Some(cell) = cell {
        group.padding(xml, "tcMar", &cell.padding_cm, out)?;
        if let Some(color) = &cell.fill {
            if !rgb(color) && color != "auto" {
                return Err(invalid("invalid Word cell fill"));
            }
            group.fill(xml, color)?;
        }
        if let Some(v) = &cell.valign {
            if !matches!(v.as_str(), "top" | "center" | "bottom") {
                return Err(invalid("invalid Word vertical alignment"));
            }
            group.property(xml, "vAlign", val(v))?;
        }
        if let Some(align) = &cell.align {
            let fmt = ParagraphFormat {
                align: Some(align.clone()),
                ..Default::default()
            };
            let mut count = 0;
            for p in group.owner.children().filter(|n| n.has_tag_name((ns, "p"))) {
                count += 1;
                let style = format::Formatting {
                    format: Some(&fmt),
                    style: None,
                    page_break: None,
                    spans: &[],
                };
                format::apply(xml, ns, p, style, &[], out, budget)?;
            }
            if count == 0 {
                return Err(invalid("expected Word cell paragraphs"));
            }
        }
    }
    group.write(xml, out)
}

pub(in crate::word::preserve) fn apply(
    xml: &str,
    ns: &str,
    table: Node<'_, '_>,
    style: &TableProperties,
    out: &mut Vec<Patch>,
    budget: &mut usize,
) -> Result<()> {
    let mut grid = Grid::parse(ns, table)?;
    let (n, m) = (grid.rows.len(), grid.widths.len());
    if [style.heights_cm.len(), style.height_rules.len()]
        .iter()
        .any(|&v| v != 0 && v != n)
        || style.cells.len() > n * m
    {
        return Err(invalid("wrong Word row or cell count"));
    }
    let mut selected = HashMap::new();
    for cell in &style.cells {
        if cell.row >= n
            || cell.column >= m
            || selected.insert((cell.row, cell.column), cell).is_some()
        {
            return Err(invalid("duplicate or unknown Word cell address"));
        }
    }
    let start = out.len();
    let mut paragraph_budget = *budget;
    let mut group = Group::new(ns, table)?;
    if let Some(align) = &style.align {
        let direction = match align {
            Align::Left if ns == namespaces::WORD.0 => "start",
            Align::Right if ns == namespaces::WORD.0 => "end",
            Align::Left => "left",
            Align::Right => "right",
            Align::Center => "center",
            Align::Justify => return Err(invalid("unsupported Word table alignment")),
        };
        group.property(xml, "jc", val(direction))?;
    }
    if let Some(auto) = style.autofit {
        group.property(
            xml,
            "tblLayout",
            [("type", Some(if auto { "autofit" } else { "fixed" }.into()))].into(),
        )?;
    }
    group.padding(xml, "tblCellMar", &style.padding_cm, out)?;
    let lines = style
        .borders
        .iter()
        .map(|(&s, b)| Ok((s, b.attrs()?)))
        .collect::<Result<Vec<_>>>()?;
    group.sides(xml, "tblBorders", lines, out)?;
    // When both properties and grid are absent the properties must be
    // inserted first, even though their insertion offsets are identical.
    let mut grid_edits = Vec::new();
    grid.write_widths(xml, ns, table, &style.widths_cm, &mut grid_edits)?;
    if style.autofit == Some(true) {
        group.property(
            xml,
            "tblW",
            [("type", Some("auto".into())), ("w", Some("0".into()))].into(),
        )?;
    } else if (style.autofit == Some(false) || style.widths_cm.iter().any(Option::is_some))
        && let Some(total) = grid
            .widths
            .iter()
            .try_fold(0u32, |sum, w| sum.checked_add((*w)?))
    {
        group.property(xml, "tblW", size_attrs(total))?;
    }
    group.write(xml, out)?;
    out.append(&mut grid_edits);
    for (i, &row) in grid.rows.iter().enumerate() {
        set_row(xml, ns, row, i, style, out)?;
        for (j, &node) in grid.cells[i].iter().enumerate() {
            let entry = selected.get(&(i, j)).copied();
            let width = if let Some(cm) = entry.and_then(|c| c.width_cm) {
                if cm == 0. {
                    Some(grid.widths[j].unwrap_or(0))
                } else {
                    Some(twips(cm, 0.1, 55.)?)
                }
            } else if style.widths_cm.get(j).is_some_and(Option::is_some) {
                grid.widths[j]
            } else {
                None
            };
            if width.is_none() && entry.is_none() && style.borders.is_empty() {
                continue;
            }
            let group = Group::new(ns, node)?;
            let mut lines = BTreeMap::new();
            if let Some(old) = group.find("tcBorders") {
                for (idx, name) in edges(ns, Some(old)).into_iter().enumerate() {
                    let side = SIDES[idx];
                    if let Some(b) = style.borders.get(&table_side(side, i, j, n, m))
                        && child(old, ns, name).is_some()
                    {
                        lines.insert(side, b);
                    }
                }
            }
            if let Some(cell) = entry {
                for (&side, border) in &cell.borders {
                    if side >= Side::InsideH {
                        return Err(invalid("expected four cell borders"));
                    }
                    lines.insert(side, border);
                }
            }
            apply_cell(xml, group, entry, width, lines, out, &mut paragraph_budget)?;
        }
    }
    for (_, text) in &out[start..] {
        *budget = budget
            .checked_sub(text.len())
            .ok_or_else(|| invalid("table properties exceed XML limit"))?;
    }
    Ok(())
}

fn read_border(ns: &str, node: Node<'_, '_>) -> Option<Value> {
    let style = node.attribute((ns, "val"))?;
    if matches!(style, "nil" | "none") {
        return Some(json!({"style":"none"}));
    }
    if !matches!(style, "single" | "double" | "dashed" | "dotted") {
        return None;
    }
    let width = node
        .attribute((ns, "sz"))
        .and_then(|s| s.parse::<u32>().ok())
        .unwrap_or(6);
    let color = node
        .attribute((ns, "color"))
        .filter(|s| rgb(s))
        .unwrap_or("000000");
    Some(json!({"style":style,"color":color,"width_pt":f64::from(width)/8.}))
}

fn read_sides(group: &Group<'_>, value: &mut Value, cell: bool) {
    let ns = group.ns;
    for (name, key, borders) in [
        (
            if cell { "tcMar" } else { "tblCellMar" },
            "padding_cm",
            false,
        ),
        (
            if cell { "tcBorders" } else { "tblBorders" },
            "borders",
            true,
        ),
    ] {
        let Some(old) = group.find(name) else {
            continue;
        };
        let count = if cell || !borders { 4 } else { 6 };
        for (i, side) in edges(ns, Some(old)).into_iter().take(count).enumerate() {
            let Some(n) = child(old, ns, side) else {
                continue;
            };
            let property = if borders {
                read_border(ns, n)
            } else {
                dimension(ns, n, "w").map(|v| json!(cm(v)))
            };
            if let Some(property) = property {
                value[key][KEYS[i]] = property;
            }
        }
    }
}

fn read(ns: &str, table: Node<'_, '_>) -> Result<Value> {
    let grid = Grid::parse(ns, table)?;
    let table_props = Group::new(ns, table)?;
    let mut value = json!({});
    let align = table_props
        .find("jc")
        .and_then(|node| node.attribute((ns, "val")));
    value["align"] = json!(match align {
        Some("right" | "end") => "right",
        Some("center") => "center",
        _ => "left",
    });
    value["autofit"] = json!(
        !table_props
            .find("tblLayout")
            .is_some_and(|n| n.attribute((ns, "type")) == Some("fixed"))
    );
    value["widths_cm"] = json!(grid.widths.iter().map(|w| w.map(cm)).collect::<Vec<_>>());
    read_sides(&table_props, &mut value, false);
    let palette = super::read(ns, table);
    let mut heights = Vec::new();
    let mut rules = Vec::new();
    let mut cells = Vec::new();
    for (i, &row) in grid.rows.iter().enumerate() {
        let row_props = Group::new(ns, row)?;
        if i == 0 {
            value["header"] =
                json!(row_props.find("tblHeader").is_some_and(|n| !matches!(
                    n.attribute((ns, "val")),
                    Some("0" | "off" | "false")
                )));
        }
        let (size, rule) = height(ns, &row_props);
        heights.push(cm(size));
        rules.push(rule);
        for (j, &cell) in grid.cells[i].iter().enumerate() {
            let properties = Group::new(ns, cell)?;
            let mut item = json!({});
            if let Some(w) = cell_width(ns, cell)
                && Some(w) != grid.widths[j]
            {
                item["width_cm"] = json!(cm(w));
            }
            if let Some(align) = properties
                .find("vAlign")
                .and_then(|n| n.attribute((ns, "val")))
                && matches!(align, "top" | "bottom" | "center")
            {
                item["valign"] = json!(align);
            }
            if let Some(fill) = properties
                .find("shd")
                .and_then(|n| n.attribute((ns, "fill")))
                && rgb(fill)
                && !palette.as_ref().is_some_and(|p| p.color(i) == fill)
            {
                item["fill"] = json!(fill);
            }
            read_sides(&properties, &mut item, true);
            if !item.as_object().is_some_and(serde_json::Map::is_empty) {
                item["row"] = json!(i);
                item["column"] = json!(j);
                cells.push(item);
            }
        }
    }
    value["cells"] = Value::Array(cells);
    value["heights_cm"] = json!(heights);
    value["height_rules"] = json!(rules);
    Ok(value)
}

pub(crate) fn table_properties(bytes: &[u8], strict: bool) -> Result<Value> {
    views(bytes, strict, |ns, table| {
        read(ns, table).unwrap_or(Value::Null)
    })
}
