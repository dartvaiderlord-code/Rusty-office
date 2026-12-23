//! Guarded inline DrawingML resizing. Pixel values are converted once to
//! integer EMUs. No compression, image decoding or relationship rewrites.
use super::{Error, Node, Patch, Result, invalid, namespaces, relocate};
use std::collections::{HashMap, HashSet};

type Size = [u32; 2];
#[derive(Default)]
pub(super) struct Request {
    pub size: Option<Size>,
    pub destination: Option<relocate::Destination>,
}
type Requests = HashMap<(usize, Size), Request>;
pub(super) type Pictures = HashMap<usize, Requests>;

pub(super) fn extent(width: f64, height: f64) -> Result<Size> {
    if !(1.0..=4096.0).contains(&width) || !(1.0..=4096.0).contains(&height) {
        return Err(invalid("picture size must be in 1..4096 pixels"));
    }
    Ok([width, height].map(|n| (n * 9525.).round() as u32))
}

fn one<'a>(parent: Node<'a, 'a>, ns: &str, tag: &str) -> Result<Node<'a, 'a>> {
    let mut items = parent.children().filter(|n| n.has_tag_name((ns, tag)));
    let item = items
        .next()
        .ok_or_else(|| invalid("missing inline picture element"))?;
    if items.next().is_some() {
        return Err(invalid("ambiguous inline picture element"));
    }
    Ok(item)
}

fn dimensions(node: Node<'_, '_>) -> Result<Size> {
    let get = |key: &str| {
        node.attribute(key)
            .and_then(|v| v.parse::<u32>().ok())
            .filter(|v| *v > 0)
            .ok_or_else(|| invalid("invalid inline picture extent"))
    };
    Ok([get("cx")?, get("cy")?])
}

fn replace(node: Node<'_, '_>, size: Size, out: &mut Vec<Patch>) -> Result<()> {
    for (name, value) in ["cx", "cy"].into_iter().zip(size) {
        let attr = node
            .attribute_node(name)
            .ok_or_else(|| invalid("missing inline picture dimension"))?;
        if attr.value() != value.to_string() {
            out.push((attr.range_value(), value.to_string()));
        }
    }
    Ok(())
}

pub(super) fn apply(
    ns: &str,
    index: usize,
    paragraph: Node<'_, '_>,
    requests: &Requests,
    out: &mut Vec<Patch>,
    moved: &mut relocate::Drawings,
) -> Result<()> {
    let (wp, a, pic, r) = if ns == namespaces::WORD.0 {
        (
            namespaces::WP.0,
            namespaces::DRAWING.0,
            namespaces::PICTURE.0,
            namespaces::R_STRICT,
        )
    } else {
        (
            namespaces::WP.1,
            namespaces::DRAWING.1,
            namespaces::PICTURE.1,
            namespaces::R_NORMAL,
        )
    };
    let mut offset = 0;
    let mut matched = HashSet::new();
    for node in paragraph.descendants().filter(Node::is_element) {
        if node.tag_name().namespace() != Some(ns) {
            continue;
        }
        let in_run = node.parent().is_some_and(|p| p.has_tag_name((ns, "r")));
        match node.tag_name().name() {
            "t" if in_run => offset += node.text().unwrap_or_default().chars().count(),
            "tab" | "br" | "cr" if in_run => offset += 1,
            "sdt" | "txbxContent" | "ins" | "del" | "moveFrom" | "moveTo" | "sym"
            | "softHyphen" | "noBreakHyphen" => {
                return Err(invalid("ambiguous inline picture position"));
            }
            "drawing" if in_run => {
                if !node.children().any(|c| c.has_tag_name((wp, "inline"))) {
                    continue;
                }
                let inline = one(node, wp, "inline")?;
                let outer = one(inline, wp, "extent")?;
                let old = dimensions(outer)?;
                let key = (offset, old);
                let Some(request) = requests.get(&key) else {
                    continue;
                };
                if !matched.insert(key) {
                    return Err(invalid("indistinguishable inline pictures"));
                }
                let container = node.parent().and_then(|run| run.parent());
                if !container.is_some_and(|c| {
                    c == paragraph
                        || (c.has_tag_name((ns, "hyperlink")) && c.parent() == Some(paragraph))
                }) {
                    return Err(invalid("unsupported inline picture container"));
                }
                let data = one(one(inline, a, "graphic")?, a, "graphicData")?;
                let image = one(data, pic, "pic")?;
                let blip = one(one(image, pic, "blipFill")?, a, "blip")?;
                if !blip
                    .attribute((r, "embed"))
                    .is_some_and(|id| !id.is_empty())
                    || blip.has_attribute((r, "link"))
                {
                    return Err(invalid("expected embedded picture"));
                }
                let mut dimensions_to_change = Vec::new();
                // Moving alone does not reinterpret or modify the producer's
                // rotation, crop, transform or aspect ratio.
                if let Some(size) = request.size {
                    let shape = one(image, pic, "spPr")?;
                    if shape.children().any(|n| n.has_tag_name((a, "xfrm"))) {
                        let transform = one(shape, a, "xfrm")?;
                        let inner = one(transform, a, "ext")?;
                        if transform.attribute("rot").is_some_and(|v| v != "0")
                            || dimensions(inner)? != old
                        {
                            return Err(invalid("unsupported inline picture transformation"));
                        }
                        replace(inner, size, &mut dimensions_to_change)?;
                    }
                    replace(outer, size, &mut dimensions_to_change)?;
                }
                if let Some(destination) = request.destination {
                    if container != Some(paragraph) {
                        return Err(invalid("cannot detach a picture from a hyperlink"));
                    }
                    out.push(moved.take(ns, index, node, destination, dimensions_to_change)?);
                } else {
                    out.extend(dimensions_to_change);
                }
            }
            _ => (),
        }
    }
    if matched.len() != requests.len() {
        return Err(Error::Conflict);
    }
    Ok(())
}
