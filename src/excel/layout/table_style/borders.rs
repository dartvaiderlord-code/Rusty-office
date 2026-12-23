//! Range borders. A shared edge must not reappear after changing or erasing it
//! from the other side. Only clone the XF and border, never a cell's contents.
use super::*;
use std::collections::BTreeMap;

#[derive(Clone, Debug, Deserialize, serde::Serialize, PartialEq, Eq)]
#[serde(deny_unknown_fields)]
pub struct Line {
    pub style: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub color: Option<String>,
}

const SIDES: [&str; 4] = ["left", "right", "top", "bottom"];
const DIAGONAL: [(&str, &str); 2] = [
    ("diagonal_up", "diagonalUp"),
    ("diagonal_down", "diagonalDown"),
];

impl Line {
    fn check(&self) -> Result<()> {
        if !matches!(
            self.style.as_str(),
            "none"
                | "thin"
                | "medium"
                | "dashed"
                | "dotted"
                | "thick"
                | "double"
                | "hair"
                | "mediumDashed"
                | "dashDot"
                | "mediumDashDot"
                | "dashDotDot"
                | "mediumDashDotDot"
                | "slantDashDot"
        ) {
            return Err(invalid("unknown Excel line style"));
        }
        if let Some(color) = &self.color {
            rgb(color)?;
        }
        Ok(())
    }
    fn xml(&self, name: &str) -> Result<String> {
        self.check()?;
        if self.style == "none" {
            return Ok(format!("<{name}/>"));
        }
        let color = rgb(self.color.as_deref().unwrap_or("000000"))?;
        Ok(format!(
            r#"<{name} style="{}"><color rgb="{color}"/></{name}>"#,
            self.style
        ))
    }
}

fn flag(n: Node<'_, '_>, key: &str) -> bool {
    matches!(n.attribute(key), Some("1" | "true"))
}

pub(in crate::excel::layout) fn extract(n: Node<'_, '_>) -> BTreeMap<String, Line> {
    let mut result = BTreeMap::new();
    let mut take = |side: &str, key: &str| {
        if let Some(node) = child(n, side)
            && let Some(s) = node.attribute("style")
            && s != "none"
        {
            let color = child(node, "color")
                .and_then(|c| c.attribute("rgb"))
                .and_then(|s| s.get(s.len().checked_sub(6)?..))
                .map(str::to_owned);
            result.insert(
                key.to_owned(),
                Line {
                    style: s.to_string(),
                    color,
                },
            );
        }
    };
    take("start", "left");
    take("end", "right");
    for side in SIDES {
        take(side, side);
    }
    for (name, key) in DIAGONAL {
        if flag(n, key) {
            take("diagonal", name);
        }
    }
    result
}

pub(in crate::excel::layout) fn portable(map: &BTreeMap<String, Line>) -> Result<String> {
    if map
        .keys()
        .any(|k| !SIDES.contains(&k.as_str()) && !DIAGONAL.iter().any(|(s, _)| s == k))
    {
        return Err(invalid("unknown cell edge"));
    }
    let doc = Document::parse("<border/>")?;
    border(
        doc.root_element(),
        SIDES.map(|s| map.get(s)),
        DIAGONAL.map(|(s, _)| map.get(s)),
    )
}

fn border(
    old: Node<'_, '_>,
    sides: [Option<&Line>; 4],
    directions: [Option<&Line>; 2],
) -> Result<String> {
    let mut attrs = Vec::new();
    let mut active = false;
    let mut diagonal = None;
    for (i, (_, attr)) in DIAGONAL.iter().enumerate() {
        let mut enabled = flag(old, attr);
        if let Some(line) = directions[i] {
            enabled = line.style != "none";
            attrs.push((*attr, u8::from(enabled).to_string()));
            if enabled {
                if diagonal.is_some_and(|last| last != line) {
                    return Err(invalid("both diagonals must use the same style"));
                }
                diagonal = Some(line);
            }
        }
        active |= enabled;
    }
    let tag = attributes(old, &attrs)?;
    let at = opening_end(&tag)?;
    let mut out = tag[..at].trim_end_matches('/').to_owned();
    let name = out[1..]
        .split_whitespace()
        .next()
        .unwrap_or("border")
        .to_owned();
    out.push('>');
    let retained = |name: &str| child(old, name).map(source).unwrap_or_default();
    // Green displays logical edges on left-to-right sheets. Remove the
    // old alias when replacing an edge so a cleared line cannot reappear.
    for (i, key) in ["start", "end"].iter().enumerate() {
        if sides[i].is_none() {
            out.push_str(retained(key));
        }
    }
    for (side, line) in SIDES.iter().zip(sides) {
        if let Some(v) = line {
            out.push_str(&v.xml(side)?);
        } else {
            out.push_str(retained(side));
        }
    }
    if let Some(v) = diagonal {
        out.push_str(&v.xml("diagonal")?);
    } else if active || directions == [None, None] {
        out.push_str(retained("diagonal"));
    } else {
        out.push_str("<diagonal/>");
    }
    for n in old.children().filter(Node::is_element) {
        if !matches!(
            n.tag_name().name(),
            "left" | "right" | "top" | "bottom" | "diagonal" | "start" | "end"
        ) {
            out.push_str(source(n));
        }
    }
    out.push_str(&format!("</{name}>"));
    Ok(out)
}

pub(in crate::excel::layout) fn apply(
    xml: &str,
    sheet: Node<'_, '_>,
    style_xml: &str,
    change: &Change,
) -> Result<(String, String)> {
    let Change::Borders {
        range,
        left,
        right,
        top,
        bottom,
        inside_h,
        inside_v,
        diagonal_up,
        diagonal_down,
    } = change
    else {
        return Err(invalid("expected borders"));
    };
    let area = Rect::parse(range)?;
    let a = area.0;
    let b = area.1;
    let outer = [left, right, top, bottom].map(|s| s.as_deref());
    let inner = [
        inside_v.as_deref(),
        inside_v.as_deref(),
        inside_h.as_deref(),
        inside_h.as_deref(),
    ];
    let diagonals = [diagonal_up.as_deref(), diagonal_down.as_deref()];
    let mut count = 0;
    for line in outer.into_iter().chain(inner).chain(diagonals).flatten() {
        line.check()?;
        count += 1;
    }
    if count == 0 {
        return Err(invalid("select at least one border"));
    }
    let mut ids = inherited(sheet, area)?;
    let width = (b.column - a.column + 1) as usize;
    let offset = |p: Address| (p.row - a.row) as usize * width + (p.column - a.column) as usize;
    // Do not draw internal dividers through a merged cell.
    let mut hidden = vec![0u8; ids.len()];
    let mut covered = 0usize;
    if let Some(merges) = child(sheet, "mergeCells") {
        for node in merges.children().filter(|n| n.has_tag_name("mergeCell")) {
            let merged = Rect::parse(node.attribute("ref").unwrap_or_default())?;
            if !area.intersects(merged) {
                continue;
            }
            if !area.contains(merged.0) || !area.contains(merged.1) {
                return Err(invalid("select the entire merged area"));
            }
            for row in merged.0.row..=merged.1.row {
                for column in merged.0.column..=merged.1.column {
                    covered += 1;
                    if covered > ids.len() {
                        return Err(invalid("overlapping merges"));
                    }
                    hidden[offset(Address { row, column })] = u8::from(column > merged.0.column)
                        | u8::from(column < merged.1.column) << 1
                        | u8::from(row > merged.0.row) << 2
                        | u8::from(row < merged.1.row) << 3;
                }
            }
        }
    }
    let doc = Document::parse(style_xml)?;
    let root = root(&doc)?;
    let mut borders = Definitions::new(root, "borders", 65490)?;
    let mut xfs = Definitions::new(root, "cellXfs", 65490)?;
    let none = Line {
        style: "none".into(),
        color: None,
    };
    let mut known = HashMap::new();
    let mut resolve = |id: usize, code: [u8; 4], selected: bool| -> Result<usize> {
        let key = (id, code, selected);
        if let Some(&v) = known.get(&key) {
            return Ok(v);
        }
        let xf = xfs.get(id)?;
        let prior = property(xf, "borderId", 0)?;
        let base = borders.get(prior)?;
        let sides = std::array::from_fn(|i| match code[i] {
            1 => outer[i],
            2 => inner[i],
            3 => Some(&none),
            _ => None,
        });
        let diags = if selected { diagonals } else { [None, None] };
        let result = if sides == [None; 4] && diags == [None; 2]
            || !selected
                && !SIDES.iter().enumerate().any(|(i, k)| {
                    code[i] != 0
                        && [
                            child(base, k),
                            ["start", "end"].get(i).and_then(|key| child(base, key)),
                        ]
                        .into_iter()
                        .flatten()
                        .any(|n| n.attribute("style").is_some_and(|s| s != "none"))
                }) {
            id
        } else {
            let border_id = borders.intern(border(base, sides, diags)?)?;
            xfs.intern(attributes(
                xf,
                &[
                    ("borderId", border_id.to_string()),
                    ("applyBorder", "1".into()),
                ],
            )?)?
        };
        known.insert(key, result);
        Ok(result)
    };
    for (i, id) in ids.iter_mut().enumerate() {
        let r = a.row + (i / width) as u32;
        let c = a.column + (i % width) as u32;
        let edge = [c == a.column, c == b.column, r == a.row, r == b.row];
        let code = std::array::from_fn(|k| {
            if hidden[i] & (1 << k) != 0 {
                0
            } else if edge[k] {
                1
            } else {
                2
            }
        });
        *id = resolve(*id, code, true)?;
    }
    // Clear stale opposing edges on already styled neighbouring cells.
    // Do not materialise blank neighbours or expand the used range.
    let mut neighbors = Vec::new();
    for n in cells(sheet)?.filter(|n| n.has_attribute("s")) {
        let p = address(n)?;
        if area.contains(p) {
            continue;
        }
        let side = if (a.row..=b.row).contains(&p.row) && p.column == a.column - 1 {
            0
        } else if (a.row..=b.row).contains(&p.row) && p.column == b.column + 1 {
            1
        } else if (a.column..=b.column).contains(&p.column) && p.row == a.row - 1 {
            2
        } else if (a.column..=b.column).contains(&p.column) && p.row == b.row + 1 {
            3
        } else {
            continue;
        };
        if outer[side].is_none() {
            continue;
        }
        let mut code = [0; 4];
        code[side ^ 1] = 3;
        let id = property(n, "s", 0)?;
        let changed = resolve(id, code, false)?;
        if changed != id {
            neighbors.push((n.range(), attributes(n, &[("s", changed.to_string())])?));
        }
    }
    let mut edits = Vec::new();
    borders.write(&mut edits)?;
    xfs.write(&mut edits)?;
    let result = splice(style_xml, edits)?;
    if result.len() > 16 << 20 {
        return Err(invalid("style limit exceeded"));
    }
    Document::parse(&result)?;
    let sheet_xml = if neighbors.is_empty() {
        styles::set(xml, sheet, area, |p| ids[offset(p)])?
    } else {
        let xml = splice(xml, neighbors)?;
        let doc = Document::parse(&xml)?;
        styles::set(&xml, doc.root_element(), area, |p| ids[offset(p)])?
    };
    Ok((sheet_xml, result))
}
