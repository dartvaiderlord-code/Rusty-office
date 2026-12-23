//! Map Strict declarations in private reader copies. Keep text, relationship
//! targets and formula literals intact, including strings equal to a namespace.
use crate::{Result, invalid};
use quick_xml::{Reader, events::Event};

pub(crate) const R_STRICT: &str = "http://purl.oclc.org/ooxml/officeDocument/relationships";
pub(crate) const R_NORMAL: &str =
    "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
pub(crate) const WORD: (&str, &str) = (
    "http://purl.oclc.org/ooxml/wordprocessingml/main",
    "http://schemas.openxmlformats.org/wordprocessingml/2006/main",
);
// Strict inline pictures use three further namespace declarations. Convert
// them only in the private Word reader projection, leaving attribute values,
// text nodes and the original relationships intact.
pub(crate) const WP: (&str, &str) = (
    "http://purl.oclc.org/ooxml/drawingml/wordprocessingDrawing",
    "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing",
);
pub(crate) const DRAWING: (&str, &str) = (
    "http://purl.oclc.org/ooxml/drawingml/main",
    "http://schemas.openxmlformats.org/drawingml/2006/main",
);
pub(crate) const PICTURE: (&str, &str) = (
    "http://purl.oclc.org/ooxml/drawingml/picture",
    "http://schemas.openxmlformats.org/drawingml/2006/picture",
);
pub(crate) const MATH: (&str, &str) = (
    "http://purl.oclc.org/ooxml/officeDocument/math",
    "http://schemas.openxmlformats.org/officeDocument/2006/math",
);
pub(crate) const SHEET: (&str, &str) = (
    "http://purl.oclc.org/ooxml/spreadsheetml/main",
    "http://schemas.openxmlformats.org/spreadsheetml/2006/main",
);

pub(crate) fn map(
    text: &str,
    relationships: bool,
    reverse: bool,
    (strict, normal): (&str, &str),
) -> Result<Option<String>> {
    let (main, target, rels, new_rels) = if reverse {
        (normal, strict, R_NORMAL, R_STRICT)
    } else {
        (strict, normal, R_STRICT, R_NORMAL)
    };
    let mut reader = Reader::from_str(text);
    let mut result = String::new();
    let mut pos = 0;
    let mut mixed = false;
    loop {
        match reader.read_event().map_err(|e| invalid(e.to_string()))? {
            Event::Eof => break,
            Event::Start(node) | Event::Empty(node) => {
                for attr in node.attributes() {
                    let attr = attr.map_err(|e| invalid(e.to_string()))?;
                    let key = attr.key.as_ref();
                    let declaration = key == b"xmlns" || key.starts_with(b"xmlns:");
                    let relationship = relationships
                        && node.local_name().as_ref() == b"Relationship"
                        && key == b"Type";
                    if !declaration && !relationship {
                        continue;
                    }
                    let value = std::str::from_utf8(attr.value.as_ref())
                        .map_err(|_| invalid("invalid namespace"))?;
                    let is_rel = |prefix: &str| {
                        value == prefix
                            || (relationship
                                && value
                                    .strip_prefix(prefix)
                                    .is_some_and(|s| s.starts_with('/')))
                    };
                    let (old, new) = if declaration && value == main {
                        (main, target)
                    } else if declaration
                        && !reverse
                        && strict == WORD.0
                        && let Some(pair) = [WP, DRAWING, PICTURE, MATH]
                            .into_iter()
                            .find(|(uri, _)| *uri == value)
                    {
                        pair
                    } else if is_rel(rels) {
                        (rels, new_rels)
                    } else {
                        mixed |= value == target || is_rel(new_rels);
                        continue;
                    };
                    // Slice reader borrows unescaped bytes from the original string.
                    // Confirm the exact span before retaining all surrounding XML.
                    let start = (value.as_ptr() as usize)
                        .checked_sub(text.as_ptr() as usize)
                        .ok_or_else(|| invalid("namespace offset"))?;
                    if start < pos || text.get(start..).is_none_or(|s| !s.starts_with(value)) {
                        return Err(invalid("non-borrowed namespace value"));
                    }
                    result.push_str(&text[pos..start]);
                    result.push_str(new);
                    pos = start + old.len();
                }
            }
            _ => (),
        }
    }
    if pos == 0 {
        return Ok(None);
    }
    if mixed {
        return Err(invalid("mixed Strict and Transitional declarations"));
    }
    result.push_str(&text[pos..]);
    Ok(Some(result))
}
