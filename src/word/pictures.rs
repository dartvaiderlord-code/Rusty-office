//! Insert DrawingML inline PNGs directly into the original Transitional DOCX.
//! A batch uses coordinates from one snapshot and commits once.
use crate::{Format, Model, Result, Session, invalid, namespaces, package};
use base64::{Engine as _, engine::general_purpose::STANDARD};
use roxmltree::{Document, Node};
use serde::Deserialize;
use std::collections::{BTreeMap, HashMap, HashSet};
use std::io::Cursor;
use std::sync::Arc;

const MAIN: &str = "word/document.xml";
const RELS: &str = "word/_rels/document.xml.rels";
const TYPES: &str = "[Content_Types].xml";
const PR: &str = "http://schemas.openxmlformats.org/package/2006/relationships";
const CT: &str = "http://schemas.openxmlformats.org/package/2006/content-types";
const W: &str = namespaces::WORD.1;
const R: &str = namespaces::R_NORMAL;
const WP: &str = "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing";
const A: &str = "http://schemas.openxmlformats.org/drawingml/2006/main";
const PIC: &str = "http://schemas.openxmlformats.org/drawingml/2006/picture";

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Picture {
    pub paragraph: usize,
    /// Number of direct Word runs before the picture in the original XML.
    pub run: usize,
    pub png: String,
    pub width_px: u32,
    pub height_px: u32,
}

impl Session {
    pub fn insert_pictures(&mut self, pictures: &[Picture]) -> Result<()> {
        if self.format() != Format::Docx || self.is_read_only() || self.is_strict() {
            return Err(invalid("pictures require an editable Transitional DOCX"));
        }
        if !(1..=256).contains(&pictures.len()) {
            return Err(invalid("expected 1 to 256 pictures"));
        }
        let bytes: Arc<[u8]> = insert(self.bytes(), pictures)?.into();
        let model = Model::load(Format::Docx, false, bytes.clone())?;
        self.commit(model, bytes)
    }
}

#[derive(Default)]
pub(crate) struct Budget {
    bytes: usize,
    pixels: u64,
}

impl Budget {
    pub(crate) fn decode(&mut self, png: &str, width_px: u32, height_px: u32) -> Result<Vec<u8>> {
        if !(1..=4096).contains(&width_px)
            || !(1..=4096).contains(&height_px)
            || png.len() > (8usize << 20).div_ceil(3) * 4
        {
            return Err(invalid("invalid picture dimensions or PNG size"));
        }
        let bytes = STANDARD
            .decode(png)
            .map_err(|_| invalid("expected Base64 PNG data"))?;
        self.bytes += bytes.len();
        if bytes.len() > 8 << 20
            || self.bytes > 32 << 20
            || !bytes.ends_with(b"\0\0\0\0IEND\xae\x42\x60\x82")
        {
            return Err(invalid("invalid PNG or picture byte limit exceeded"));
        }
        let mut reader = png::Decoder::new(Cursor::new(&bytes))
            .read_info()
            .map_err(|_| invalid("invalid PNG header"))?;
        let info = reader.info();
        let pixels = u64::from(info.width) * u64::from(info.height);
        if info.width > 4096
            || info.height > 4096
            || info.animation_control.is_some()
            || pixels > 8_000_000
            || self.pixels + pixels > 20_000_000
        {
            return Err(invalid("expected a static PNG within the pixel limit"));
        }
        self.pixels += pixels;
        let size = reader
            .output_buffer_size()
            .filter(|n| *n <= 64_000_000)
            .ok_or_else(|| invalid("PNG decoder output too large"))?;
        reader
            .next_frame(&mut vec![0; size])
            .map_err(|_| invalid("invalid PNG pixels"))?;
        reader.finish().map_err(|_| invalid("invalid PNG stream"))?;
        Ok(bytes)
    }
}

fn drawing(p: &Picture, id: u32) -> String {
    // At 96 dpi one logical pixel equals 9,525 English Metric Units.
    let cx = p.width_px * 9525;
    let cy = p.height_px * 9525;
    format!(
        r#"<w:r xmlns:w="{W}"><w:drawing><wp:inline xmlns:wp="{WP}" xmlns:a="{A}" xmlns:pic="{PIC}" xmlns:r="{R}"><wp:extent cx="{cx}" cy="{cy}"/><wp:docPr id="{id}" name="Picture {id}"/><wp:cNvGraphicFramePr><a:graphicFrameLocks noChangeAspect="1"/></wp:cNvGraphicFramePr><a:graphic><a:graphicData uri="{PIC}"><pic:pic><pic:nvPicPr><pic:cNvPr id="{id}" name="rusty{id}.png"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed="rIdRusty{id}"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x="0" y="0"/><a:ext cx="{cx}" cy="{cy}"/></a:xfrm><a:prstGeom prst="rect"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r>"#
    )
}

// Expand an empty element without changing its original prefix or attributes.
fn append(xml: &mut String, range: std::ops::Range<usize>, value: &str) -> Result<()> {
    let source = &xml[range.clone()];
    if source.ends_with("/>") {
        let name = source[1..]
            .split(|c: char| c.is_ascii_whitespace() || c == '/')
            .next()
            .unwrap();
        let end = format!(">{value}</{name}>");
        xml.replace_range(range.end - 2..range.end, &end);
    } else {
        let offset = source
            .rfind("</")
            .ok_or_else(|| invalid("missing XML end tag"))?;
        xml.insert_str(range.start + offset, value);
    }
    Ok(())
}

fn write_paragraph(xml: &str, p: Node<'_, '_>, entries: &[(usize, String)]) -> Result<String> {
    let source = &xml[p.range()];
    let mut result = String::new();
    if source.ends_with("/>") {
        let all: String = entries
            .iter()
            .map(|(_, drawing)| drawing.as_str())
            .collect();
        result.push_str(source);
        append(&mut result, 0..source.len(), &all)?;
        return Ok(result);
    }
    let end = source
        .rfind("</")
        .ok_or_else(|| invalid("missing paragraph end tag"))?;
    let origin = p.range().start;
    let first = p
        .children()
        .find(|c| c.is_element() && !c.has_tag_name((W, "pPr")))
        .map_or(end, |c| c.range().start - origin);
    let mut offsets = vec![first];
    offsets.extend(
        p.children()
            .filter(|n| n.has_tag_name((W, "r")))
            .map(|r| r.range().end - origin),
    );
    let mut cursor = 0;
    for (run, drawing) in entries {
        let at = offsets.get(*run).copied().unwrap_or(end);
        result.push_str(&source[cursor..at]);
        result.push_str(drawing);
        cursor = at;
    }
    result.push_str(&source[cursor..]);
    Ok(result)
}

fn insert(bytes: &[u8], pictures: &[Picture]) -> Result<Vec<u8>> {
    let mut zip = zip::ZipArchive::new(Cursor::new(bytes))?;
    let root = package::xml(&mut zip, "_rels/.rels", 4 << 20)?;
    if !Document::parse(&root)?.root_element().children().any(|n| {
        n.has_tag_name((PR, "Relationship"))
            && n.attribute("Type") == Some("http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument")
            && n.attribute("Target").is_some_and(|s| s.trim_start_matches('/') == MAIN)
    }) {
        return Err(invalid("expected a standard Word main part"));
    }

    let xml = package::xml(&mut zip, MAIN, 32 << 20)?;
    let doc = Document::parse(&xml)?;
    let body = doc
        .root_element()
        .children()
        .find(|n| n.has_tag_name((W, "body")))
        .ok_or_else(|| invalid("missing Word body"))?;
    let has_rels = zip.index_for_name(RELS).is_some();
    let mut rels = if has_rels {
        package::xml(&mut zip, RELS, 4 << 20)?
    } else {
        format!(r#"<Relationships xmlns="{PR}"/>"#)
    };
    let mut types = package::xml(&mut zip, TYPES, 4 << 20)?;
    let links = Document::parse(&rels)?;
    let mime = Document::parse(&types)?;
    if !links.root_element().has_tag_name((PR, "Relationships"))
        || !mime.root_element().has_tag_name((CT, "Types"))
    {
        return Err(invalid("invalid DOCX metadata"));
    }
    let mut used = HashSet::new();
    for i in 0..zip.len() {
        used.insert(zip.by_index_raw(i)?.name()?.to_ascii_lowercase());
    }
    for node in mime.root_element().children() {
        if let Some(part) = node.attribute("PartName") {
            used.insert(part.trim_start_matches('/').to_ascii_lowercase());
        }
    }
    let ids: HashSet<_> = links
        .root_element()
        .children()
        .filter_map(|n| n.attribute("Id"))
        .collect();
    let drawings: HashSet<u32> = doc
        .descendants()
        .filter(|n| n.has_tag_name((WP, "docPr")))
        .filter_map(|n| n.attribute("id")?.parse().ok())
        .collect();

    let mut budget = Budget::default();
    let mut parts = Vec::new();
    let mut groups = BTreeMap::<usize, Vec<(usize, String)>>::new();
    let mut relationships = String::new();
    let mut overrides = String::new();
    let mut id = 0u32;
    for p in pictures {
        let data = budget.decode(&p.png, p.width_px, p.height_px)?;
        loop {
            id += 1;
            if !drawings.contains(&id)
                && !ids.contains(format!("rIdRusty{id}").as_str())
                && !used.contains(&format!("word/media/rusty{id}.png"))
            {
                break;
            }
        }
        parts.push((format!("word/media/rusty{id}.png"), data));
        relationships.push_str(&format!(r#"<Relationship xmlns="{PR}" Id="rIdRusty{id}" Type="{R}/image" Target="media/rusty{id}.png"/>"#));
        overrides.push_str(&format!(r#"<Override xmlns="{CT}" PartName="/word/media/rusty{id}.png" ContentType="image/png"/>"#));
        groups
            .entry(p.paragraph)
            .or_default()
            .push((p.run, drawing(p, id)));
    }
    let rel_span = links.root_element().range();
    let ct_span = mime.root_element().range();
    append(&mut rels, rel_span, &relationships)?;
    append(&mut types, ct_span, &overrides)?;
    let mut result = String::with_capacity(xml.len());
    let mut cursor = 0;
    let mut index = 0;
    for block in body.children().filter(Node::is_element) {
        if groups.is_empty() {
            break;
        }
        if block.has_tag_name((W, "p")) {
            if let Some(mut entries) = groups.remove(&index) {
                entries.sort_by_key(|e| e.0);
                result.push_str(&xml[cursor..block.range().start]);
                result.push_str(&write_paragraph(&xml, block, &entries)?);
                cursor = block.range().end;
            }
            index += 1;
        } else if !block.has_tag_name((W, "tbl"))
            && block.descendants().any(|n| n.has_tag_name((W, "p")))
        {
            return Err(invalid("ambiguous Word paragraph indices"));
        }
    }
    if !groups.is_empty() {
        return Err(invalid("unknown Word picture paragraph"));
    }
    result.push_str(&xml[cursor..]);
    if result.len() > 32 << 20 || rels.len() > 4 << 20 || types.len() > 4 << 20 {
        return Err(invalid("picture batch exceeds XML part limits"));
    }
    for content in [&result, &rels, &types] {
        Document::parse(content)?;
    }
    let mut changes = HashMap::from([(MAIN.into(), result), (TYPES.into(), types)]);
    if has_rels {
        changes.insert(RELS.into(), rels);
    } else {
        parts.push((RELS.into(), rels.into_bytes()));
    }
    package::patch_with_parts(
        bytes,
        changes,
        parts
            .iter()
            .map(|(name, data)| (name.as_str(), data.as_slice())),
    )
}
