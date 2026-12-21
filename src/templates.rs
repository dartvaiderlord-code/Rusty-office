//! Native template instantiation and export. Keep the OPC graph, styles, VBA,
//! links and document stories in their original parts. No macros are executed.
use crate::{Format, Result, Session, invalid, package};
use roxmltree::Document;
use std::collections::HashMap;
use std::io::Cursor;
use std::path::Path;
use zip::ZipArchive;

impl Format {
    pub fn is_template(self) -> bool {
        matches!(self, Self::Dotx | Self::Dotm | Self::Xltx | Self::Xltm)
    }

    fn counterpart(self) -> (Self, &'static str) {
        use Format::*;
        match self {
            Dotx => (
                Docx,
                "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml",
            ),
            Docx => (
                Dotx,
                "application/vnd.openxmlformats-officedocument.wordprocessingml.template.main+xml",
            ),
            Dotm => (
                Docm,
                "application/vnd.ms-word.document.macroEnabled.main+xml",
            ),
            Docm => (
                Dotm,
                "application/vnd.ms-word.template.macroEnabledTemplate.main+xml",
            ),
            Xltx => (
                Xlsx,
                "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml",
            ),
            Xlsx => (
                Xltx,
                "application/vnd.openxmlformats-officedocument.spreadsheetml.template.main+xml",
            ),
            Xltm => (Xlsm, "application/vnd.ms-excel.sheet.macroEnabled.main+xml"),
            Xlsm => (
                Xltm,
                "application/vnd.ms-excel.template.macroEnabled.main+xml",
            ),
        }
    }
}

impl Session {
    /// Create an independent, untitled document from a template on disk.
    pub fn from_template(path: impl AsRef<Path>) -> Result<Self> {
        let path = path.as_ref();
        let data = package::read_file(path)?;
        let (format, _, _) = package::inspect(&data)?;
        if !path
            .extension()
            .is_some_and(|s| s.eq_ignore_ascii_case(format.extension()))
        {
            return Err(invalid("template extension does not match the package"));
        }
        Self::from_template_bytes(&data)
    }

    pub fn from_template_bytes(data: &[u8]) -> Result<Self> {
        let original = Self::from_bytes(data)?;
        if !original.format.is_template() {
            return Err(invalid("expected a Word or Excel template"));
        }
        original.counterpart()
    }

    /// Convert a snapshot, keeping the open document, origin and history intact.
    pub fn as_template(&self) -> Result<Self> {
        if self.format.is_template() {
            return Err(invalid("document is already a template"));
        }
        self.counterpart()
    }

    fn counterpart(&self) -> Result<Self> {
        if self.is_read_only() {
            return Err(invalid("signed or protected files cannot be converted"));
        }
        let (target, mime) = self.format.counterpart();
        let mut zip = ZipArchive::new(Cursor::new(self.bytes()))?;
        let path = if target.is_word() {
            "word/document.xml"
        } else {
            "xl/workbook.xml"
        };
        let part = "[Content_Types].xml";
        let mut xml = package::xml(&mut zip, part, 4 << 20)?;
        let doc = Document::parse(&xml)?;
        let mut entries = doc.root_element().children().filter(|n| {
            n.has_tag_name((
                "http://schemas.openxmlformats.org/package/2006/content-types",
                "Override",
            )) && n
                .attribute("PartName")
                .is_some_and(|s| s.trim_start_matches('/') == path)
        });
        let value = entries
            .next()
            .and_then(|n| n.attribute_node("ContentType"))
            .ok_or_else(|| invalid("missing template content type"))?
            .range_value();
        if entries.next().is_some() {
            return Err(invalid("ambiguous template content type"));
        }
        xml.replace_range(value, mime);
        let bytes = package::patch(self.bytes(), HashMap::from([(part.to_owned(), xml)]))?;
        let result = Self::from_bytes(bytes)?;
        if result.format() != target || result.is_strict() != self.is_strict() {
            return Err(invalid(
                "unexpected document class after template conversion",
            ));
        }
        Ok(result)
    }
}
