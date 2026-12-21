use rusty_office::{Error, Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read, Write};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

fn fixture(strict: bool, macros: bool, threaded: bool) -> Result<Session> {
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
    let kind = if macros {
        "application/vnd.ms-word.document.macroEnabled.main+xml"
    } else {
        "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"
    };
    let types = format!(
        r#"<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Default Extension="bin" ContentType="application/vnd.ms-office.vbaProject"/><Override PartName="/word/document.xml" ContentType="{kind}"/></Types>"#
    );
    let root = format!(
        r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{rel}/officeDocument" Target="word/document.xml"/></Relationships>"#
    );
    let main = format!(
        r#"<w:document xmlns:w="{ns}" xmlns:r="{rel}" xmlns:other="urn:custom"><w:body>
<w:p other:marker="keep"><w:r><w:rPr><w:b/></w:rPr><w:t>Я📦 абвг</w:t></w:r></w:p>
<w:p><w:r><w:t>Web</w:t></w:r></w:p><w:sectPr/></w:body></w:document>"#
    );
    let mut pkg = ZipWriter::new(Cursor::new(Vec::new()));
    for (name, data) in [
        ("[Content_Types].xml", types.as_str()),
        ("_rels/.rels", &root),
        ("word/document.xml", &main),
        ("customXml/item1.xml", "<data>Оставить</data>"),
    ] {
        pkg.start_file(name, SimpleFileOptions::default())?;
        pkg.write_all(data.as_bytes())?;
    }
    if macros {
        pkg.start_file("word/vbaProject.bin", SimpleFileOptions::default())?;
        pkg.write_all(&[0, 1, 2, 3, 255])?;
    }
    if threaded {
        pkg.start_file("word/commentsExtended.xml", SimpleFileOptions::default())?;
        pkg.write_all(br#"<w15:commentsEx xmlns:w15="http://schemas.microsoft.com/office/word/2012/wordml"><w15:commentEx w15:paraId="00000002" w15:paraIdParent="00000001"/></w15:commentsEx>"#)?;
    }
    Session::from_bytes(pkg.finish()?.into_inner())
}

fn part(data: &[u8], name: &str) -> Result<Vec<u8>> {
    let mut zip = ZipArchive::new(Cursor::new(data))?;
    let mut buffer = Vec::new();
    zip.by_name(name)?.read_to_end(&mut buffer)?;
    Ok(buffer)
}

fn patch(doc: &mut Session, edits: Value) -> Result<()> {
    doc.request(&serde_json::to_vec(&json!({"op":"word","edits":edits}))?)?;
    Ok(())
}

fn add() -> Value {
    json!({"op":"patch_comment","paragraph":0,"from":"Я📦 абвг","start":1,"end":6,
           "author":"Анна","text":"А & Б","id":13})
}

fn remove() -> Value {
    json!({"op":"patch_comment","paragraph":0,"from":"Я📦 абвг","start":1,"end":6,
           "expected_text":"А & Б","text":null,"id":13})
}

#[test]
fn comment_roundtrip_with_unicode_and_formatting_preserves_other_parts() -> Result<()> {
    for (strict, macros) in [(false, false), (true, false), (false, true)] {
        let mut doc = fixture(strict, macros, false)?;
        let original = doc.snapshot();
        patch(
            &mut doc,
            json!([add(),{"op":"patch_format","paragraph":0,"from":"Я📦 абвг",
                "spans":[{"start":2,"end":5,"font":{"italic":true}}]}]),
        )?;
        let data = doc.snapshot();
        for name in ["_rels/.rels", "customXml/item1.xml"] {
            assert_eq!(part(&data, name)?, part(&original, name)?);
        }
        if macros {
            assert_eq!(part(&data, "word/vbaProject.bin")?, [0, 1, 2, 3, 255]);
        }
        let rels = part(&data, "word/_rels/document.xml.rels")?;
        let rel_xml = std::str::from_utf8(&rels).unwrap();
        assert_eq!(rel_xml.contains("purl.oclc.org"), strict);
        assert!(rel_xml.contains("/comments\""));
        let xml = part(&data, "word/document.xml")?;
        let body = std::str::from_utf8(&xml).unwrap();
        assert!(body.contains("other:marker=\"keep\""));
        assert!(body.find("commentRangeStart").unwrap() < body.find('📦').unwrap());
        assert!(body.find("commentRangeEnd").unwrap() < body.find('г').unwrap());
        assert!(body.contains("w:commentReference"));
        let mut copy = Session::from_bytes(data.clone())?;
        let query = serde_json::to_vec(&json!({"op":"comments"}))?;
        let items: Value = serde_json::from_slice(&copy.request(&query)?)?;
        assert_eq!(items["result"][0]["id"], 13);
        assert_eq!(items["result"][0]["author"], "Анна");
        assert_eq!(items["result"][0]["text"], "А & Б");
        let mut update = remove();
        update["text"] = json!("Исправлено <да>");
        patch(&mut copy, json!([update]))?;
        assert_eq!(part(copy.bytes(), "word/document.xml")?, xml);
        let mut deletion = remove();
        deletion["expected_text"] = json!("Исправлено <да>");
        patch(&mut copy, json!([deletion]))?;
        assert_eq!(copy.word()?.comments().len(), 0);
        let clean = part(copy.bytes(), "word/document.xml")?;
        assert!(!std::str::from_utf8(&clean).unwrap().contains("comment"));
        copy.undo()?;
        copy.undo()?;
        assert_eq!(copy.bytes(), &*data);
        doc.undo()?;
        assert_eq!(doc.bytes(), &*original);
    }
    Ok(())
}

#[test]
fn comments_and_links_share_relationships_without_overwrites() -> Result<()> {
    let mut doc = fixture(false, false, false)?;
    patch(
        &mut doc,
        json!([add(),{"op":"patch_link","paragraph":1,"from":"Web","start":0,"end":3,"url":"https://example.org/"}]),
    )?;
    let links = part(doc.bytes(), "word/_rels/document.xml.rels")?;
    let rels = std::str::from_utf8(&links).unwrap();
    assert!(rels.contains("https://example.org/") && rels.contains("/comments\""));
    let mut second = add();
    second["start"] = json!(0);
    second["end"] = json!(1);
    second.as_object_mut().unwrap().remove("id");
    patch(&mut doc, json!([second]))?;
    patch(&mut doc, json!([remove()]))?;
    assert_eq!(doc.word()?.comments().len(), 1);
    assert_eq!(part(doc.bytes(), "word/_rels/document.xml.rels")?, links);
    Ok(())
}

#[test]
fn stale_comment_and_threaded_deletion_are_atomic() -> Result<()> {
    for threaded in [false, true] {
        let mut doc = fixture(false, false, threaded)?;
        patch(&mut doc, json!([add()]))?;
        let saved = doc.snapshot();
        let other = json!({"op":"patch_text","paragraph":1,"from":"Web","text":"Сайт"});
        if threaded {
            assert!(patch(&mut doc, json!([other, remove()])).is_err());
        } else {
            for field in ["expected_text", "from", "start", "end", "id"] {
                let mut stale = remove();
                stale[field] = match field {
                    "start" => json!(2),
                    "end" => json!(5),
                    "id" => json!(12),
                    _ => json!("устарело"),
                };
                assert!(matches!(
                    patch(&mut doc, json!([other, stale])),
                    Err(Error::Conflict)
                ));
            }
        }
        assert!(patch(&mut doc, json!([add()])).is_err());
        let mut missing = remove();
        missing.as_object_mut().unwrap().remove("text");
        assert!(patch(&mut doc, json!([missing])).is_err());
        assert_eq!(doc.bytes(), &*saved);
        assert_eq!(doc.revision(), 1);
    }
    Ok(())
}
