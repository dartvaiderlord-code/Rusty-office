//! Rename the sheet in place. Sheet IDs, relationship targets, cached values
//! and chart data stay in their original parts.
use super::*;
use crate::namespaces::SHEET;
use clipboard::references::protected_end;
use std::collections::HashSet;

const BOOK: &str = "xl/workbook.xml";

fn word_end(bytes: &[u8], mut i: usize) -> usize {
    while let Some(&b) = bytes.get(i) {
        if b.is_ascii() && !b.is_ascii_alphanumeric() && !matches!(b, b'_' | b'.' | b'\\') {
            break;
        }
        i += 1;
    }
    i
}

// Scan tokens, never global text. A doubled apostrophe represents one
// apostrophe in a sheet name. Quoted and unquoted external names are opaque.
fn rewrite(text: &str, old: &str, quoted: &str) -> Result<Option<String>> {
    if !text.contains('!') {
        return Ok(None);
    }
    let bytes = text.as_bytes();
    let mut i = 0;
    let mut start = 0;
    let mut out = String::new();
    while i < bytes.len() {
        let begin = i;
        let token = match bytes[i] {
            b'"' | b'[' => {
                i = protected_end(bytes, i)?;
                continue;
            }
            b'\'' => {
                i = protected_end(bytes, i)?;
                text[begin + 1..i - 1].replace("''", "'")
            }
            _ => {
                i = word_end(bytes, i);
                if i == begin {
                    i += 1;
                    continue;
                }
                text[begin..i].to_owned()
            }
        };
        if token.contains('[') || text[..begin].ends_with([']', '#']) {
            continue;
        }
        let next = bytes.get(i);
        if !matches!(next, Some(b'!' | b':')) {
            continue;
        }
        let key = token.to_lowercase();
        if next == Some(&b':') {
            let end = word_end(bytes, i + 1);
            if key == old && (bytes.get(end) == Some(&b'!') || bytes.get(i + 1) == Some(&b'\'')) {
                return Err(invalid("cannot safely rename a 3-D reference"));
            }
            continue;
        }
        if key.contains(':') && key.split(':').any(|part| part == old) {
            return Err(invalid("cannot safely rename a 3-D reference"));
        }
        if key != old {
            continue;
        }
        if text[..begin].ends_with(':') {
            return Err(invalid("ambiguous sheet range"));
        }
        out.push_str(&text[start..begin]);
        out.push_str(quoted);
        start = i;
        if out.len() > 8192 * 4 {
            return Err(invalid("renamed formula exceeds Excel limit"));
        }
    }
    if start == 0 {
        return Ok(None);
    }
    out.push_str(&text[start..]);
    if out.encode_utf16().count() > 8192 {
        return Err(invalid("renamed formula exceeds Excel limit"));
    }
    Ok(Some(out))
}

fn sheet_name(root: Node<'_, '_>, sheet: &str, name: &str) -> Result<(Range<usize>, String)> {
    if child(root, "workbookProtection").is_some() {
        return Err(invalid("protected workbook"));
    }
    let mut found = None;
    let key = name.to_lowercase();
    let old = sheet.to_lowercase();
    for entry in require(root, "sheets")?
        .children()
        .filter(|n| n.has_tag_name("sheet"))
    {
        let attr = entry
            .attribute_node("name")
            .ok_or_else(|| invalid("missing sheet name"))?;
        let current = attr.value().to_lowercase();
        if attr.value() == sheet && found.is_none() {
            found = Some((
                attr.range_value(),
                quick_xml::escape::escape(name).into_owned(),
            ));
        } else if current == key || current == old {
            return Err(invalid("duplicate sheet name"));
        }
    }
    found.ok_or_else(|| invalid("unknown worksheet"))
}

pub(crate) fn rename_sheet(bytes: &[u8], sheet: &str, name: &str) -> Result<Vec<u8>> {
    rust_xlsxwriter::Worksheet::new().set_name(name)?;
    if name.trim().is_empty()
        || name.encode_utf16().count() > 31
        || name.chars().any(char::is_control)
        || name.eq_ignore_ascii_case("history")
    {
        return Err(invalid("invalid or reserved worksheet name"));
    }
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    let paths = sheets(&mut zip)?;
    let target = paths
        .get(sheet)
        .ok_or_else(|| invalid("worksheet not found"))?;
    let parts: HashSet<_> = paths.values().map(String::as_str).collect();
    if parts.len() != paths.len() {
        return Err(invalid("ambiguous worksheet relationships"));
    }
    let old = sheet.to_lowercase();
    let quoted = format!("'{}'", name.replace('\'', "''"));
    let mut updates = HashMap::new();
    let mut found_target = false;
    for i in 0..zip.len() {
        let path = zip.by_index_raw(i)?.name()?.into_owned();
        let lower = path.to_ascii_lowercase();
        if lower.ends_with("vbaproject.bin")
            || lower.starts_with("xl/pivotcache/")
            || lower.starts_with("xl/macrosheets/")
        {
            return Err(invalid(
                "cannot safely rename sheets with macros or pivot caches",
            ));
        }
        let related = (lower.starts_with("xl/charts/")
            || lower.starts_with("xl/tables/")
            || lower.starts_with("xl/chartsheets/"))
            && lower.ends_with(".xml");
        if path != BOOK && !parts.contains(path.as_str()) && !related {
            continue;
        }
        let xml = package::xml(&mut zip, &path, 32 << 20)?;
        let doc = Document::parse(&xml)?;
        let root = doc.root_element();
        let mut edits = Vec::new();
        if path == BOOK {
            edits.push(sheet_name(root, sheet, name)?);
        }
        if &path == target {
            found_target = true;
        }
        for node in root.descendants().filter(Node::is_element) {
            let ns = node.tag_name().namespace();
            if ns != Some(SHEET.0)
                && ns != Some(SHEET.1)
                && !matches!(
                    ns,
                    Some(
                        "http://schemas.openxmlformats.org/drawingml/2006/chart"
                            | "http://purl.oclc.org/ooxml/drawingml/chart"
                            | "http://schemas.microsoft.com/office/excel/2006/main"
                            | "http://schemas.microsoft.com/office/spreadsheetml/2009/9/main"
                            | "http://schemas.microsoft.com/office/drawing/2014/chartex"
                    )
                )
            {
                continue;
            }
            let tag = node.tag_name().name();
            if tag == "hyperlink" {
                if let Some(attr) = node.attribute_node("location")
                    && !node.attributes().any(|a| a.name() == "id")
                    && let Some(updated) = rewrite(attr.value(), &old, &quoted)?
                {
                    edits.push((
                        attr.range_value(),
                        quick_xml::escape::escape(&updated).into_owned(),
                    ));
                }
                continue;
            }
            if !matches!(
                tag,
                "f" | "definedName"
                    | "formula"
                    | "formula1"
                    | "formula2"
                    | "calculatedColumnFormula"
                    | "totalsRowFormula"
            ) {
                continue;
            }
            let Some(text) = node.children().find(Node::is_text) else {
                continue;
            };
            if node.children().count() > 1 {
                if node
                    .children()
                    .any(|n| n.is_text() && !n.text().unwrap_or("").trim().is_empty())
                {
                    return Err(invalid("unsupported mixed formula markup"));
                }
                continue;
            }
            if let Some(updated) = rewrite(text.text().unwrap_or(""), &old, &quoted)? {
                edits.push((
                    text.range(),
                    updated
                        .replace('&', "&amp;")
                        .replace('<', "&lt;")
                        .replace('>', "&gt;"),
                ));
            }
        }
        if (&path == target || !edits.is_empty()) && child(root, "sheetProtection").is_some() {
            return Err(invalid("protected worksheet"));
        }
        if !edits.is_empty() {
            let updated = splice(&xml, edits)?;
            Document::parse(&updated)?;
            updates.insert(path, updated);
        }
    }
    if !found_target || !updates.contains_key(BOOK) {
        return Err(invalid("missing sheet or workbook part"));
    }
    package::patch(bytes, updates)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_internal_qualifiers_change() -> Result<()> {
        let expr =
            r#"SUM(Data!A1,'DATA'!A2,[1]Data!A3,'[2]Data'!A4,OtherData!A5)&"Data!A1""Data!A2""#;
        assert_eq!(
            rewrite(expr, "data", "'O''Brien'")?.unwrap(),
            r#"SUM('O''Brien'!A1,'O''Brien'!A2,[1]Data!A3,'[2]Data'!A4,OtherData!A5)&"Data!A1""Data!A2""#
        );
        assert_eq!(
            rewrite("'O''Brien'!B4", "o'brien", "'New'")?.unwrap(),
            "'New'!B4"
        );
        for expr in ["Data:Last!A1", "'Data:Last'!A1", "First:Data!B2"] {
            assert!(rewrite(expr, "data", "'New'").is_err());
        }
        Ok(())
    }
}
