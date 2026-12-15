//! Numeric style IDs are workbook-local. Keep the exact IDs when the style
//! table matches, otherwise import the supported, validated formatting subset.
use super::*;
use crate::{excel, recovery::digest};
use serde::Serialize;
use std::collections::{BTreeMap, BTreeSet};

const STYLES: &str = "xl/styles.xml";
#[derive(Debug, Clone, Copy, PartialEq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Mode {
    Values,
    Source,
    Formats,
}

#[derive(Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Clip {
    pub values: Vec<Vec<excel::Value>>,
    pub formatting: Option<Formatting>,
}
#[derive(Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Formatting {
    pub digest: String,
    pub ids: Vec<Vec<usize>>,
    pub palette: BTreeMap<String, CellFormat>,
}

impl Clip {
    pub fn from_tsv(text: &str) -> Result<Self> {
        if text.len() > 4 << 20 {
            return Err(invalid("TSV exceeds 4 MiB"));
        }
        let text = text.replace("\r\n", "\n").replace('\r', "\n");
        let mut count = 0;
        let mut values = Vec::new();
        for line in text.strip_suffix('\n').unwrap_or(&text).split('\n') {
            let mut cells = Vec::new();
            for s in line.split('\t') {
                count += 1;
                if count > 100_000 {
                    return Err(invalid("TSV exceeds 100000 cells"));
                }
                cells.push(if s.is_empty() {
                    excel::Value::Clear
                } else {
                    excel::Value::Text(s.to_owned())
                });
            }
            values.push(cells);
        }
        let clip = Clip {
            values,
            formatting: None,
        };
        clip.validate()?;
        Ok(clip)
    }
    pub(crate) fn validate(&self) -> Result<(usize, usize)> {
        let rows = self.values.len();
        let cols = self.values.first().map_or(0, Vec::len);
        if cols == 0
            || rows.saturating_mul(cols) > 100_000
            || self.values.iter().any(|r| r.len() != cols)
        {
            return Err(invalid(
                "clipboard must be a rectangle of 1 to 100000 cells",
            ));
        }
        if self
            .values
            .iter()
            .flatten()
            .any(|v| matches!(v, excel::Value::Formula { .. }))
        {
            return Err(invalid("use explicit Excel edits for formulas"));
        }
        Ok((rows, cols))
    }
}

fn indexed<'a>(node: Node<'a, 'a>, key: &str) -> Result<usize> {
    node.attribute(key)
        .unwrap_or("0")
        .parse()
        .map_err(|_| invalid("invalid style index"))
}
fn rgb_attr(node: Node<'_, '_>) -> Option<String> {
    let s = node.attribute("rgb")?;
    let rgb = if s.len() == 8 { s.get(2..)? } else { s };
    (rgb.len() == 6 && rgb.bytes().all(|b| b.is_ascii_hexdigit())).then(|| rgb.to_owned())
}
fn flag(n: Node<'_, '_>, key: &str) -> bool {
    child(n, key).is_some_and(|c| !matches!(c.attribute("val"), Some("false" | "0" | "none")))
}
fn entries<'a>(root: Node<'a, 'a>, group: &str, name: &str) -> Result<Vec<Node<'a, 'a>>> {
    Ok(require(root, group)?
        .children()
        .filter(|n| n.has_tag_name(name))
        .collect())
}
fn palette(styles: &str, ids: &[Vec<usize>]) -> Result<BTreeMap<String, CellFormat>> {
    let doc = Document::parse(styles)?;
    let root = root(&doc)?;
    let xfs = entries(root, "cellXfs", "xf")?;
    let fonts = entries(root, "fonts", "font")?;
    let fills = entries(root, "fills", "fill")?;
    let borders = entries(root, "borders", "border")?;
    let mut palette = BTreeMap::new();
    for id in ids.iter().flatten().copied().collect::<BTreeSet<_>>() {
        let xf = *xfs.get(id).ok_or_else(|| invalid("missing cell style"))?;
        let font = *fonts
            .get(indexed(xf, "fontId")?)
            .ok_or_else(|| invalid("missing cell font"))?;
        let fill = fills
            .get(indexed(xf, "fillId")?)
            .and_then(|f| child(*f, "patternFill"))
            .filter(|f| f.attribute("patternType") == Some("solid"))
            .and_then(|f| child(f, "fgColor"))
            .and_then(rgb_attr);
        let border = borders.get(indexed(xf, "borderId")?).and_then(|n| {
            let side = |key: &str| {
                child(*n, key)
                    .filter(|c| c.attribute("style") == Some("thin"))
                    .and_then(|c| child(c, "color"))
                    .and_then(rgb_attr)
            };
            let first = side("left")?;
            ["top", "right", "bottom"]
                .iter()
                .all(|s| side(s).as_ref() == Some(&first))
                .then_some(first)
        });
        let alignment = child(xf, "alignment");
        let attr = |name: &str| alignment.and_then(|n| n.attribute(name));
        let number = indexed(xf, "numFmtId")?;
        palette.insert(
            id.to_string(),
            CellFormat {
                bold: flag(font, "b"),
                italic: flag(font, "i"),
                underline: flag(font, "u"),
                strike: flag(font, "strike"),
                family: child(font, "name")
                    .and_then(|n| n.attribute("val"))
                    .map(str::to_owned),
                points: child(font, "sz").and_then(|n| n.attribute("val")?.parse().ok()),
                color: child(font, "color").and_then(rgb_attr),
                fill,
                border,
                horizontal: attr("horizontal").map(str::to_owned),
                vertical: attr("vertical").map(str::to_owned),
                wrap: matches!(attr("wrapText"), Some("1" | "true")),
                rotation: attr("textRotation")
                    .and_then(|v| v.parse::<i16>().ok())
                    .filter(|v| (0..=180).contains(v))
                    .map(|r| if r > 90 { 90 - r } else { r }),
                number_format: if number < 164 { number as u8 } else { 0 },
            },
        );
    }
    Ok(palette)
}

pub fn copy(
    book: &formualizer::Workbook,
    bytes: &[u8],
    sheet: &str,
    at: &str,
    rows: usize,
    cols: usize,
) -> Result<Clip> {
    if rows == 0 || cols == 0 || rows.saturating_mul(cols) > 100_000 {
        return Err(invalid("invalid clipboard dimensions"));
    }
    let start = Address::parse(at)?;
    let rect = Rect(start, start.offset(rows - 1, cols - 1)?);
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    let path = sheets(&mut zip)?
        .remove(sheet)
        .ok_or_else(|| invalid("worksheet not found"))?;
    let xml = package::xml(&mut zip, &path, 32 << 20)?;
    let doc = Document::parse(&xml)?;
    let mut ids = vec![vec![0; cols]; rows];
    for cell in cells(root(&doc)?)? {
        let a = address(cell)?;
        if rect.contains(a) {
            ids[(a.row - start.row) as usize][(a.column - start.column) as usize] =
                indexed(cell, "s")?;
        }
    }
    let formatting = if zip.index_for_name(STYLES).is_some() {
        let styles = package::xml(&mut zip, STYLES, 16 << 20)?;
        Some(Formatting {
            digest: digest(styles.as_bytes()),
            palette: palette(&styles, &ids)?,
            ids,
        })
    } else {
        None
    };
    let mut values = Vec::with_capacity(rows);
    let mut size = 0;
    for r in 0..rows {
        let mut row = Vec::with_capacity(cols);
        for c in 0..cols {
            let a = start.offset(r, c)?;
            let value = book
                .get_value(sheet, a.row, a.column)
                .map(excel::cell_value)
                .unwrap_or(Value::Null);
            if value.is_object() || value.is_array() {
                return Err(invalid(
                    "copy requires scalar values without calculation errors",
                ));
            }
            size += value.as_str().map_or(8, str::len);
            if size > 16 << 20 {
                return Err(invalid("clipboard exceeds 16 MiB"));
            }
            row.push(serde_json::from_value(value)?);
        }
        values.push(row);
    }
    Ok(Clip { values, formatting })
}

pub(crate) fn apply(
    bytes: &[u8],
    sheet: &str,
    at: &str,
    rows: usize,
    cols: usize,
    format: &Formatting,
) -> Result<Vec<u8>> {
    if format.ids.len() != rows || format.ids.iter().any(|r| r.len() != cols) {
        return Err(invalid("clipboard style dimensions do not match"));
    }
    let start = Address::parse(at)?;
    let rect = Rect(start, start.offset(rows - 1, cols - 1)?);
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    let path = sheets(&mut zip)?
        .remove(sheet)
        .ok_or_else(|| invalid("worksheet not found"))?;
    let xml = package::xml(&mut zip, &path, 32 << 20)?;
    let doc = Document::parse(&xml)?;
    let sheet_root = root(&doc)?;
    if child(sheet_root, "sheetProtection").is_some() {
        return Err(invalid("protected worksheet"));
    }
    let mut styles = package::xml(&mut zip, STYLES, 16 << 20)?;
    let mut changes = HashMap::new();
    let mut mapping = HashMap::new();
    let used = format
        .ids
        .iter()
        .flatten()
        .copied()
        .collect::<BTreeSet<_>>();
    if digest(styles.as_bytes()) == format.digest {
        let doc = Document::parse(&styles)?;
        let count = entries(root(&doc)?, "cellXfs", "xf")?.len();
        for id in used {
            if id >= count {
                return Err(invalid("unknown clipboard style"));
            }
            mapping.insert(id, id);
        }
    } else {
        if used.len() > 128 {
            return Err(invalid("too many distinct styles for import"));
        }
        for id in used {
            let cell_format = format
                .palette
                .get(&id.to_string())
                .ok_or_else(|| invalid("missing clipboard style"))?;
            let (new, target) = styles::define(&styles, cell_format)?;
            styles = new;
            mapping.insert(id, target);
        }
        changes.insert(STYLES.to_owned(), styles);
    }
    let sheet = styles::set(&xml, sheet_root, rect, |a| {
        let id = format.ids[(a.row - start.row) as usize][(a.column - start.column) as usize];
        mapping[&id]
    })?;
    changes.insert(path, sheet);
    package::patch(bytes, changes)
}
