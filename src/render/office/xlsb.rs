//! Guard against a successful conversion that silently omits XLSB worksheets.
//! Only the workbook directory in the temporary input can be normalized.
//! Never change sheet records or synthesize missing spreadsheet content.
use crate::{Result, invalid, package};
use formualizer::{LiteralValue, Workbook};
use std::collections::{HashMap, HashSet};
use std::io::{Cursor, Read, Write};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

const BOOK: &str = "xl/workbook.bin";
const BUNDLE: u32 = 0x9c;
const STRING: u32 = 0x13;
const CELL_STRING: u32 = 7;

fn malformed() -> crate::Error {
    invalid("invalid or unsupported XLSB record")
}

fn integer(bytes: &[u8]) -> Result<u32> {
    let v = bytes.first_chunk::<4>().ok_or_else(malformed)?;
    Ok(u32::from_le_bytes(*v))
}

fn wide(bytes: &[u8]) -> Result<(String, &[u8])> {
    let count = integer(bytes)?;
    if count > 32767 {
        return Err(malformed());
    }
    let end = 4 + 2 * count as usize;
    let data = bytes.get(4..end).ok_or_else(malformed)?;
    let units: Vec<_> = data
        .as_chunks::<2>()
        .0
        .iter()
        .copied()
        .map(u16::from_le_bytes)
        .collect();
    Ok((
        String::from_utf16(&units).map_err(|_| malformed())?,
        &bytes[end..],
    ))
}

fn variable(input: &mut &[u8], limit: usize) -> Result<u32> {
    let mut value = 0;
    for i in 0..limit {
        let (&first, tail) = input.split_first().ok_or_else(malformed)?;
        *input = tail;
        value |= u32::from(first & 127) << (7 * i);
        if first < 128 {
            return Ok(value);
        }
    }
    Err(malformed())
}

fn record<'a>(input: &mut &'a [u8]) -> Result<(u32, &'a [u8])> {
    let kind = variable(input, 2)?;
    let size = variable(input, 4)? as usize;
    let (body, rest) = input.split_at_checked(size).ok_or_else(malformed)?;
    *input = rest;
    Ok((kind, body))
}

fn binary(zip: &mut package::Archive<'_>, name: &str, max: u64) -> Result<Vec<u8>> {
    let mut data = Vec::new();
    zip.by_name(name)?.take(max + 1).read_to_end(&mut data)?;
    if data.len() as u64 > max {
        return Err(invalid("XLSB part exceeds verification limit"));
    }
    Ok(data)
}

// BrtBundleSh in Excel 2007 Beta 2 has an additional zero DWORD before
// iTabID. Reading it as a final-spec record corrupts both the ID and RelID.
// Normalize only when both counted strings and the complete payload agree.
fn bundle(data: &[u8]) -> Result<(bool, String, String)> {
    let beta = integer(data.get(4..).ok_or_else(malformed)?)? == 0;
    let start = if beta { 8 } else { 4 };
    if integer(&data[start..])? == 0 {
        return Err(malformed());
    }
    let (id, rest) = wide(&data[start + 4..])?;
    let (name, rest) = wide(rest)?;
    if !rest.is_empty() || id.is_empty() || name.is_empty() || name.encode_utf16().count() > 31 {
        return Err(malformed());
    }
    Ok((beta, id, name))
}

fn replace_directory(mut zip: package::Archive<'_>, book: &[u8]) -> Result<Vec<u8>> {
    let mut out = ZipWriter::new(Cursor::new(Vec::new()));
    for index in 0..zip.len() {
        let part = zip.by_index_raw(index)?;
        if part.name()?.as_ref() == BOOK {
            out.start_file(BOOK, SimpleFileOptions::default())?;
            out.write_all(book)?;
        } else {
            out.raw_copy_file(part)?;
        }
    }
    let bytes = out.finish()?.into_inner();
    package::check_size(bytes.len())?;
    Ok(bytes)
}

pub(super) struct Source {
    pub normalized: Option<Vec<u8>>,
    sheets: Vec<(String, String)>,
    strings: Vec<String>,
}

impl Source {
    pub fn read(bytes: &[u8]) -> Result<Self> {
        let mut zip = ZipArchive::new(Cursor::new(bytes))?;
        let rels = package::xml(&mut zip, "xl/_rels/workbook.bin.rels", 4 << 20)?;
        let links = roxmltree::Document::parse(&rels)?;
        let mut targets = HashMap::new();
        let mut strings = Vec::new();
        let mut has_strings = false;
        for link in links
            .root_element()
            .children()
            .filter(|n| n.has_tag_name("Relationship"))
        {
            let kind = link.attribute("Type").unwrap_or("");
            let path = link.attribute("Target").ok_or_else(malformed)?;
            let path = path
                .strip_prefix('/')
                .map_or_else(|| format!("xl/{path}"), str::to_owned);
            if kind.ends_with("/worksheet") {
                let id = link.attribute("Id").ok_or_else(malformed)?;
                if targets.insert(id, path).is_some() {
                    return Err(malformed());
                }
            } else if kind.ends_with("/sharedStrings") {
                if has_strings {
                    return Err(invalid("duplicate XLSB shared string table"));
                }
                has_strings = true;
                let data = binary(&mut zip, &path, 32 << 20)?;
                let mut input = data.as_slice();
                while !input.is_empty() {
                    let (kind, body) = record(&mut input)?;
                    if kind == STRING {
                        if strings.len() == 1_000_000 {
                            return Err(invalid("XLSB string table exceeds verification limit"));
                        }
                        strings.push(wide(body.get(1..).ok_or_else(malformed)?)?.0);
                    }
                }
            }
        }
        let book = binary(&mut zip, BOOK, 8 << 20)?;
        let mut input = book.as_slice();
        let mut updated = Vec::new();
        let mut sheets = Vec::new();
        let mut names = HashSet::new();
        let mut changed = false;
        while !input.is_empty() {
            let old = input;
            let (kind, data) = record(&mut input)?;
            if kind == BUNDLE {
                let (beta, id, name) = bundle(data)?;
                let path = targets.remove(id.as_str()).ok_or_else(malformed)?;
                if !names.insert(name.clone()) {
                    return Err(malformed());
                }
                sheets.push((name, path));
                if beta {
                    changed = true;
                    updated.extend([0x9c, 1]);
                    let size = data.len() - 4;
                    if size < 128 {
                        updated.push(size as u8);
                    } else if size < 16384 {
                        updated.extend([size as u8 | 128, (size >> 7) as u8]);
                    } else {
                        return Err(malformed());
                    }
                    updated.extend_from_slice(&data[..4]);
                    updated.extend_from_slice(&data[8..]);
                    continue;
                }
            }
            updated.extend_from_slice(&old[..old.len() - input.len()]);
        }
        if sheets.is_empty() || !targets.is_empty() {
            return Err(malformed());
        }
        let normalized = changed
            .then(|| replace_directory(zip, &updated))
            .transpose()?;
        Ok(Self {
            normalized,
            sheets,
            strings,
        })
    }

    pub fn verify(&self, bytes: &[u8], book: &Workbook) -> Result<()> {
        let mut zip = ZipArchive::new(Cursor::new(bytes))?;
        let mut seen = HashSet::new();
        for (name, path) in &self.sheets {
            if !seen.insert(path) || !book.has_sheet(name) {
                return Err(invalid(format!("missing or duplicated XLSB sheet: {name}")));
            }
            let data = binary(&mut zip, path, 64 << 20)?;
            let mut input = data.as_slice();
            let mut row = None;
            while !input.is_empty() {
                let (kind, body) = record(&mut input)?;
                if kind == 0 {
                    row = Some(integer(body)?);
                } else if kind == CELL_STRING {
                    let col = integer(body)?;
                    let row = row.ok_or_else(malformed)?;
                    if row >= 1_048_576 || col >= 16384 {
                        return Err(malformed());
                    }
                    let index = integer(body.get(8..).ok_or_else(malformed)?)? as usize;
                    let text = self.strings.get(index).ok_or_else(malformed)?;
                    let actual = book.get_value(name, row + 1, col + 1);
                    if !matches!(actual, Some(LiteralValue::Text(ref s)) if s == text) {
                        let at = rust_xlsxwriter::utility::row_col_to_cell(row, col as u16);
                        return Err(invalid(format!("XLSB conversion lost text at {name}!{at}")));
                    }
                }
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn refuses_a_missing_shared_string_at_its_original_address() -> Result<()> {
        let path = "xl/worksheets/sheet1.bin";
        let mut zip = ZipWriter::new(Cursor::new(Vec::new()));
        zip.start_file(path, SimpleFileOptions::default())?;
        // BrtRowHdr for row 4, then BrtCellIsst for column B, string index 0.
        zip.write_all(&[0, 4, 3, 0, 0, 0])?;
        zip.write_all(&[7, 12, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0])?;
        let bytes = zip.finish()?.into_inner();
        let source = Source {
            normalized: None,
            sheets: vec![("Sheet1".into(), path.into())],
            strings: vec!["Заказ".into()],
        };
        let mut imported = crate::Session::new_excel(&[])?;
        let error = source.verify(&bytes, imported.workbook()?).unwrap_err();
        assert!(error.to_string().contains("Sheet1!B4"));
        imported.edit_excel(&[crate::excel::Edit {
            sheet: "Sheet1".into(),
            at: "B4".into(),
            values: vec![vec![crate::excel::Value::Text("Заказ".into())]],
        }])?;
        source.verify(&bytes, imported.workbook()?)
    }

    #[test]
    fn rejects_truncated_records_and_sheet_names() {
        assert!(record(&mut &[7, 12, 0][..]).is_err());
        assert!(record(&mut &[128, 128, 0][..]).is_err());
        assert!(wide(&[1, 0, 0, 0, 0]).is_err());
        for len in 0..20 {
            assert!(bundle(&vec![0; len]).is_err());
        }
    }
}
