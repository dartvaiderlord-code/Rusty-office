use rusty_office::{Error, Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read, Write};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

// Independent minimal OPC packages, including Word extensions, fields,
// hyperlink relationships, cell formatting and a producer-owned payload.
fn sample(strict: bool) -> Result<Session> {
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
<w:p w14:paraId="12123434"><w:pPr><w:keepNext/></w:pPr><w:bookmarkStart w:id="1" w:name="item"/><w:r><w:rPr><w:b/></w:rPr><w:t>За</w:t><w:t>каз</w:t></w:r><w:bookmarkEnd w:id="1"/><w:r><w:rPr><w:i/></w:rPr><w:t xml:space="preserve"> 12</w:t></w:r></w:p>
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
