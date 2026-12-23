use rusty_office::{Error, Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read, Write};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

// Independent minimal OPC packages, including Word extensions, fields,
// hyperlink relationships, cell formatting and a producer-owned payload.
fn sample(strict: bool) -> Result<Session> {
    extended(strict, "")
}

fn extended(strict: bool, extra: &str) -> Result<Session> {
    let (ns, rel) = if strict {
        (
            "http://purl.oclc.org/ooxml/wordprocessingml/main",
            "http://purl.oclc.org/ooxml/officeDocument/relationships",
        )
    } else {
        (
            "http://schemas.openxmlformats.org/wordprocessingml/2006/main",
            "http://schemas.openxmlformats.org/officeDocument/2006/relationships",
        )
    };
    let types = r#"<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>"#;
    let root = format!(
        r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{rel}/officeDocument" Target="word/document.xml"/></Relationships>"#
    );
    let links = format!(
        r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId7" Type="{rel}/hyperlink" Target="https://example.org/" TargetMode="External"/></Relationships>"#
    );
    let main = format!(
        r#"<w:document xmlns:w="{ns}" xmlns:r="{rel}" xmlns:w14="http://schemas.microsoft.com/office/word/2010/wordml"><w:body>
{extra}<w:p w14:paraId="12123434"><w:pPr><w:keepNext/></w:pPr><w:bookmarkStart w:id="1" w:name="item"/><w:r><w:rPr><w:b/></w:rPr><w:t>За</w:t><w:t>каз</w:t></w:r><w:bookmarkEnd w:id="1"/><w:r><w:rPr><w:i/></w:rPr><w:t xml:space="preserve"> 12</w:t></w:r></w:p>
<w:tbl><w:tblPr/><w:tblGrid><w:gridCol w:w="2000"/></w:tblGrid><w:tr><w:tc><w:tcPr><w:shd w:val="clear" w:fill="C0FFEE"/></w:tcPr><w:p><w:r><w:t>77</w:t></w:r></w:p></w:tc></w:tr></w:tbl>
<w:p><w:hyperlink r:id="rId7"><w:r><w:t>Ссылка</w:t></w:r></w:hyperlink></w:p>
<w:p><w:fldSimple w:instr="PAGE"><w:r><w:t>1</w:t></w:r></w:fldSimple></w:p>
<w:p/>
<w:p><w:pPr><w:tabs><w:tab w:val="left" w:pos="1440"/></w:tabs></w:pPr><w:r><w:t>Лево</w:t><w:tab/><w:t>Право</w:t></w:r></w:p>
<w:p><w:r><w:fldChar w:fldCharType="begin"/></w:r><w:r><w:instrText>TOC</w:instrText></w:r><w:r><w:fldChar w:fldCharType="separate"/></w:r></w:p>
<w:p><w:r><w:t>Оглавление</w:t></w:r></w:p>
<w:p><w:r><w:fldChar w:fldCharType="end"/></w:r></w:p>
<w:sectPr/></w:body></w:document>"#
    );
    let mut pkg = ZipWriter::new(Cursor::new(Vec::new()));
    for (name, data) in [
        ("[Content_Types].xml", types),
        ("_rels/.rels", &root),
        ("word/document.xml", &main),
        ("word/_rels/document.xml.rels", &links),
        ("customXml/item1.xml", "<original>Изначально</original>"),
    ] {
        pkg.start_file(name, SimpleFileOptions::default())?;
        pkg.write_all(data.as_bytes())?;
    }
    Session::from_bytes(pkg.finish()?.into_inner())
}

fn part(bytes: &[u8], name: &str) -> Result<String> {
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    let mut xml = String::new();
    zip.by_name(name)?.read_to_string(&mut xml)?;
    Ok(xml)
}

fn patch(doc: &mut Session, edits: Value) -> Result<()> {
    doc.request(&serde_json::to_vec(&json!({"op":"word","edits": edits}))?)?;
    Ok(())
}

#[test]
fn text_edits_leave_original_document_structure_intact() -> Result<()> {
    for strict in [false, true] {
        let mut doc = sample(strict)?;
        assert_eq!(doc.is_strict(), strict);
        let source = doc.snapshot();
        patch(
            &mut doc,
            json!([
                {"op":"patch_cell","table":0,"row":0,"column":0,"from":"77","text":" 7 & 8 "},
                {"op":"patch_text","paragraph":1,"from":"Ссылка","text":"Сайт <📖>"},
                {"op":"patch_text","paragraph":0,"from":"Заказ 12","text":"Заказы 123",
                    "fragments":[["Заказ","Заказы"],[" 12"," 123"]]}
            ]),
        )?;
        let expected = part(&source, "word/document.xml")?
            .replace(">каз<", ">казы<")
            .replace("> 12<", "> 123<")
            .replace(">Ссылка<", ">Сайт &lt;📖&gt;<")
            .replace(
                "<w:t>77</w:t>",
                r#"<w:t xml:space="preserve"> 7 &amp; 8 </w:t>"#,
            );
        assert_eq!(part(doc.bytes(), "word/document.xml")?, expected);
        for name in [
            "_rels/.rels",
            "word/_rels/document.xml.rels",
            "customXml/item1.xml",
            "[Content_Types].xml",
        ] {
            assert_eq!(part(doc.bytes(), name)?, part(&source, name)?);
        }
        let edited = doc.snapshot();
        let mut reopen = Session::from_bytes(edited.clone())?;
        assert_eq!(reopen.word()?.paragraph(0).unwrap().text(), "Заказы 123");
        assert_eq!(
            reopen.word()?.table(0).unwrap().cell(0, 0).unwrap().text(),
            " 7 & 8 "
        );
        doc.undo()?;
        assert_eq!(doc.bytes(), &*source);
        doc.redo()?;
        assert_eq!(doc.bytes(), &*edited);
    }
    Ok(())
}

#[test]
fn text_patch_conflicts_fields_and_mixed_batches_roll_back() -> Result<()> {
    let mut doc = sample(false)?;
    let source = doc.snapshot();
    let first = json!({"op":"patch_text","paragraph":0,"from":"Заказ 12","text":"Изменено"});
    let stale =
        json!({"op":"patch_cell","table":0,"row":0,"column":0,"from":"старое","text":"новое"});
    assert!(matches!(
        patch(&mut doc, json!([first, stale])),
        Err(Error::Conflict)
    ));
    for bad in [
        first.clone(),
        json!({"op":"paragraph","text":"Дополнение"}),
        json!({"op":"patch_text","paragraph":2,"from":"1","text":"3"}),
        json!({"op":"patch_text","paragraph":6,"from":"Оглавление","text":"Раздел"}),
        json!({"op":"patch_text","paragraph":4,"from":"Лево\tПраво","text":"ЛевоПраво"}),
        json!({"op":"patch_text","paragraph":1,"from":"Ссылка","text":"a\nb"}),
        json!({"op":"patch_text","paragraph":1,"from":"Ссылка","text":"a","fragments":[["Ссылка","b"]]}),
        json!({"op":"patch_cell","table":0,"row":0,"column":8,"from":"77","text":"3"}),
    ] {
        assert!(patch(&mut doc, json!([first, bad])).is_err());
        assert_eq!(doc.bytes(), &*source);
        assert_eq!(doc.revision(), 0);
    }
    Ok(())
}

#[test]
fn text_patch_fills_empty_paragraph_and_preserves_noops() -> Result<()> {
    let mut doc = sample(false)?;
    patch(
        &mut doc,
        json!([{"op":"patch_text","paragraph":0,"from":"Заказ 12","text":"Заказ 12"}]),
    )?;
    assert_eq!(doc.revision(), 0);
    patch(
        &mut doc,
        json!([{"op":"patch_text","paragraph":3,"from":"","text":" Готово "}]),
    )?;
    assert_eq!(doc.word()?.paragraph(3).unwrap().text(), " Готово ");
    Ok(())
}

#[test]
fn patch_around_tab_and_across_run_boundaries() -> Result<()> {
    let mut doc = sample(false)?;
    patch(
        &mut doc,
        json!([
            {"op":"patch_text","paragraph":4,"from":"Лево\tПраво","text":"А & Б\t<В>"},
            {"op":"patch_text","paragraph":0,"from":"Заказ 12","text":"З📖🚲 12"}
        ]),
    )?;
    let xml = part(doc.bytes(), "word/document.xml")?;
    assert!(xml.contains("<w:t>А &amp; Б</w:t><w:tab/><w:t>&lt;В&gt;</w:t>"));
    assert!(xml.contains(r#"<w:tab w:val="left" w:pos="1440"/>"#));
    assert_eq!(doc.word()?.paragraph(0).unwrap().text(), "З📖🚲 12");
    Ok(())
}

const SIMPLE: &str = r#"<w:fldSimple w:instr="PAGE"><w:r><w:t>42</w:t></w:r></w:fldSimple>"#;
const COMPLEX: &str = r#"<w:r><w:fldChar w:fldCharType="begin"/></w:r><w:r><w:instrText> PAGE </w:instrText></w:r><w:r><w:fldChar w:fldCharType="separate"/></w:r><w:r><w:t>4</w:t></w:r><w:r><w:t>2</w:t></w:r><w:r><w:fldChar w:fldCharType="end"/></w:r>"#;

fn field_sample(strict: bool, field: &str) -> Result<Session> {
    extended(
        strict,
        &format!("<w:p><w:r><w:t>№</w:t></w:r>{field}<w:r><w:t>стр.</w:t></w:r></w:p>"),
    )
}

#[test]
fn edit_and_style_both_sides_of_a_cached_field() -> Result<()> {
    for strict in [false, true] {
        for field in [SIMPLE, COMPLEX] {
            let mut doc = field_sample(strict, field)?;
            let original = doc.snapshot();
            patch(
                &mut doc,
                json!([
                    {"op":"patch_text","paragraph":0,"from":"№42стр.","text":"А📦42Б!"},
                    {"op":"patch_format","paragraph":0,"from":"А📦42Б!",
                    "spans":[{"start":1,"end":2,"font":{"bold":true}},{"start":4,"end":6,"font":{"color":"FFA100"}}]}
                ]),
            )?;
            patch(
                &mut doc,
                json!([
                    {"op":"patch_text","paragraph":0,"from":"А📦42Б!","text":"Код 42.",
                     "fragments":[["А📦","Код "],["42","42"],["Б!","."]]}
                ]),
            )?;
            let saved = doc.snapshot();
            let xml = part(&saved, "word/document.xml")?;
            assert!(xml.contains(field));
            assert!(xml.contains("FFA100"));
            for name in ["word/_rels/document.xml.rels", "customXml/item1.xml"] {
                assert_eq!(part(&original, name)?, part(&saved, name)?);
            }
            assert_eq!(
                Session::from_bytes(saved.clone())?
                    .word()?
                    .paragraph(0)
                    .unwrap()
                    .text(),
                "Код 42."
            );
            doc.undo()?;
            assert_eq!(doc.word()?.paragraph(0).unwrap().text(), "А📦42Б!");
            doc.redo()?;
            assert_eq!(doc.bytes(), &*saved);
        }
    }
    Ok(())
}

#[test]
fn cached_field_rejects_changes_and_ambiguous_offsets_atomically() -> Result<()> {
    for field in [SIMPLE, COMPLEX] {
        let mut doc = field_sample(false, field)?;
        let original = doc.snapshot();
        for bad in [
            json!({"op":"patch_format","paragraph":0,"from":"№42стр.","spans":[{"start":0,"end":2,"font":{"bold":true}}]}),
            json!({"op":"patch_text","paragraph":0,"from":"№42стр.","text":"№32стр."}),
            json!({"op":"patch_text","paragraph":0,"from":"№42стр.","text":"X42X42Y"}),
            json!({"op":"patch_text","paragraph":0,"from":"№42стр.","text":"№42X42стр."}),
            json!({"op":"patch_text","paragraph":0,"from":"№42стр.","text":"№42стр.!", "fragments":[["№","№42"],["42",""],["стр.","стр.!"]]}),
        ] {
            assert!(
                patch(
                    &mut doc,
                    json!([
                        {"op":"patch_text","paragraph":1,"from":"Заказ 12","text":"Заказ 13"}, bad
                    ])
                )
                .is_err()
            );
            assert_eq!(doc.bytes(), &*original);
            assert_eq!(doc.revision(), 0);
        }
    }
    Ok(())
}

#[test]
fn mixed_run_keeps_inline_objects_once_and_in_their_original_style() -> Result<()> {
    for marker in [
        r#"<w:footnoteReference w:id="1"/>"#,
        r#"<w:endnoteReference w:id="1"/>"#,
        r#"<w:commentReference w:id="1"/>"#,
        "<w:lastRenderedPageBreak/>",
        r#"<w:drawing><ext:object xmlns:ext="urn:vendor"/></w:drawing>"#,
    ] {
        for (start, end) in [(0, 4), (1, 3)] {
            let run = r#"<w:r w:rsidR="01010101"><w:rPr><w:i/></w:rPr>"#;
            let mut doc = extended(
                false,
                &format!("<w:p>{run}<w:t>А📦</w:t>{marker}<w:t>БВ</w:t></w:r></w:p>"),
            )?;
            patch(
                &mut doc,
                json!([
                    {"op":"patch_format","paragraph":0,"from":"А📦БВ","spans":[{"start":start,"end":end,"font":{"color":"00AA44"}}]}
                ]),
            )?;
            let xml = part(doc.bytes(), "word/document.xml")?;
            assert_eq!(xml.matches(marker).count(), 1);
            assert!(xml.contains(&format!("📦</w:t></w:r>{run}{marker}</w:r>")));
            assert_eq!(xml.matches("00AA44").count(), 2);
            assert_eq!(doc.word()?.paragraph(0).unwrap().text(), "А📦БВ");
        }
    }
    Ok(())
}

#[test]
fn same_result_on_both_edges_keeps_distinct_field_codes() -> Result<()> {
    let extra = format!("<w:p>{SIMPLE}<w:r><w:t>/</w:t></w:r>{COMPLEX}</w:p>");
    let mut doc = extended(true, &extra)?;
    patch(
        &mut doc,
        json!([
            {"op":"patch_text","paragraph":0,"from":"42/42","text":"42 из 42"}
        ]),
    )?;
    let xml = part(doc.bytes(), "word/document.xml")?;
    assert!(xml.contains(&format!(
        r#"{SIMPLE}<w:r><w:t xml:space="preserve"> из </w:t></w:r>{COMPLEX}"#
    )));
    let saved = doc.snapshot();
    for invalid in ["142 из 42", "42 из 42!", "42 из 41"] {
        assert!(
            patch(
                &mut doc,
                json!([
                    {"op":"patch_text","paragraph":0,"from":"42 из 42","text":invalid}
                ])
            )
            .is_err()
        );
        assert_eq!(doc.bytes(), &*saved);
    }
    Ok(())
}

#[test]
fn incomplete_or_invisible_fields_block_surrounding_edits() -> Result<()> {
    for field in [
        r#"<w:fldSimple w:instr="PAGE"/>"#,
        r#"<w:r><w:fldChar w:fldCharType="begin"/></w:r>"#,
        r#"<w:r><w:fldChar w:fldCharType="begin"/><w:instrText>PAGE</w:instrText><w:fldChar w:fldCharType="separate"/><w:fldChar w:fldCharType="end"/></w:r>"#,
    ] {
        let mut doc = field_sample(false, field)?;
        let original = doc.snapshot();
        assert!(
            patch(
                &mut doc,
                json!([
                    {"op":"patch_text","paragraph":0,"from":"№стр.","text":"номер стр."}
                ])
            )
            .is_err()
        );
        assert_eq!(doc.bytes(), &*original);
    }
    Ok(())
}
