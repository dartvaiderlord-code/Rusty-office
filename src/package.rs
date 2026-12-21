//! Shared OPC admission checks and non-destructive publication.
use crate::{Error, Format, Result, invalid};
use std::collections::{HashMap, HashSet};
use std::fs::{File, symlink_metadata};
use std::io::{Cursor, Read, Write};
use std::path::Path;
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

pub const MAX_INPUT: usize = 64 << 20;
const MAX_EXPANDED: u64 = 256 << 20;
pub(crate) type Archive<'a> = ZipArchive<Cursor<&'a [u8]>>;

pub fn read_file(path: &Path) -> Result<Vec<u8>> {
    let mut bytes = Vec::new();
    File::open(path)?
        .take(MAX_INPUT as u64 + 1)
        .read_to_end(&mut bytes)?;
    check_size(bytes.len())?;
    Ok(bytes)
}

pub fn check_size(len: usize) -> Result<()> {
    if len > MAX_INPUT {
        return Err(invalid("file exceeds 64 MiB"));
    }
    Ok(())
}

pub fn xml(zip: &mut Archive<'_>, name: &str, max: u64) -> Result<String> {
    let mut xml = String::new();
    zip.by_name(name)?.take(max + 1).read_to_string(&mut xml)?;
    if xml.len() as u64 > max {
        return Err(invalid("XML part too large"));
    }
    Ok(xml)
}

// Binary workbooks share OPC validation with the native formats. They can
// only enter an editing session after an explicit external conversion.
const XLSB: &str = "application/vnd.ms-excel.sheet.binary.macroEnabled.main";

fn main_type(bytes: &[u8]) -> Result<(String, bool, bool)> {
    check_size(bytes.len())?;
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    if zip.len() > 10_000 {
        return Err(invalid("too many ZIP entries"));
    }
    let mut names = HashSet::new();
    let mut total = 0u64;
    let mut signed = false;
    for i in 0..zip.len() {
        let part = zip.by_index_raw(i)?;
        let name = part.name()?.to_ascii_lowercase();
        signed |= name.starts_with("_xmlsignatures/");
        total = total.saturating_add(part.size());
        if total > MAX_EXPANDED || part.size() > 128 << 20 {
            return Err(invalid("expanded package exceeds limits"));
        }
        if part.encrypted()
            || part.is_symlink()
            || part.enclosed_name().is_none()
            || name.split('/').any(|s| matches!(s, "." | ".."))
            || name.contains('\\')
            || !names.insert(name)
        {
            return Err(invalid("unsafe or duplicate package part"));
        }
    }
    let types = xml(&mut zip, "[Content_Types].xml", 4 << 20)?;
    let rels = xml(&mut zip, "_rels/.rels", 4 << 20)?;
    let root = roxmltree::Document::parse(&rels)?;
    let mut docs = root.root_element().children().filter(|n| {
        n.has_tag_name("Relationship")
            && n.attribute("Type")
                .is_some_and(|s| s.ends_with("/officeDocument"))
    });
    let doc = docs
        .next()
        .ok_or_else(|| invalid("missing officeDocument relationship"))?;
    if docs.next().is_some()
        || doc
            .attribute("TargetMode")
            .is_some_and(|s| s.eq_ignore_ascii_case("external"))
    {
        return Err(invalid("ambiguous or external main part"));
    }
    let target = doc
        .attribute("Target")
        .unwrap_or("")
        .trim_start_matches('/');
    if zip.index_for_name(target).is_none() {
        return Err(invalid("missing main part"));
    }
    let ct = roxmltree::Document::parse(&types)?;
    signed |= ct.descendants().any(|n| {
        n.attribute("ContentType")
            .is_some_and(|s| s.contains("digital-signature"))
    });
    let mime = ct
        .root_element()
        .children()
        .find(|n| {
            n.has_tag_name("Override")
                && n.attribute("PartName")
                    .is_some_and(|p| p.trim_start_matches('/') == target)
        })
        .and_then(|n| n.attribute("ContentType"))
        .or_else(|| {
            // Excel commonly declares the XLSB workbook as the default
            // content type for .bin and overrides individual worksheet parts.
            ct.root_element()
                .children()
                .find(|n| {
                    target == "xl/workbook.bin"
                        && n.has_tag_name("Default")
                        && n.attribute("Extension") == Some("bin")
                        && n.attribute("ContentType") == Some(XLSB)
                })
                .map(|_| XLSB)
        })
        .ok_or_else(|| invalid("missing main part type"))?;
    let strict = doc
        .attribute("Type")
        .and_then(|t| t.strip_suffix("/officeDocument"))
        == Some(crate::namespaces::R_STRICT);
    Ok((mime.to_owned(), signed, strict))
}

pub fn check_xlsb(bytes: &[u8]) -> Result<()> {
    let (mime, signed, _) = main_type(bytes)?;
    if mime != XLSB || signed {
        return Err(invalid("expected an unsigned XLSB workbook"));
    }
    Ok(())
}

pub fn inspect(bytes: &[u8]) -> Result<(Format, bool, bool)> {
    let (mime, signed, strict) = main_type(bytes)?;
    let format = match mime.as_str() {
        "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml" => {
            Format::Docx
        }
        "application/vnd.openxmlformats-officedocument.wordprocessingml.template.main+xml" => {
            Format::Dotx
        }
        "application/vnd.ms-word.document.macroEnabled.main+xml" => Format::Docm,
        "application/vnd.ms-word.template.macroEnabledTemplate.main+xml" => Format::Dotm,
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml" => {
            Format::Xlsx
        }
        "application/vnd.openxmlformats-officedocument.spreadsheetml.template.main+xml" => {
            Format::Xltx
        }
        "application/vnd.ms-excel.sheet.macroEnabled.main+xml" => Format::Xlsm,
        "application/vnd.ms-excel.template.macroEnabled.main+xml" => Format::Xltm,
        _ => return Err(invalid(format!("unsupported content type {mime}"))),
    };
    Ok((format, signed, strict))
}

// Untouched entries retain their original compressed payload, including media.
pub fn patch(bytes: &[u8], changes: HashMap<String, String>) -> Result<Vec<u8>> {
    patch_with_new_part(bytes, changes, None)
}

pub fn patch_with_new_part(
    bytes: &[u8],
    changes: HashMap<String, String>,
    new_part: Option<(&str, &str)>,
) -> Result<Vec<u8>> {
    patch_with_parts(
        bytes,
        changes,
        new_part.map(|(name, data)| (name, data.as_bytes())),
    )
}

pub fn patch_with_parts<'a>(
    bytes: &[u8],
    mut changes: HashMap<String, String>,
    new_parts: impl IntoIterator<Item = (&'a str, &'a [u8])>,
) -> Result<Vec<u8>> {
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    let mut out = ZipWriter::new(Cursor::new(Vec::new()));
    for i in 0..zip.len() {
        let part = zip.by_index_raw(i)?;
        let name = part.name()?;
        if let Some(data) = changes.remove(name.as_ref()) {
            out.start_file(name.as_ref(), SimpleFileOptions::default())?;
            out.write_all(data.as_bytes())?;
        } else {
            out.raw_copy_file(part)?;
        }
    }
    if !changes.is_empty() {
        return Err(invalid("attempted to patch a missing part"));
    }
    for (name, content) in new_parts {
        if zip.index_for_name(name).is_some() {
            return Err(invalid("duplicate package part"));
        }
        out.start_file(name, SimpleFileOptions::default())?;
        out.write_all(content)?;
    }
    let data = out.finish()?.into_inner();
    check_size(data.len())?;
    Ok(data)
}

/// Write and sync a sibling temporary file before publication. Refuse symlinks.
pub fn atomic_write(path: &Path, bytes: &[u8]) -> Result<()> {
    let dir = path
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    let mut tmp = tempfile::NamedTempFile::new_in(dir)?;
    match symlink_metadata(path) {
        Ok(meta) if !meta.is_file() => return Err(invalid("destination is not a regular file")),
        Ok(meta) => tmp.as_file().set_permissions(meta.permissions())?,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => (),
        Err(e) => return Err(e.into()),
    }
    tmp.write_all(bytes)?;
    tmp.as_file().sync_all()?;
    tmp.persist(path).map_err(|e| Error::Io(e.error))?;
    Ok(())
}
