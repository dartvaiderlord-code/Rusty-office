//! Numeric style IDs are workbook-local. Keep the exact IDs when the style
//! table matches, otherwise import the supported, validated formatting subset.
mod fill;
pub(in crate::excel) mod references;
pub use fill::Direction;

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
    /// Copy constants and rebase formulas, using the destination styles.
    Formulas,
    /// Copy constants and rebase formulas, including the source styles.
    All,
    /// Preserve references verbatim on cut/paste.
    Move,
}

#[derive(Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Fill {
    pub rows: usize,
    pub columns: usize,
    /// Only fill-handle gestures extrapolate. Paste and Ctrl+D/R repeat.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub direction: Option<Direction>,
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub copy: bool,
}

#[derive(Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Clip {
    pub values: Vec<Vec<excel::Value>>,
    pub formatting: Option<Formatting>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub origin: Option<String>,
    /// A1 addresses in the source workbook. Null marks a formula that cannot
    /// safely be detached from a group (e.g. a legacy array).
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub formulas: BTreeMap<String, Option<String>>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub fill: Option<Fill>,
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
            origin: None,
            formulas: BTreeMap::new(),
            fill: None,
        };
        clip.validate()?;
        Ok(clip)
    }
    fn validate(&self) -> Result<(usize, usize)> {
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

    /// Build the complete rectangle before touching the destination. This
    /// keeps overlapping pastes and a multi-cell fill in a single undo unit.
    pub(crate) fn prepare(&mut self, at: &str, mode: Mode) -> Result<(usize, usize)> {
        let (height, width) = self.validate()?;
        let (rows, cols) = match &self.fill {
            Some(f) => (f.rows, f.columns),
            None => (height, width),
        };
        if rows == 0 || cols == 0 || rows.saturating_mul(cols) > 100_000 {
            return Err(invalid("invalid fill dimensions"));
        }
        let destination = Address::parse(at)?;
        destination.offset(rows - 1, cols - 1)?;
        let drag = self.fill.as_ref().and_then(|f| f.direction);
        if drag.is_some() && !matches!(mode, Mode::All | Mode::Formulas) {
            return Err(invalid("directional fill requires formulas or all"));
        }
        let formulas =
            matches!(mode, Mode::All | Mode::Formulas | Mode::Move) && !self.formulas.is_empty();
        if !formulas && self.fill.is_none() {
            return Ok((rows, cols));
        }
        let mut expressions = HashMap::new();
        let mut pattern = fill::Pattern::default();
        if formulas || drag.is_some() {
            let start = Address::parse(
                self.origin
                    .as_deref()
                    .ok_or_else(|| invalid("missing clipboard origin"))?,
            )?;
            let source = Rect(start, start.offset(height - 1, width - 1)?);
            for (key, expression) in &self.formulas {
                let cell = Address::parse(key)?;
                if !source.contains(cell) || cell.a1() != *key {
                    return Err(invalid("invalid formula address in clipboard"));
                }
                let expr = expression
                    .as_deref()
                    .ok_or_else(|| invalid("use values only for grouped formulas"))?;
                if expr.len() > 8192 * 4 + 1 {
                    return Err(invalid("oversized clipboard formula"));
                }
                let offset = (
                    (cell.row - start.row) as usize,
                    (cell.column - start.column) as usize,
                );
                expressions.insert(offset, (cell, expr));
            }
            if let Some(direction) = drag {
                let target = Rect(destination, destination.offset(rows - 1, cols - 1)?);
                pattern = fill::Pattern::new(self, direction, source, target, &expressions)?;
            }
        }
        if mode != Mode::Formats {
            let mut size = 0;
            let mut output = Vec::with_capacity(rows);
            for r in 0..rows {
                let mut row = Vec::with_capacity(cols);
                for c in 0..cols {
                    let pos = pattern.source(r, c, height, width);
                    let value = if let Some(&(cell, expr)) = expressions.get(&pos) {
                        let formula = if mode == Mode::Move {
                            expr.to_owned()
                        } else {
                            references::translate(expr, cell, destination.offset(r, c)?)?
                        };
                        excel::Value::Formula { formula }
                    } else if let Some(n) = pattern.number(r, c) {
                        if !n.is_finite() {
                            return Err(invalid("numeric fill overflow"));
                        }
                        excel::Value::Number(n)
                    } else {
                        self.values[pos.0][pos.1].clone()
                    };
                    size += match &value {
                        excel::Value::Formula { formula } => formula.len(),
                        excel::Value::Text(text) => text.len(),
                        _ => 8,
                    };
                    if size > 16 << 20 {
                        return Err(invalid("expanded clipboard exceeds 16 MiB"));
                    }
                    row.push(value);
                }
                output.push(row);
            }
            self.values = output;
        }
        if self.fill.is_some()
            && !matches!(mode, Mode::Values | Mode::Formulas)
            && let Some(format) = &mut self.formatting
        {
            if format.ids.len() != height || format.ids.iter().any(|r| r.len() != width) {
                return Err(invalid("clipboard style dimensions do not match"));
            }
            format.ids = (0..rows)
                .map(|r| {
                    (0..cols)
                        .map(|c| {
                            let (y, x) = pattern.source(r, c, height, width);
                            format.ids[y][x]
                        })
                        .collect()
                })
                .collect();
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
    let formats: HashMap<_, _> = child(root, "numFmts")
        .into_iter()
        .flat_map(|group| group.children())
        .filter(|n| n.has_tag_name("numFmt"))
        .filter_map(|n| {
            Some((
                n.attribute("numFmtId")?.parse::<usize>().ok()?,
                n.attribute("formatCode")?,
            ))
        })
        .collect();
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
                edges: if border.is_some()
                    && borders.get(indexed(xf, "borderId")?).is_some_and(|b| {
                        !b.has_attribute("diagonalUp") && !b.has_attribute("diagonalDown")
                    }) {
                    BTreeMap::new()
                } else {
                    borders
                        .get(indexed(xf, "borderId")?)
                        .map_or_else(BTreeMap::new, |b| table_style::borders::extract(*b))
                },
                border,
                horizontal: attr("horizontal").map(str::to_owned),
                vertical: attr("vertical").map(str::to_owned),
                wrap: matches!(attr("wrapText"), Some("1" | "true")),
                rotation: attr("textRotation")
                    .and_then(|v| v.parse::<i16>().ok())
                    .filter(|v| (0..=180).contains(v))
                    .map(|r| if r > 90 { 90 - r } else { r }),
                number_format: if number < 164 { number as u8 } else { 0 },
                number_format_code: formats.get(&number).map(|s| (*s).to_owned()),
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
    let mut formulas = BTreeMap::new();
    let mut size = 0;
    for cell in cells(root(&doc)?)? {
        let a = address(cell)?;
        if rect.contains(a) {
            ids[(a.row - start.row) as usize][(a.column - start.column) as usize] =
                indexed(cell, "s")?;
            if let Some(f) = child(cell, "f") {
                // Prefer the original expression, including whitespace, anchors
                // and function prefixes. Shared followers store no text.
                let expression = match f.attribute("t") {
                    None | Some("normal") => f.text().map(str::to_owned),
                    Some("shared") => book
                        .get_formula(sheet, a.row, a.column)
                        .map(|formula| formula.to_string()),
                    _ => None,
                };
                size += expression.as_ref().map_or(0, String::len);
                if size > 16 << 20 {
                    return Err(invalid("clipboard exceeds 16 MiB"));
                }
                formulas.insert(a.a1(), expression);
            }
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
    Ok(Clip {
        values,
        formatting,
        origin: Some(start.a1()),
        formulas,
        fill: None,
    })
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
