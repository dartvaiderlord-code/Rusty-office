use rusty_office::{Error, Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read, Write};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

const NORMAL: &str = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
const STRICT: &str = "http://purl.oclc.org/ooxml/wordprocessingml/main";

fn sample(body: &str, strict: bool, signed: bool) -> Result<Session> {
    let (ns, rels, mime) = if strict {
        (
            STRICT,
            "http://purl.oclc.org/ooxml/officeDocument/relationships",
            "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml",
        )
    } else {
        (
            NORMAL,
            "http://schemas.openxmlformats.org/officeDocument/2006/relationships",
            "application/vnd.ms-word.document.macroEnabled.main+xml",
        )
    };
    let types = format!(
        r#"<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Default Extension="bin" ContentType="application/vnd.ms-office.vbaProject"/><Override PartName="/word/document.xml" ContentType="{mime}"/></Types>"#
    );
    let root = format!(
        r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{rels}/officeDocument" Target="word/document.xml"/></Relationships>"#
    );
    let main = format!(
        r#"<w:document xmlns:w="{ns}" xmlns:x="urn:vendor"><w:body>{body}<w:sectPr/></w:body></w:document>"#
    );
    let mut pkg = ZipWriter::new(Cursor::new(Vec::new()));
    for (name, data) in [
        ("[Content_Types].xml", &types),
        ("_rels/.rels", &root),
        ("word/document.xml", &main),
    ] {
        pkg.start_file(name, SimpleFileOptions::default())?;
        pkg.write_all(data.as_bytes())?;
    }
    if !strict {
        pkg.start_file("word/vbaProject.bin", SimpleFileOptions::default())?;
        pkg.write_all(b"unchanged")?;
    }
    if signed {
        pkg.start_file("_xmlsignatures/sig1.xml", SimpleFileOptions::default())?;
        pkg.write_all(b"<signature/>")?;
    }
    Session::from_bytes(pkg.finish()?.into_inner())
}

fn part(session: &Session, name: &str) -> Result<String> {
    let mut pkg = ZipArchive::new(Cursor::new(session.bytes()))?;
    let mut data = String::new();
    pkg.by_name(name)?.read_to_string(&mut data)?;
    Ok(data)
}

fn text(doc: &Session) -> Result<String> {
    let xml = part(doc, "word/document.xml")?;
    let dom = roxmltree::Document::parse(&xml)?;
    Ok(dom
        .descendants()
        .filter(|n| n.has_tag_name("t"))
        .filter_map(|n| n.text())
        .collect())
}

fn send(doc: &mut Session, req: Value) -> Result<Value> {
    Ok(doc.execute(serde_json::from_value(req)?)?["result"].take())
}

#[test]
fn track_replace_splits_styled_runs_by_scalar_preserving_the_package() -> Result<()> {
    for strict in [false, true] {
        let mut doc = sample(
            r#"<w:p x:keep="yes"><w:pPr><w:jc w:val="center"/></w:pPr><w:r><w:rPr><w:b/></w:rPr><w:t>Я🚀</w:t></w:r><w:r><w:rPr><w:i/></w:rPr><w:t>пример</w:t></w:r></w:p>"#,
            strict,
            false,
        )?;
        let original = doc.snapshot();
        let change = json!({"op":"track_change","revision":0,"change":{
            "paragraph":0,"from":"Я🚀пример","start":1,"end":4,
            "author":"Анна & \"Joe\"","text":" <новое> "
        }});
        let list = send(&mut doc, change.clone())?;
        assert_eq!(list[0]["text"], "🚀пр");
        assert_eq!(list[0]["kind"], "delete");
        assert_eq!(list[1]["kind"], "insert");
        assert_eq!(list[1]["text"], " <новое> ");
        assert_eq!(list[1]["author"], "Анна & \"Joe\"");
        assert_eq!(list[1]["supported"], true);
        assert_ne!(list[0]["id"], list[1]["id"]);
        assert!(matches!(send(&mut doc, change), Err(Error::Conflict)));
        let mut reopened = Session::from_bytes(doc.snapshot())?;
        assert_eq!(send(&mut reopened, json!({"op":"review_changes"}))?, list);
        send(
            &mut reopened,
            json!({"op":"review_decision","accept":false}),
        )?;
        assert_eq!(text(&reopened)?, "Я🚀пример");
        let xml = part(&reopened, "word/document.xml")?;
        assert!(xml.contains(r#"x:keep="yes""#));
        assert!(xml.contains("<w:b/>") && xml.contains("<w:i/>"));
        assert!(!xml.contains("delText"));
        assert!(xml.contains(if strict { STRICT } else { NORMAL }));
        let rest = send(
            &mut doc,
            json!({"op":"review_decision","revision":1,"id":list[0]["id"],"accept":true}),
        )?;
        assert_eq!(rest, json!([list[1]]));
        assert_eq!(doc.review_decision(None, true)?, json!([]));
        assert_eq!(text(&doc)?, "Я <новое> имер");
        if !strict {
            assert_eq!(part(&doc, "word/vbaProject.bin")?, "unchanged");
        }
        doc.undo()?;
        doc.undo()?;
        doc.undo()?;
        assert_eq!(doc.snapshot(), original);
        doc.redo()?;
        assert_eq!(doc.review_changes()?, list);
    }
    Ok(())
}

#[test]
fn review_imported_revisions_including_tabs_and_original_whitespace() -> Result<()> {
    let mut doc = sample(
        r#"<w:p/><w:p><w:del w:author="O" w:id="0" w:date="2025-03-01T10:00:00Z"><w:r><w:delText xml:space="preserve"> delText </w:delText><w:tab/><w:delText>2</w:delText></w:r></w:del><w:ins w:id="12" w:author="A"><w:r><w:t>3</w:t></w:r></w:ins></w:p>"#,
        false,
        false,
    )?;
    let records = doc.review_changes()?;
    assert_eq!(records[0]["paragraph"], 1);
    assert_eq!(records[0]["date"], "2025-03-01T10:00:00Z");
    assert_eq!(records[0]["text"], " delText \t2");
    let snapshot = doc.snapshot();
    assert!(matches!(
        doc.review_decision(Some(45), false),
        Err(Error::Conflict)
    ));
    assert_eq!(doc.snapshot(), snapshot);
    doc.review_decision(Some(12), false)?;
    doc.review_decision(Some(0), false)?;
    let xml = part(&doc, "word/document.xml")?;
    assert!(xml.contains(r#"<w:t xml:space="preserve"> delText </w:t><w:tab/><w:t>2</w:t>"#));
    assert_eq!(doc.review_changes()?, json!([]));
    Ok(())
}

#[test]
fn insertion_and_deletion_validate_before_commit() -> Result<()> {
    let mut doc = sample("<w:p/><w:p><w:r><w:t>abc</w:t></w:r></w:p>", false, false)?;
    let original = doc.snapshot();
    for (from, start, end, value) in [
        ("wrong", 0, 0, "x"),
        ("abc", 2, 1, ""),
        ("abc", 3, 4, "x"),
        ("abc", 1, 2, "b"),
        ("abc", 0, 0, "\n"),
    ] {
        assert!(
            send(
                &mut doc,
                json!({"op":"track_change","change":{
                    "paragraph":1,"from":from,"start":start,"end":end,"text":value,"author":"A"
                }})
            )
            .is_err()
        );
    }
    assert_eq!(doc.snapshot(), original);
    assert_eq!(doc.revision(), 0);
    send(
        &mut doc,
        json!({"op":"track_change","change":{
            "paragraph":0,"from":"","start":0,"end":0,"text":"yes","author":"A"
        }}),
    )?;
    let list = send(
        &mut doc,
        json!({"op":"track_change","change":{
            "paragraph":1,"from":"abc","start":1,"end":2,"text":"","author":"B"
        }}),
    )?;
    assert_eq!(list.as_array().unwrap().len(), 2);
    doc.review_decision(None, true)?;
    assert_eq!(text(&doc)?, "yesac");
    Ok(())
}

#[test]
fn unsupported_or_ambiguous_decisions_are_atomic() -> Result<()> {
    let ins = r#"<w:ins w:id="7" w:author="A"><w:r><w:t>OK</w:t></w:r></w:ins>"#;
    let mut doc = sample(
        &format!(
            r#"<w:p>{ins}</w:p><w:p><w:pPr><w:rPr><w:del w:id="8" w:author="A"/></w:rPr></w:pPr></w:p>"#
        ),
        false,
        false,
    )?;
    let original = doc.snapshot();
    assert_eq!(doc.review_changes()?[1]["supported"], false);
    assert!(doc.review_decision(None, true).is_err());
    assert_eq!(doc.snapshot(), original);
    doc.review_decision(Some(7), true)?;
    assert_eq!(doc.review_changes()?[0]["id"], 8);
    let mut duplicate = sample(&format!("<w:p>{ins}{ins}</w:p>"), false, false)?;
    assert!(duplicate.review_decision(Some(7), true).is_err());
    let mut signed = sample(&format!("<w:p>{ins}</w:p>"), false, true)?;
    assert_eq!(signed.review_changes()?[0]["text"], "OK");
    assert!(signed.review_decision(None, true).is_err());
    Ok(())
}

#[test]
fn empty_styled_run_survives_insertion_and_rejection() -> Result<()> {
    let source = r#"<w:p><w:r><w:rPr><w:i/></w:rPr><w:t/></w:r></w:p>"#;
    let mut doc = sample(source, false, false)?;
    let before = part(&doc, "word/document.xml")?;
    let list = send(
        &mut doc,
        json!({"op":"track_change","change":{
            "paragraph":0,"from":"","start":0,"end":0,"text":"🌿","author":"A"
        }}),
    )?;
    assert_eq!(list[0]["text"], "🌿");
    doc.review_decision(None, false)?;
    assert_eq!(part(&doc, "word/document.xml")?, before);
    Ok(())
}

#[test]
fn several_text_nodes_in_one_run_and_selection_at_the_end() -> Result<()> {
    let source = r#"<w:p><w:r><w:t>abc</w:t><w:t>def</w:t></w:r></w:p>"#;
    let mut doc = sample(source, true, false)?;
    let before = part(&doc, "word/document.xml")?;
    send(
        &mut doc,
        json!({"op":"track_change","change":{
            "paragraph":0,"from":"abcdef","start":6,"end":6,"text":"!","author":"A"
        }}),
    )?;
    doc.review_decision(None, false)?;
    assert_eq!(part(&doc, "word/document.xml")?, before);
    send(
        &mut doc,
        json!({"op":"track_change","change":{
            "paragraph":0,"from":"abcdef","start":2,"end":4,"text":"*","author":"A"
        }}),
    )?;
    doc.review_decision(None, true)?;
    assert_eq!(text(&doc)?, "ab*ef");
    Ok(())
}

#[test]
fn markers_survive_and_plain_text_mode_refuses_mixed_runs() -> Result<()> {
    let source = r#"<w:p><w:r><w:t>abc</w:t></w:r><w:bookmarkStart w:id="1" w:name="code"/><w:r><w:t>def</w:t></w:r><w:bookmarkEnd w:id="1"/></w:p><w:p><w:r><w:t>one</w:t></w:r><w:r><w:rPr><w:i/></w:rPr><w:t>two</w:t></w:r></w:p>"#;
    let mut doc = sample(source, false, false)?;
    let before = doc.snapshot();
    let mut change = json!({"op":"track_change","change":{
        "paragraph":0,"from":"abcdef","start":1,"end":5,"text":"W","author":"A"
    }});
    assert!(send(&mut doc, change.clone()).is_err());
    let single = json!({"op":"track_change","change":{
        "paragraph":1,"from":"onetwo","start":2,"end":4,
        "text":"W","author":"A","single_run":true
    }});
    assert!(send(&mut doc, single).is_err());
    assert_eq!(doc.snapshot(), before);
    change["change"]["start"] = json!(3);
    let list = send(&mut doc, change)?;
    assert_ne!(list[0]["id"], 1);
    doc.review_decision(None, true)?;
    assert_eq!(text(&doc)?, "abcWfonetwo");
    let xml = part(&doc, "word/document.xml")?;
    assert!(xml.contains(r#"<w:bookmarkStart w:id="1" w:name="code"/>"#));
    assert!(xml.contains(r#"<w:bookmarkEnd w:id="1"/>"#));
    Ok(())
}

#[test]
fn table_cell_change_and_field_protection() -> Result<()> {
    let source = r#"<w:tbl><w:tblPr/><w:tblGrid><w:gridCol w:w="1000"/></w:tblGrid><w:tr><w:tc><w:tcPr/><w:p><w:del w:author="A" w:id="4"><w:r><w:delText>keep</w:delText></w:r></w:del></w:p></w:tc></w:tr></w:tbl>
    <w:p><w:r><w:fldChar w:fldCharType="begin"/></w:r><w:r><w:instrText>PAGE</w:instrText></w:r><w:r><w:fldChar w:fldCharType="separate"/></w:r><w:ins w:id="5" w:author="A"><w:r><w:t>2</w:t></w:r></w:ins><w:r><w:fldChar w:fldCharType="end"/></w:r></w:p>"#;
    let mut doc = sample(source, false, false)?;
    let list = doc.review_changes()?;
    assert_eq!(list[0]["paragraph"], Value::Null);
    assert_eq!(list[0]["supported"], true);
    assert_eq!(list[1]["supported"], false);
    assert!(doc.review_decision(None, false).is_err());
    doc.review_decision(Some(4), false)?;
    assert_eq!(text(&doc)?, "keep2");
    Ok(())
}
