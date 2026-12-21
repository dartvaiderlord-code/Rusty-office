use super::*;
use crate::paper::{Margins, Orientation, Paper};
use std::fmt::Write;

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Setup {
    pub paper: Paper,
    pub orientation: Orientation,
    pub margins_mm: Option<Margins>,
    pub grid_lines: Option<bool>,
    pub center_horizontally: Option<bool>,
    pub center_vertically: Option<bool>,
    pub black_and_white: Option<bool>,
}

// Worksheet children following the hyperlinks element in schema order.
const ORDER: &[&str] = &[
    "printOptions",
    "pageMargins",
    "pageSetup",
    "headerFooter",
    "rowBreaks",
    "colBreaks",
    "customProperties",
    "cellWatches",
    "ignoredErrors",
    "smartTags",
    "drawing",
    "legacyDrawing",
    "legacyDrawingHF",
    "picture",
    "oleObjects",
    "controls",
    "webPublishItems",
    "tableParts",
    "extLst",
];
fn position(name: &str) -> Option<usize> {
    ORDER.iter().position(|v| *v == name)
}

fn put(xml: &str, name: &str, attrs: &[(&str, String)], body: Option<String>) -> Result<String> {
    let doc = Document::parse(xml)?;
    let root = root(&doc)?;
    let existing = child(root, name);
    let prefix = match existing {
        Some(node) if body.is_none() => {
            return splice(xml, vec![(node.range(), attributes(node, attrs)?)]);
        }
        _ => format!(
            "<{name}{}",
            attrs
                .iter()
                .map(|(key, v)| format!(" {key}=\"{v}\""))
                .collect::<String>()
        ),
    };
    let value = match body {
        None => prefix + "/>",
        Some(text) if text.is_empty() => String::new(),
        Some(text) => format!("{prefix}>{text}</{name}>"),
    };
    let span = if let Some(node) = existing {
        node.range()
    } else {
        let rank = position(name).ok_or_else(|| invalid("unknown print element"))?;
        let pos = root
            .children()
            .find(|n| n.is_element() && position(n.tag_name().name()).is_some_and(|p| p > rank))
            .map(|n| n.range().start)
            .or_else(|| xml.rfind("</"))
            .ok_or_else(|| invalid("empty worksheet"))?;
        pos..pos
    };
    splice(xml, vec![(span, value)])
}
fn flag(b: bool) -> String {
    u8::from(b).to_string()
}

pub(super) fn setup(xml: &str, setup: &Setup) -> Result<String> {
    let (mut width, mut height, id) = setup.paper.dimensions();
    let name = match setup.orientation {
        Orientation::Portrait => "portrait",
        Orientation::Landscape => {
            std::mem::swap(&mut width, &mut height);
            "landscape"
        }
    };
    let mut attrs = vec![
        ("orientation", name.to_owned()),
        ("paperSize", id.to_string()),
        ("usePrinterDefaults", "0".into()),
    ];
    if let Some(b) = setup.black_and_white {
        attrs.push(("blackAndWhite", flag(b)));
    }
    let mut out = put(xml, "pageSetup", &attrs, None)?;
    if let Some(m) = setup.margins_mm {
        m.validate(width, height)?;
        let inches = |v: f64| format!("{:.8}", v / 25.4);
        let mut attrs = vec![
            ("left", inches(m.left)),
            ("right", inches(m.right)),
            ("top", inches(m.top)),
            ("bottom", inches(m.bottom)),
        ];
        let doc = Document::parse(&out)?;
        let margins = child(root(&doc)?, "pageMargins");
        for (attr, space) in [("header", m.top), ("footer", m.bottom)] {
            if !margins.is_some_and(|n| n.has_attribute(attr)) {
                attrs.push((attr, inches(space.min(7.62))));
            }
        }
        out = put(&out, "pageMargins", &attrs, None)?;
    }
    let mut options = Vec::new();
    if let Some(b) = setup.grid_lines {
        options.extend([("gridLines", flag(b)), ("gridLinesSet", "1".into())]);
    }
    if let Some(b) = setup.center_horizontally {
        options.push(("horizontalCentered", flag(b)));
    }
    if let Some(b) = setup.center_vertically {
        options.push(("verticalCentered", flag(b)));
    }
    if !options.is_empty() {
        out = put(&out, "printOptions", &options, None)?;
    }
    Ok(out)
}

pub(super) fn breaks(
    xml: &str,
    rows: &Option<Vec<u32>>,
    columns: &Option<Vec<u32>>,
) -> Result<String> {
    if rows.is_none() && columns.is_none() {
        return Err(invalid("expected row or column breaks"));
    }
    let mut out = xml.to_owned();
    for (name, items, limit, max) in [
        (
            "rowBreaks",
            rows,
            crate::excel::ROWS,
            crate::excel::COLS - 1,
        ),
        (
            "colBreaks",
            columns,
            crate::excel::COLS,
            crate::excel::ROWS - 1,
        ),
    ] {
        let Some(items) = items else { continue };
        if items.len() > 1026
            || items.iter().any(|id| *id == 0 || *id >= limit)
            || items.windows(2).any(|w| w[0] >= w[1])
        {
            return Err(invalid(
                "expected up to 1026 increasing page break positions inside the sheet",
            ));
        }
        let mut s = String::new();
        for id in items {
            write!(s, "<brk id=\"{id}\" min=\"0\" max=\"{max}\" man=\"1\"/>").unwrap();
        }
        let count = items.len().to_string();
        out = put(
            &out,
            name,
            &[("count", count.clone()), ("manualBreakCount", count)],
            Some(s),
        )?;
    }
    Ok(out)
}

pub(super) fn inspect(root: Node<'_, '_>) -> Value {
    let setup = child(root, "pageSetup");
    let margins = child(root, "pageMargins");
    let options = child(root, "printOptions");
    let flag = |n: Option<Node<'_, '_>>, key: &str| {
        n.and_then(|v| v.attribute(key))
            .map(|v| matches!(v, "1" | "true"))
    };
    let mm = |key: &str| {
        margins
            .and_then(|n| n.attribute(key)?.parse::<f64>().ok())
            .map(|n| (n * 2540.).round() / 100.)
    };
    let list = |name: &str| {
        child(root, name)
            .into_iter()
            .flat_map(|n| n.children())
            .filter(|n| n.has_tag_name("brk"))
            .filter_map(|n| n.attribute("id")?.parse::<u32>().ok())
            .collect::<Vec<_>>()
    };
    json!({"paper":setup.and_then(|n|match n.attribute("paperSize")?{"1"=>Some("letter"),"5"=>Some("legal"),"8"=>Some("a3"),"9"=>Some("a4"),"11"=>Some("a5"),_=>None}),
        "orientation":setup.and_then(|n|n.attribute("orientation")),
        "margins_mm":{"left":mm("left"),"right":mm("right"),"top":mm("top"),"bottom":mm("bottom")},
        "grid_lines":flag(options,"gridLines"),"center_horizontally":flag(options,"horizontalCentered"),
        "center_vertically":flag(options,"verticalCentered"),"black_and_white":flag(setup,"blackAndWhite"),
        "rows":list("rowBreaks"),"columns":list("colBreaks")})
}
