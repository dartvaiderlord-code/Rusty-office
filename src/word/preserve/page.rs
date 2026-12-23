//! Preserve the producer's section, page borders, column definitions and
//! header/footer references. Only change the requested page geometry.
use super::{Node, Patch, Result, format, invalid};
use crate::paper::{Margins, Orientation};
use crate::word::pages::Setup;

const TICKS_PER_MM: f64 = 1440. / 25.4;

fn ticks(mm: f64) -> String {
    ((mm * TICKS_PER_MM).round() as i32).to_string()
}

// Strict WordprocessingML also permits universal measurements. The original
// lexical value is retained when the page rotates, including custom sizes.
fn mm(raw: &str) -> Result<f64> {
    if let Ok(value) = raw.parse::<f64>()
        && value.abs() <= f64::from(i32::MAX)
    {
        // Match the rounded twips of the model for imported decimal values.
        return Ok(value.round() / TICKS_PER_MM);
    }
    for (unit, scale) in [
        ("mm", 1.),
        ("cm", 10.),
        ("in", 25.4),
        ("pt", 25.4 / 72.),
        ("pc", 25.4 / 6.),
        ("pi", 25.4 / 6.),
    ] {
        if let Some(number) = raw.strip_suffix(unit)
            && let Ok(value) = number.parse::<f64>()
            && (value * scale * TICKS_PER_MM).abs() <= f64::from(i32::MAX)
        {
            return Ok(value * scale);
        }
    }
    Err(invalid("unknown Word page dimension"))
}

fn unique<'a>(parent: Node<'a, 'a>, ns: &str, tag: &str) -> Result<Option<Node<'a, 'a>>> {
    let mut nodes = parent.descendants().filter(|n| n.has_tag_name((ns, tag)));
    let item = nodes.next();
    if nodes.next().is_some() || item.is_some_and(|n| n.parent() != Some(parent)) {
        return Err(invalid(
            "expected one direct Word section and unambiguous page properties",
        ));
    }
    Ok(item)
}

fn geometry(
    ns: &str,
    size: Option<Node<'_, '_>>,
    margins: Option<Node<'_, '_>>,
    setup: &Setup,
) -> Result<(format::Attrs, format::Attrs)> {
    let mut paper = format::Attrs::new();
    let mut edges = format::Attrs::new();
    let attr = |key| size.and_then(|node| node.attribute((ns, key)));
    let raw = attr("w").zip(attr("h"));
    let (mut width, mut height) = match raw {
        Some((w, h)) => (mm(w)?, mm(h)?),
        None if attr("w").is_none() && attr("h").is_none() => (215.9, 279.4),
        None => return Err(invalid("incomplete Word page dimensions")),
    };
    if width <= 0. || height <= 0. {
        return Err(invalid("invalid Word page dimensions"));
    }
    let landscape = match setup.orientation {
        Some(Orientation::Landscape) => true,
        Some(Orientation::Portrait) => false,
        None => match attr("orient") {
            Some("landscape") => true,
            Some("portrait") => false,
            None => width > height,
            _ => return Err(invalid("unknown Word page orientation")),
        },
    };
    if let Some(requested) = setup.paper_size()? {
        let (w, h) = (requested.width, requested.height);
        (width, height) = if landscape { (h, w) } else { (w, h) };
        paper.insert("w", Some(ticks(width)));
        paper.insert("h", Some(ticks(height)));
        if attr("code").is_some() {
            // A custom sheet has no standard printer paper code.
            paper.insert("code", setup.paper.map(|p| p.dimensions().2.to_string()));
        }
    } else if (setup.orientation.is_some() || raw.is_none())
        && (width > height) != landscape
        && width != height
    {
        std::mem::swap(&mut width, &mut height);
        if let Some((w, h)) = raw {
            paper.insert("w", Some(h.into()));
            paper.insert("h", Some(w.into()));
        }
    }
    if setup.orientation.is_some() {
        let orientation = if landscape { "landscape" } else { "portrait" };
        paper.insert("orient", Some(orientation.into()));
    }

    let margin = |key| margins.and_then(|node| node.attribute((ns, key)));
    // Respect logical names in a producer's original section. Introducing
    // left/right alongside start/end would leave two conflicting values.
    let side = |physical, logical| match (margin(physical), margin(logical)) {
        (Some(_), Some(_)) => Err(invalid("ambiguous Word page margin")),
        (None, Some(_)) => Ok(logical),
        _ => Ok(physical),
    };
    let left = side("left", "start")?;
    let right = side("right", "end")?;
    if let Some(values) = setup.margins_mm {
        values.validate(width, height)?;
        for (key, value) in [
            ("top", values.top),
            (right, values.right),
            ("bottom", values.bottom),
            (left, values.left),
        ] {
            edges.insert(key, Some(ticks(value)));
        }
        // CT_PageMar requires all seven attributes. Keep nondefault offsets
        // and the binding gutter exactly as supplied by the producer.
        for (key, default) in [("header", "720"), ("footer", "720"), ("gutter", "0")] {
            if margin(key).is_none() {
                edges.insert(key, Some(default.into()));
            }
        }
    } else {
        let existing = |key| mm(margin(key).unwrap_or("1440"));
        Margins {
            top: existing("top")?.abs(),
            right: existing(right)?,
            bottom: existing("bottom")?.abs(),
            left: existing(left)?,
        }
        .validate(width, height)?;
    }
    Ok((paper, edges))
}

fn closing(xml: &str, node: Node<'_, '_>) -> Result<usize> {
    xml[node.range()]
        .rfind("</")
        .map(|pos| node.range().start + pos)
        .ok_or_else(|| invalid("missing Word section closing tag"))
}

pub(super) fn apply(
    xml: &str,
    ns: &str,
    body: Node<'_, '_>,
    setup: &Setup,
    patches: &mut Vec<Patch>,
) -> Result<()> {
    if setup.section.unwrap_or(0) != 0
        || setup.start_number.is_some()
        || setup.different_first_page.is_some()
        || setup.columns.is_some()
        || setup.column_gap_mm.is_some()
        || setup.column_separator.is_some()
        || (setup.paper.is_none()
            && setup.custom_mm.is_none()
            && setup.orientation.is_none()
            && setup.margins_mm.is_none())
    {
        return Err(invalid(
            "expected margins, paper or orientation for a single Word section",
        ));
    }
    let section = unique(body, ns, "sectPr")?;
    if section.is_some_and(|node| {
        node.next_siblings()
            .skip(1)
            .any(|n| n.tag_name().namespace() == Some(ns))
            || node
                .descendants()
                .any(|n| n.has_tag_name((ns, "sectPrChange")))
    }) {
        return Err(invalid("expected an untracked final Word section"));
    }
    let owner = section.unwrap_or(body);
    let size = unique(owner, ns, "pgSz")?;
    let margins = unique(owner, ns, "pgMar")?;
    let (paper, edges) = geometry(ns, size, margins, setup)?;
    let mut inserted = String::new();
    for (tag, old, attributes) in [("pgSz", size, paper), ("pgMar", margins, edges)] {
        if attributes.is_empty() {
            continue;
        }
        if let Some(node) = old {
            patches.push((node.range(), format::alter(xml, ns, node, &attributes)?));
            continue;
        }
        let value = format::fresh(ns, owner, tag, &attributes)?;
        if section.is_none() || xml[owner.range()].ends_with("/>") {
            inserted.push_str(&value);
            continue;
        }
        // CT_SectPr has a fixed order. Place missing properties after the
        // references and section type, before the next page property.
        let mut at = closing(xml, owner)?;
        for node in owner
            .children()
            .filter(|n| n.tag_name().namespace() == Some(ns))
        {
            match node.tag_name().name() {
                "headerReference" | "footerReference" | "footnotePr" | "endnotePr" | "type" => (),
                "pgSz" if tag == "pgMar" => (),
                _ => {
                    at = node.range().start;
                    break;
                }
            }
        }
        patches.push((at..at, value));
    }
    if !inserted.is_empty() {
        if section.is_none() {
            let (w, extra) = format::prefix(ns, body)?;
            inserted = format!("<{w}:sectPr{extra}>{inserted}</{w}:sectPr>");
        }
        if xml[owner.range()].ends_with("/>") {
            patches.push((owner.range(), format::expand(xml, owner, &inserted)?));
        } else {
            let at = closing(xml, owner)?;
            patches.push((at..at, inserted));
        }
    }
    Ok(())
}
