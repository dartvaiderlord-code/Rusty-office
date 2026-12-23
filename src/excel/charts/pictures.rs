//! Embedded, movable pictures on top of worksheet cells. Never follow links
//! outside the OPC package, flatten a worksheet or overwrite a shared image.
use super::*;
use crate::word::pictures::Budget;
use std::ops::Range;

const EMU: u64 = 9525;
const MAX_PICTURES: usize = 256;
const PNG_TYPE: &str = "image/png";

#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case", deny_unknown_fields)]
pub enum PictureEdit {
    Insert {
        png: String,
        at: String,
        width_px: u32,
        height_px: u32,
        #[serde(default)]
        alt: String,
    },
    Update {
        id: u32,
        at: String,
        width_px: u32,
        height_px: u32,
        #[serde(default)]
        offset_x: u32,
        #[serde(default)]
        offset_y: u32,
        alt: Option<String>,
        png: Option<String>,
    },
    Delete {
        id: u32,
    },
}

fn one<'a>(parent: Node<'a, 'a>, local: &str) -> Option<Node<'a, 'a>> {
    let mut children = parent.children().filter(|n| {
        n.has_tag_name(local) && n.tag_name().namespace() == parent.tag_name().namespace()
    });
    let first = children.next()?;
    children.next().is_none().then_some(first)
}

fn pixels(raw: &str) -> Option<u32> {
    let value = raw.parse::<u64>().ok()?.checked_add(EMU / 2)? / EMU;
    (value <= 100_000).then_some(value as u32)
}

fn marker(node: Node<'_, '_>) -> Option<(String, u32, u32)> {
    let column = one(node, "col")?
        .text()?
        .parse::<u32>()
        .ok()?
        .checked_add(1)?;
    let row = one(node, "row")?
        .text()?
        .parse::<u32>()
        .ok()?
        .checked_add(1)?;
    if column > 16384 || row > 1048576 {
        return None;
    }
    Some((
        Address { column, row }.a1(),
        pixels(one(node, "colOff")?.text()?)?,
        pixels(one(node, "rowOff")?.text()?)?,
    ))
}

struct Picture<'a> {
    id: u32,
    anchor: Node<'a, 'a>,
    props: Node<'a, 'a>,
    blip: Node<'a, 'a>,
    file: String,
    link: Range<usize>,
    rid: &'a str,
    editable: bool,
    details: Value,
}

fn read<'a>(anchor: Node<'a, 'a>, links: Node<'_, '_>, ns: &Names) -> Option<Picture<'a>> {
    if !matches!(anchor.tag_name().name(), "oneCellAnchor" | "twoCellAnchor")
        || anchor.tag_name().namespace() != Some(&ns.xdr)
    {
        return None;
    }
    let pic = one(anchor, "pic")?;
    let props = one(one(pic, "nvPicPr")?, "cNvPr")?;
    let id = props.attribute("id")?.parse::<u32>().ok()?;
    let fill = one(pic, "blipFill")?;
    let blip = fill
        .children()
        .find(|n| n.has_tag_name((ns.a.as_str(), "blip")))?;
    let rid = blip.attribute((ns.r, "embed"))?;
    let mut rels = links
        .children()
        .filter(|n| n.has_tag_name((REL, "Relationship")) && n.attribute("Id") == Some(rid));
    let rel = rels.next()?;
    if rels.next().is_some()
        || !matches!(rel.attribute("TargetMode"), None | Some("Internal"))
        || rel.attribute("Type")? != format!("{}/image", ns.r)
    {
        return None;
    }
    let file = resolve("xl/drawings", rel.attribute("Target")?).ok()?;
    let name = file.strip_prefix("xl/media/")?;
    if name.contains('/')
        || !matches!(
            name.rsplit_once('.')?.1.to_ascii_lowercase().as_str(),
            "png" | "jpeg" | "jpg"
        )
    {
        return None;
    }
    let (at, x, y) = marker(one(anchor, "from")?)?;
    let mut details = json!({"id":id,"part":file,"at":at,"offset_x":x,"offset_y":y,"alt":props.attribute("descr").unwrap_or(""),"name":props.attribute("name").unwrap_or("")});
    let editable = anchor.has_tag_name("oneCellAnchor")
        && !anchor
            .descendants()
            .any(|n| matches!(n.tag_name().name(), "AlternateContent" | "svgBlip"));
    if anchor.has_tag_name("oneCellAnchor") {
        let extent = one(anchor, "ext")?;
        details["width_px"] = json!(pixels(extent.attribute("cx")?)?);
        details["height_px"] = json!(pixels(extent.attribute("cy")?)?);
    } else {
        let (end, x2, y2) = marker(one(anchor, "to")?)?;
        details["to"] = json!(end);
        details["to_x"] = json!(x2);
        details["to_y"] = json!(y2);
    }
    details["editable"] = json!(editable);
    Some(Picture {
        id,
        anchor,
        props,
        blip,
        file,
        link: rel.range(),
        rid,
        editable,
        details,
    })
}

fn image_part(
    zip: &mut package::Archive<'_>,
    manifest: &mut String,
    ns: &Names,
    links: &mut String,
    delta: &mut Changes,
    data: Vec<u8>,
) -> Result<String> {
    let doc = Document::parse(manifest)?;
    let mut names: HashSet<_> = doc
        .descendants()
        .filter_map(|n| n.attribute("PartName"))
        .map(|p| p.trim_start_matches('/').to_ascii_lowercase())
        .collect();
    for i in 0..zip.len() {
        names.insert(zip.by_index_raw(i)?.name()?.to_ascii_lowercase());
    }
    let path = (1..=names.len() + 1)
        .map(|id| format!("xl/media/rustypicture{id}.png"))
        .find(|path| !names.contains(path))
        .ok_or_else(|| invalid("image part limit"))?;
    append(
        manifest,
        &format!(r#"<Override xmlns="{TYPES}" PartName="/{path}" ContentType="{PNG_TYPE}"/>"#),
    )?;
    let rid = add_rel(links, ns, "image", &path[3..])?;
    delta.binary.insert(path, data);
    Ok(rid)
}

fn description(text: &str) -> Result<String> {
    if text.chars().count() > 1024
        || text
            .chars()
            .any(|c| c.is_control() && !matches!(c, '\n' | '\r' | '\t'))
    {
        return Err(invalid("invalid picture description"));
    }
    Ok(escape(text)
        .replace('\n', "&#10;")
        .replace('\r', "&#13;")
        .replace('\t', "&#9;"))
}

fn picture_xml(
    ns: &Names,
    pos: Address,
    shape: u32,
    rid: &str,
    w: u32,
    h: u32,
    alt: &str,
) -> Result<String> {
    let (row, col) = (pos.row - 1, pos.column - 1);
    let (cx, cy) = (u64::from(w) * EMU, u64::from(h) * EMU);
    let alt = description(alt)?;
    Ok(format!(
        concat!(
            r#"<xdr:oneCellAnchor xmlns:xdr="{xdr}" xmlns:a="{a}" xmlns:r="{r}">"#,
            r#"<xdr:from><xdr:col>{col}</xdr:col><xdr:colOff>0</xdr:colOff><xdr:row>{row}</xdr:row><xdr:rowOff>0</xdr:rowOff></xdr:from><xdr:ext cx="{cx}" cy="{cy}"/>"#,
            r#"<xdr:pic><xdr:nvPicPr><xdr:cNvPr id="{shape}" name="Picture {shape}" descr="{alt}"/><xdr:cNvPicPr><a:picLocks noChangeAspect="1"/></xdr:cNvPicPr></xdr:nvPicPr>"#,
            r#"<xdr:blipFill><a:blip r:embed="{rid}"/><a:stretch><a:fillRect/></a:stretch></xdr:blipFill>"#,
            r#"<xdr:spPr><a:prstGeom prst="rect"><a:avLst/></a:prstGeom></xdr:spPr></xdr:pic><xdr:clientData/></xdr:oneCellAnchor>"#
        ),
        xdr = ns.xdr,
        a = ns.a,
        r = ns.r,
        col = col,
        row = row,
        cx = cx,
        cy = cy,
        shape = shape,
        alt = alt,
        rid = rid
    ))
}

impl Picture<'_> {
    fn detach(
        &self,
        zip: &mut package::Archive<'_>,
        ns: &Names,
        manifest: &mut String,
        links: &mut String,
        delta: &mut Changes,
    ) -> Result<()> {
        let uses = self
            .anchor
            .document()
            .descendants()
            .flat_map(|n| n.attributes())
            .filter(|a| a.namespace() == Some(ns.r) && a.value() == self.rid)
            .count();
        if uses != 1 {
            return Ok(());
        }
        links.replace_range(self.link.clone(), "");
        if incoming(zip, &self.file)? == 1 {
            let ct = Document::parse(manifest)?;
            let target = format!("/{}", self.file);
            if let Some(item) = ct.root_element().children().find(|n| {
                n.has_tag_name((TYPES, "Override")) && n.attribute("PartName") == Some(&target)
            }) {
                let key = item.range();
                manifest.replace_range(key, "");
            }
            delta.remove.insert(self.file.clone());
        }
        Ok(())
    }

    // A picture can own clickable and hover hyperlinks. Discard only
    // external URLs whose last use disappears along with this anchor.
    fn remove_unused_urls(&self, ns: &Names, links: &mut String) -> Result<()> {
        let span = self.anchor.range();
        let mut removed = HashSet::new();
        let mut kept = HashSet::new();
        for n in self
            .anchor
            .document()
            .descendants()
            .filter(Node::is_element)
        {
            let inside = span.contains(&n.range().start);
            for attr in n.attributes().filter(|a| a.namespace() == Some(ns.r)) {
                if inside {
                    removed.insert(attr.value());
                } else {
                    kept.insert(attr.value());
                }
            }
        }
        let rels = Document::parse(links)?;
        let kind = format!("{}/hyperlink", ns.r);
        let mut edits = Vec::new();
        for node in rels
            .root_element()
            .children()
            .filter(|n| n.has_tag_name((REL, "Relationship")))
        {
            if node.attribute("TargetMode") == Some("External")
                && node.attribute("Type") == Some(kind.as_str())
                && node
                    .attribute("Id")
                    .is_some_and(|id| removed.contains(id) && !kept.contains(id))
            {
                edits.push((node.range(), String::new()));
            }
        }
        if !edits.is_empty() {
            *links = splice(links, edits)?;
        }
        Ok(())
    }

    fn update(&self, ns: &Names, edit: &PictureEdit, rid: Option<String>) -> Result<String> {
        let PictureEdit::Update {
            at,
            width_px,
            height_px,
            offset_x,
            offset_y,
            alt,
            ..
        } = edit
        else {
            return Err(invalid("expected update"));
        };
        let pos = Address::parse(at)?;
        if !self.editable
            || !(1..=8192).contains(width_px)
            || !(1..=8192).contains(height_px)
            || (*offset_x).max(*offset_y) > 100000
        {
            return Err(invalid("unsupported picture or size"));
        }
        let xml = self.anchor.document().input_text();
        let mut edits = Vec::new();
        let from = one(self.anchor, "from").ok_or_else(|| invalid("missing picture position"))?;
        for (key, n) in [
            ("col", u64::from(pos.column - 1)),
            ("row", u64::from(pos.row - 1)),
            ("colOff", u64::from(*offset_x) * EMU),
            ("rowOff", u64::from(*offset_y) * EMU),
        ] {
            let value = one(from, key)
                .and_then(|n| n.first_child())
                .filter(Node::is_text)
                .ok_or_else(|| invalid("missing marker"))?;
            edits.push((value.range(), n.to_string()));
        }
        for extent in self.anchor.descendants().filter(|n| {
            (n.parent() == Some(self.anchor) && n.has_tag_name((ns.xdr.as_str(), "ext")))
                || (n.has_tag_name((ns.a.as_str(), "ext"))
                    && n.parent()
                        .is_some_and(|p| p.has_tag_name((ns.a.as_str(), "xfrm"))))
        }) {
            for (key, n) in [("cx", width_px), ("cy", height_px)] {
                let a = extent
                    .attribute_node(key)
                    .ok_or_else(|| invalid("missing picture dimensions"))?;
                edits.push((a.range_value(), (u64::from(*n) * EMU).to_string()));
            }
        }
        if let Some(alt) = alt {
            let text = description(alt)?;
            if let Some(a) = self.props.attribute_node("descr") {
                edits.push((a.range_value(), text));
            } else {
                let p = self.props.range().start + 1;
                let start = p + xml[p..self.props.range().end]
                    .find([' ', '\n', '\t', '\r', '/', '>'])
                    .ok_or_else(|| invalid("missing object name"))?;
                edits.push((start..start, format!(r#" descr="{text}""#)));
            }
        }
        if let Some(link) = rid {
            let a = self
                .blip
                .attribute_node((ns.r, "embed"))
                .ok_or_else(|| invalid("missing image link"))?;
            edits.push((a.range_value(), link));
        }
        splice(xml, edits)
    }
}

impl Session {
    pub fn sheet_pictures(&self, sheet: &str) -> Result<Value> {
        if self.format().is_word() {
            return Err(invalid("expected workbook"));
        }
        let ns = Names::new(self.is_strict());
        let mut zip = ZipArchive::new(Cursor::new(self.bytes()))?;
        let path = sheets(&mut zip)?
            .remove(sheet)
            .ok_or_else(|| invalid("unknown worksheet"))?;
        let xml = package::xml(&mut zip, &path, 128 << 20)?;
        let doc = Document::parse(&xml)?;
        let links = rel_xml(&mut zip, &rel_path(&path))?;
        let Some((part, data)) = existing_drawing(&mut zip, doc.root_element(), &ns, &links)?
        else {
            return Ok(json!([]));
        };
        let shapes = Document::parse(&data)?;
        let relations = rel_xml(&mut zip, &rel_path(&part))?;
        let rels = Document::parse(&relations)?;
        let mut result = Vec::new();
        for n in shapes.root_element().children().filter(Node::is_element) {
            if let Some(pic) = read(n, rels.root_element(), &ns)
                && zip.index_for_name(&pic.file).is_some()
            {
                result.push(pic.details);
                if result.len() == MAX_PICTURES {
                    break;
                }
            }
        }
        Ok(Value::Array(result))
    }

    pub fn edit_sheet_picture(&mut self, sheet: &str, edit: &PictureEdit) -> Result<Value> {
        if self.is_read_only() || self.format().is_word() {
            return Err(invalid("expected editable workbook"));
        }
        let bytes = self.snapshot();
        let mut zip = ZipArchive::new(Cursor::new(bytes.as_ref()))?;
        let ns = Names::new(self.is_strict());
        let mut changes = Changes::default();
        let mut manifest = package::xml(&mut zip, MANIFEST, 4 << 20)?;
        let (part, mut xml) = drawing(&mut zip, sheet, &ns, &mut changes, &mut manifest)?;
        let rels = rel_path(&part);
        let mut links = rel_xml(&mut zip, &rels)?;
        let doc = Document::parse(&xml)?;
        let root = doc.root_element();
        if !root.has_tag_name((ns.xdr.as_str(), "wsDr")) {
            return Err(invalid("invalid worksheet drawing"));
        }
        let mut ids = HashSet::new();
        for n in root.descendants().filter(|n| n.has_tag_name("cNvPr")) {
            let id = n
                .attribute("id")
                .and_then(|s| s.parse::<u32>().ok())
                .ok_or_else(|| invalid("invalid drawing id"))?;
            if !ids.insert(id) {
                return Err(invalid("duplicate drawing id"));
            }
        }
        let id = match edit {
            PictureEdit::Insert {
                png,
                at,
                width_px,
                height_px,
                alt,
            } => {
                if root.descendants().filter(|n| n.has_tag_name("pic")).count() >= MAX_PICTURES {
                    return Err(invalid("worksheet picture limit"));
                }
                let pos = Address::parse(at)?;
                let id = ids
                    .into_iter()
                    .max()
                    .unwrap_or(0)
                    .checked_add(1)
                    .ok_or_else(|| invalid("shape id limit"))?;
                let data = Budget::default().decode(png, *width_px, *height_px)?;
                let rid = image_part(&mut zip, &mut manifest, &ns, &mut links, &mut changes, data)?;
                let tag = picture_xml(&ns, pos, id, &rid, *width_px, *height_px, alt)?;
                append(&mut xml, &tag)?;
                id
            }
            PictureEdit::Update { id, .. } | PictureEdit::Delete { id } => {
                let rel = Document::parse(&links)?;
                let item = root
                    .children()
                    .filter(Node::is_element)
                    .filter_map(|node| read(node, rel.root_element(), &ns))
                    .find(|pic| pic.id == *id)
                    .ok_or_else(|| invalid("unknown or unsupported worksheet picture"))?;
                if let PictureEdit::Update {
                    png,
                    width_px,
                    height_px,
                    ..
                } = edit
                {
                    let rid = if let Some(source) = png {
                        let data = Budget::default().decode(source, *width_px, *height_px)?;
                        // Allocate first so the old name is never reused while it is still live.
                        let new_id = image_part(
                            &mut zip,
                            &mut manifest,
                            &ns,
                            &mut links,
                            &mut changes,
                            data,
                        )?;
                        item.detach(&mut zip, &ns, &mut manifest, &mut links, &mut changes)?;
                        Some(new_id)
                    } else {
                        None
                    };
                    xml = item.update(&ns, edit, rid)?;
                } else {
                    if item.anchor.children().filter(Node::is_element).any(|n| {
                        !matches!(
                            n.tag_name().name(),
                            "pic" | "from" | "to" | "ext" | "clientData"
                        )
                    }) {
                        return Err(invalid("unsupported compound picture"));
                    }
                    item.detach(&mut zip, &ns, &mut manifest, &mut links, &mut changes)?;
                    item.remove_unused_urls(&ns, &mut links)?;
                    let span = item.anchor.range();
                    xml.replace_range(span, "");
                }
                *id
            }
        };
        changes.parts.insert(part, xml);
        changes.parts.insert(rels, links);
        changes.parts.insert(MANIFEST.into(), manifest);
        let data = changes.finish(&mut zip)?;
        let model = Model::load(self.format, self.strict, data.clone())?;
        self.commit(model, data)?;
        Ok(json!({"id":id,"sheet":sheet}))
    }
}
