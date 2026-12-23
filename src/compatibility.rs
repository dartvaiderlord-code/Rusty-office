//! Read-only, bounded inventory. This detects constructs that deserve manual
//! checking, not the rendering or calculation behaviour of an external program.
use crate::{Result, Session, invalid, package};
use quick_xml::{Reader, events::Event};
use serde_json::{Value, json};
use std::collections::BTreeMap;
use std::io::Cursor;

type Counts = BTreeMap<&'static str, usize>;

fn scan(xml: &str, word: bool, counts: &mut Counts) -> Result<()> {
    let mut reader = Reader::from_str(xml);
    loop {
        match reader.read_event().map_err(|e| invalid(e.to_string()))? {
            Event::Eof => return Ok(()),
            Event::Start(node) | Event::Empty(node) => {
                let key = match (word, node.local_name().as_ref()) {
                    (
                        true,
                        b"ins" | b"del" | b"moveFrom" | b"moveTo" | b"rPrChange" | b"pPrChange",
                    ) => "revisions",
                    (true, b"fldSimple" | b"instrText") => "fields",
                    (true, b"sdt") => "controls",
                    (true, b"oMath") => "equations",
                    (true, b"anchor" | b"pict") => "floating",
                    (true, b"altChunk") => "imported",
                    (true, b"footnoteReference" | b"endnoteReference") => "note_references",
                    (true, b"commentReference") => "comments",
                    (true, b"headerReference" | b"footerReference") => "story_references",
                    (false, b"sheet") => {
                        let Some(state) = node
                            .attributes()
                            .flatten()
                            .find(|a| a.key.as_ref() == b"state")
                        else {
                            continue;
                        };
                        match state.value.as_ref() {
                            b"hidden" => "hidden_sheets",
                            b"veryHidden" => "very_hidden_sheets",
                            _ => continue,
                        }
                    }
                    (false, b"calcPr") => {
                        for attr in node.attributes().flatten() {
                            let key = match (attr.key.as_ref(), attr.value.as_ref()) {
                                (b"calcMode", b"manual") => "manual_calculation",
                                (b"iterate", b"1" | b"true") => "iteration",
                                (b"calcCompleted", b"0" | b"false") => "incomplete_calculation",
                                _ => continue,
                            };
                            *counts.entry(key).or_default() += 1;
                        }
                        continue;
                    }
                    (false, b"c")
                        if node
                            .attributes()
                            .flatten()
                            .any(|a| a.key.as_ref() == b"t" && a.value.as_ref() == b"e") =>
                    {
                        "error_cells"
                    }
                    (false, b"conditionalFormatting") => "conditional",
                    (false, b"dataValidation") => "validations",
                    (false, b"sheetProtection") => "protected_sheets",
                    (false, b"f") => {
                        if !node.attributes().flatten().any(|a| {
                            a.key.as_ref() == b"t"
                                && matches!(a.value.as_ref(), b"array" | b"dataTable" | b"shared")
                        }) {
                            continue;
                        }
                        "special_formulas"
                    }
                    _ => continue,
                };
                *counts.entry(key).or_default() += 1;
            }
            _ => {}
        }
    }
}

impl Session {
    /// Inspect feature markers without evaluating formulas, fetching external
    /// relationships, copying user data to the result or modifying the session.
    pub fn compatibility_report(&self) -> Result<Value> {
        let mut zip = zip::ZipArchive::new(Cursor::new(self.bytes()))?;
        let mut counts = Counts::new();
        let mut incomplete = 0;
        let mut budget = 64 << 20;
        for i in 0..zip.len() {
            let raw = zip.by_index_raw(i)?;
            let name = raw.name()?.to_string();
            let size = raw.size();
            drop(raw);
            let path = name.to_ascii_lowercase();
            if path.ends_with('/') || path.contains("/_rels/") {
                continue;
            }
            let key = if path.ends_with("/vbaproject.bin") {
                "vba"
            } else if path.contains("/embeddings/") {
                "embedded"
            } else if path.starts_with("xl/threadedcomments/") && path.ends_with(".xml") {
                "threaded_comment_parts"
            } else if path.starts_with("xl/externallinks/") {
                "external_links"
            } else if path.starts_with("xl/pivottables/") {
                "pivots"
            } else if path.starts_with("xl/tables/") {
                "tables"
            } else if path.starts_with("xl/model/")
                || path == "xl/connections.xml"
                || path.starts_with("xl/querytables/")
            {
                "connections"
            } else if path.starts_with("xl/slicers/") || path.starts_with("xl/timelines/") {
                "slicers"
            } else if path.contains("/charts/chart") && path.ends_with(".xml") {
                "charts"
            } else if path.contains("/activex/") && path.ends_with(".xml") {
                "activex"
            } else if path.starts_with("word/")
                && (path == "word/document.xml"
                    || path.starts_with("word/header")
                    || path.starts_with("word/footer")
                    || path == "word/footnotes.xml"
                    || path == "word/endnotes.xml")
                || path == "xl/workbook.xml"
                || path.starts_with("xl/worksheets/") && path.ends_with(".xml")
            {
                if size > 32 << 20 || size > budget {
                    incomplete += 1;
                    continue;
                }
                budget -= size;
                let xml = package::xml(&mut zip, &name, size)?;
                if scan(&xml, self.format.is_word(), &mut counts).is_err() {
                    incomplete += 1;
                }
                continue;
            } else {
                continue;
            };
            *counts.entry(key).or_default() += 1;
        }
        Ok(json!({
            "format": self.format, "strict": self.strict, "read_only": self.read_only,
            "features": counts, "skipped_parts": incomplete
        }))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::protocol::Request;

    #[test]
    fn report_is_private_and_does_not_change_revision() -> Result<()> {
        for mut doc in [
            Session::new_word()?,
            Session::new_excel(&["Private".into()])?,
        ] {
            let before = doc.snapshot();
            let rev = doc.revision();
            let data = doc.execute(Request::Compatibility)?;
            assert!(!data.to_string().contains("Private"));
            assert_eq!(data["result"]["skipped_parts"], 0);
            assert_eq!(doc.bytes(), before.as_ref());
            assert_eq!(doc.revision(), rev);
        }
        Ok(())
    }

    #[test]
    fn flags_workbook_settings_and_counts_references_without_disclosing_text() -> Result<()> {
        let mut counts = Counts::new();
        scan(
            r#"<workbook><sheets><sheet name="private" state="veryHidden"/>
        <sheet state="visible"/><sheet state="hidden"/></sheets>
        <calcPr iterate="true" calcCompleted="0" calcMode="manual"/></workbook>"#,
            false,
            &mut counts,
        )?;
        scan(
            r#"<worksheet><c t="e"><v>#REF!</v></c><c t="str"><v>#REF!</v></c></worksheet>"#,
            false,
            &mut counts,
        )?;
        scan(
            r#"<p><w:headerReference/><w:footerReference/><w:commentReference/>
        <w:footnoteReference/><w:endnoteReference/></p>"#,
            true,
            &mut counts,
        )?;
        assert_eq!(
            counts,
            Counts::from([
                ("very_hidden_sheets", 1),
                ("hidden_sheets", 1),
                ("iteration", 1),
                ("incomplete_calculation", 1),
                ("manual_calculation", 1),
                ("error_cells", 1),
                ("story_references", 2),
                ("comments", 1),
                ("note_references", 2)
            ])
        );
        Ok(())
    }

    #[test]
    fn identifies_structures_not_literal_text() -> Result<()> {
        let mut counts = Counts::new();
        scan(
            r#"<p><w:ins/><x:del/><t>&lt;sdt/&gt;</t><m:oMath/></p>"#,
            true,
            &mut counts,
        )?;
        scan(
            r#"<sheet><f>1</f><f t="array">1</f><dataValidation/><f t="shared"/></sheet>"#,
            false,
            &mut counts,
        )?;
        assert_eq!(
            counts,
            Counts::from([
                ("revisions", 2),
                ("equations", 1),
                ("special_formulas", 2),
                ("validations", 1)
            ])
        );
        Ok(())
    }
}
