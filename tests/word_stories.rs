use rusty_office::{Error, Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read, Write};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

const NORMAL: &str = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
const STRICT: &str = "http://purl.oclc.org/ooxml/wordprocessingml/main";

fn fixture(strict: bool, signed: bool) -> Result<Session> {
    let (ns, rel) = if strict {
        (
            STRICT,
            "http://purl.oclc.org/ooxml/officeDocument/relationships",
        )
    } else {
        (
            NORMAL,
            "http://schemas.openxmlformats.org/officeDocument/2006/relationships",
        )
    };
    let mut pkg = ZipWriter::new(Cursor::new(Vec::new()));
    let mut parts = vec![
        ("[Content_Types].xml", r#"<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
        <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
        <Default Extension="xml" ContentType="application/xml"/>
        <Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>
        <Override PartName="/word/header1.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.header+xml"/>
        <Override PartName="/word/footer1.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.footer+xml"/>
        <Override PartName="/word/footnotes.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.footnotes+xml"/>
        <Override PartName="/word/endnotes.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.endnotes+xml"/>
        </Types>"#.to_string()),
        ("_rels/.rels", format!(r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
        <Relationship Id="rId1" Type="{rel}/officeDocument" Target="word/document.xml"/></Relationships>"#)),
        ("word/_rels/document.xml.rels", format!(r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
        <Relationship Id="a" Type="{rel}/header" Target="header1.xml"/>
        <Relationship Id="b" Type="{rel}/footer" Target="/word/footer1.xml"/>
        <Relationship Id="c" Type="{rel}/footnotes" Target="footnotes.xml"/>
        <Relationship Id="d" Type="{rel}/endnotes" Target="endnotes.xml"/>
        </Relationships>"#)),
        ("word/document.xml",format!(r#"<w:document xmlns:w="{ns}" xmlns:r="{rel}"><w:body>
        <w:p><w:r><w:t>Body</w:t></w:r></w:p>
        <w:p><w:pPr><w:sectPr><w:headerReference w:type="first" r:id="a"/><w:titlePg/></w:sectPr></w:pPr>
        <w:r><w:footnoteReference w:id="7"/></w:r><w:r><w:endnoteReference w:id="21"/></w:r></w:p>
        <w:sectPr><w:headerReference w:type="default" r:id="a"/><w:footerReference w:type="even" r:id="b"/></w:sectPr>
        </w:body></w:document>"#)),
        ("word/header1.xml", format!(r#"<w:hdr xmlns:w="{ns}" xmlns:x="urn:producer"><w:tbl><w:tr><w:tc><w:p>
        <w:r x:keep="yes"><w:rPr><w:b/></w:rPr><w:t>Order</w:t></w:r>
        <w:fldSimple w:instr="PAGE"><w:r><w:t>5</w:t></w:r></w:fldSimple>
        <w:sdt><w:sdtContent><w:r><w:t>Hidden</w:t></w:r></w:sdtContent></w:sdt>
        <w:ins w:id="9" w:author="A"><w:r><w:t>Revision</w:t></w:r></w:ins>
        </w:p></w:tc></w:tr></w:tbl></w:hdr>"#)),
        ("word/footer1.xml", format!(r#"<w:ftr xmlns:w="{ns}"><w:p>
        <w:r><w:t>Page</w:t><w:tab/><w:fldChar w:fldCharType="begin"/></w:r>
        <w:r><w:instrText>PAGE</w:instrText><w:fldChar w:fldCharType="separate"/><w:t>4</w:t></w:r>
        <w:r><w:fldChar w:fldCharType="end"/><w:t> / </w:t></w:r></w:p></w:ftr>"#)),
        ("word/footnotes.xml", format!(r#"<w:footnotes xmlns:w="{ns}">
        <w:footnote w:type="separator" w:id="-1"><w:p><w:r><w:separator/><w:t>Divider</w:t></w:r></w:p></w:footnote>
        <w:footnote w:id="7"><w:p><w:r><w:footnoteRef/></w:r><w:r><w:t>Источник</w:t></w:r></w:p></w:footnote>
        </w:footnotes>"#)),
        ("word/endnotes.xml", format!(r#"<w:endnotes xmlns:w="{ns}">
        <w:endnote w:id="21"><w:p><w:r><w:endnoteRef/></w:r><w:r><w:t>Итог</w:t></w:r></w:p></w:endnote>
        </w:endnotes>"#)),
        ("word/header2.xml",format!(r#"<w:hdr xmlns:w="{ns}"><w:p><w:r><w:t>Orphan</w:t></w:r></w:p></w:hdr>"#)),
    ];
    if signed {
        parts.push(("_xmlsignatures/sig1.xml", "<signature/>".into()));
    }
    for (name, data) in parts {
        pkg.start_file(name, SimpleFileOptions::default())?;
        pkg.write_all(data.as_bytes())?;
    }
    Session::from_bytes(pkg.finish()?.into_inner())
}

fn part(session: &Session, name: &str) -> Result<String> {
    let mut pkg = ZipArchive::new(Cursor::new(session.bytes()))?;
    let mut data = String::new();
    pkg.by_name(name)?.read_to_string(&mut data)?;
    Ok(data)
}

fn send(session: &mut Session, req: Value) -> Result<Value> {
    Ok(session.execute(serde_json::from_value(req)?)?["result"].take())
}

fn patch(name: &str, index: usize, from: &str, text: &str) -> Value {
    json!({"op":"patch_story","part":name,"index":index,"from":from,"text":text})
}

#[test]
fn edit_headers_footers_and_notes_with_original_fields_and_style() -> Result<()> {
    for strict in [true, false] {
        let mut doc = fixture(strict, false)?;
        let original = doc.snapshot();
        let data = send(&mut doc, json!({"op":"word_stories"}))?;
        let stories = data.as_array().unwrap();
        assert_eq!(stories.len(), 4);
        let story = |kind: &str| stories.iter().find(|s| s["kind"] == kind).unwrap();
        assert_eq!(
            story("header")["sections"],
            json!([{"section":0,"variant":"first"},{"section":1,"variant":"default"}])
        );
        assert_eq!(story("header")["fragments"].as_array().unwrap().len(), 1);
        assert_eq!(story("footer")["sections"][0]["variant"], "even");
        assert_eq!(story("footer")["fragments"][1]["index"], 2);
        assert_eq!(story("footnotes")["fragments"][0]["note_id"], 7);
        assert_eq!(story("endnotes")["fragments"][0]["note_id"], 21);
        let header = part(&doc, "word/header1.xml")?;
        let footer = part(&doc, "word/footer1.xml")?;
        let main = part(&doc, "word/document.xml")?;
        let rels = part(&doc, "word/_rels/document.xml.rels")?;
        send(
            &mut doc,
            json!({"op":"word","revision":0,"edits":[
                patch("word/header1.xml",0,"Order"," Заказ 🚀 <2> & "),
                patch("word/footer1.xml",0,"Page","Страница"),
                patch("word/footnotes.xml",1,"Источник","Книга"),
                patch("word/endnotes.xml",0,"Итог","Вывод"),
            ]}),
        )?;
        assert_eq!(
            part(&doc, "word/header1.xml")?,
            header.replace(
                "<w:t>Order",
                r#"<w:t xml:space="preserve"> Заказ 🚀 &lt;2&gt; &amp; "#
            )
        );
        assert_eq!(
            part(&doc, "word/footer1.xml")?,
            footer.replace("Page", "Страница")
        );
        assert_eq!(part(&doc, "word/document.xml")?, main);
        assert_eq!(part(&doc, "word/_rels/document.xml.rels")?, rels);
        let mut reopened = Session::from_bytes(doc.snapshot())?;
        assert!(part(&reopened, "word/footnotes.xml")?.contains("Книга"));
        assert!(part(&reopened, "word/endnotes.xml")?.contains("Вывод"));
        assert_eq!(
            send(&mut reopened, json!({"op":"word_stories"}))?,
            send(&mut doc, json!({"op":"word_stories"}))?
        );
        doc.undo()?;
        assert_eq!(doc.snapshot(), original);
        doc.redo()?;
        assert_eq!(doc.snapshot(), reopened.snapshot());
    }
    Ok(())
}

#[test]
fn reject_protected_or_stale_story_edits_atomically() -> Result<()> {
    let mut doc = fixture(false, false)?;
    let original = doc.snapshot();
    let valid = patch("word/header1.xml", 0, "Order", "New");
    for invalid in [
        valid.clone(),
        patch("word/header1.xml", 1, "5", "6"),
        patch("word/header1.xml", 2, "Hidden", "Shown"),
        patch("word/header1.xml", 3, "Revision", "Accepted"),
        patch("word/header2.xml", 0, "Orphan", "Other"),
        patch("word/footer1.xml", 1, "4", "9"),
        patch("word/footnotes.xml", 0, "Divider", "other"),
        patch("word/footnotes.xml", 1, "Источник", "x\ny"),
        patch("word/footer1.xml", 0, "Stale", "New"),
        patch("word/document.xml", 0, "Body", "New"),
    ] {
        assert!(send(&mut doc,json!({"op":"word","edits":[{"op":"patch_text","paragraph":0,"from":"Body","text":"Edited"},valid,invalid]})).is_err());
        assert_eq!(doc.snapshot(), original);
        assert_eq!(doc.revision(), 0);
    }
    let mut signed = fixture(false, true)?;
    assert!(send(&mut signed, json!({"op":"word","edits":[valid]})).is_err());
    let stale = patch("word/header1.xml", 0, "Invoice", "New");
    assert!(matches!(
        send(&mut doc, json!({"op":"word","edits":[stale]})),
        Err(Error::Conflict)
    ));
    send(
        &mut doc,
        json!({"op":"word","edits":[{"op":"patch_text","paragraph":0,"from":"Body","text":"Edited"},valid]}),
    )?;
    assert_eq!(doc.revision(), 1);
    assert!(part(&doc, "word/document.xml")?.contains("Edited"));
    assert!(part(&doc, "word/header1.xml")?.contains("New"));
    Ok(())
}

#[test]
fn keep_edited_stories_readable_and_retain_positions_after_clearing() -> Result<()> {
    let mut doc = fixture(false, false)?;
    let original = doc.snapshot();
    let oversized = patch("word/header1.xml", 0, "Order", &"x".repeat(4 << 20));
    assert!(send(&mut doc, json!({"op":"word","edits":[oversized]})).is_err());
    assert_eq!(doc.snapshot(), original);
    let clear = patch("word/footer1.xml", 0, "Page", "");
    send(&mut doc, json!({"op":"word","edits":[clear]}))?;
    let data = send(&mut doc, json!({"op":"word_stories"}))?;
    let footer = data
        .as_array()
        .unwrap()
        .iter()
        .find(|s| s["kind"] == "footer")
        .unwrap();
    assert_eq!(footer["fragments"].as_array().unwrap().len(), 1);
    assert_eq!(footer["fragments"][0]["index"], 2);
    let change = patch("word/footer1.xml", 2, " / ", " из ");
    send(&mut doc, json!({"op":"word","edits":[change]}))?;
    let xml = part(&doc, "word/footer1.xml")?;
    assert!(xml.contains(" из ") && xml.contains("<w:t>4</w:t>"));
    Ok(())
}
