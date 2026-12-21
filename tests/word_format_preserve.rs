use rusty_office::{Error, Format, Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read, Write};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

const NORMAL: &str = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
const STRICT: &str = "http://purl.oclc.org/ooxml/wordprocessingml/main";

fn sample(strict: bool, macros: bool) -> Result<Session> {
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
    let links = format!(
        r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId9" Type="{rel}/hyperlink" Target="https://example.org/" TargetMode="External"/></Relationships>"#
    );
    let main = format!(
        r#"<w:document xmlns:w="{ns}" xmlns:r="{rel}" xmlns:ext="urn:vendor">
<w:body>
<w:p ext:marker="keep"><w:pPr><w:pStyle w:val="Heading2"/><w:spacing w:after="120" w:beforeLines="30"/><w:ind w:firstLine="99"/><w:jc w:val="center"/></w:pPr>
<w:bookmarkStart w:id="1" w:name="contact"/><w:r><w:rPr><w:rFonts w:asciiTheme="majorAscii" w:hint="default"/><w:b/><w:color w:val="112233" w:themeColor="accent1"/><w:lang w:val="ru-RU"/></w:rPr><w:t>Я📦 абв</w:t></w:r>
<w:bookmarkEnd w:id="1"/><w:hyperlink r:id="rId9"><w:r><w:t>Сайт</w:t></w:r></w:hyperlink></w:p>
<w:p><w:r><w:t>А</w:t><w:tab/><w:t>БВ</w:t></w:r></w:p>
<w:tbl><w:tblPr/><w:tblGrid><w:gridCol w:w="2000"/></w:tblGrid><w:tr><w:tc><w:tcPr><w:shd w:val="clear" w:fill="C0FFEE"/></w:tcPr><w:p><w:r><w:rPr/><w:t>99</w:t></w:r></w:p></w:tc></w:tr></w:tbl>
<w:p/><w:p><w:fldSimple w:instr="PAGE"><w:r><w:t>2</w:t></w:r></w:fldSimple></w:p>
<w:p><w:hyperlink r:id="rId9"><w:r><w:t>Ещё</w:t></w:r></w:hyperlink></w:p>
<w:sectPr/></w:body></w:document>"#
    );
    let mut pkg = ZipWriter::new(Cursor::new(Vec::new()));
    for (name, data) in [
        ("[Content_Types].xml", types.as_str()),
        ("_rels/.rels", &root),
        ("word/_rels/document.xml.rels", &links),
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

#[test]
fn inline_format_keeps_foreign_markup_links_and_other_parts() -> Result<()> {
    for (strict, macros) in [(false, false), (true, false), (false, true)] {
        let ns = if strict { STRICT } else { NORMAL };
        let mut doc = sample(strict, macros)?;
        let original = doc.snapshot();
        patch(
            &mut doc,
            json!([
                {"op":"patch_format","paragraph":0,"from":"Я📦 абвСайт",
                 "style":"Heading1","page_break":true,"format":{"align":"left","keep_next":true,"line_spacing":1.5,"first_line_pt":-6.0,"before_pt":10},
                 "spans":[{"start":1,"end":3,"font":{"family":"A&B","bold":false,"color":"123456","underline":true,"points":11.5}},
                          {"start":5,"end":8,"font":{"italic":true}}]},
                {"op":"patch_format","paragraph":1,"from":"А\tБВ","spans":[{"start":1,"end":3,"font":{"highlight":"yellow"}}]},
                {"op":"patch_format","paragraph":2,"from":"","format":{"keep_together":true}}
            ]),
        )?;
        let data = doc.snapshot();
        let body = part(&data, "word/document.xml")?;
        let xml = std::str::from_utf8(&body).unwrap();
        let dom = roxmltree::Document::parse(xml)?;
        assert!(xml.contains(r#"ext:marker="keep""#));
        assert!(xml.contains(r#"<w:bookmarkStart w:id="1" w:name="contact"/>"#));
        assert!(xml.contains(r#"<w:hyperlink r:id="rId9">"#));
        assert!(xml.contains(r#"<w:shd w:val="clear" w:fill="C0FFEE"/>"#));
        let p = dom
            .descendants()
            .find(|n| n.has_tag_name((ns, "pPr")))
            .unwrap();
        let tags: Vec<_> = p
            .children()
            .filter(|n| n.is_element())
            .map(|n| n.tag_name().name())
            .collect();
        assert_eq!(
            tags,
            [
                "pStyle",
                "keepNext",
                "pageBreakBefore",
                "spacing",
                "ind",
                "jc"
            ]
        );
        let field = |tag: &str, key: &str| {
            p.children()
                .find(|n| n.has_tag_name((ns, tag)))
                .unwrap()
                .attribute((ns, key))
        };
        assert_eq!(
            field("jc", "val"),
            Some(if strict { "start" } else { "left" })
        );
        assert_eq!(field("spacing", "after"), Some("120"));
        assert_eq!(field("spacing", "before"), Some("200"));
        assert_eq!(field("spacing", "beforeLines"), None);
        assert_eq!(field("spacing", "line"), Some("360"));
        assert_eq!(field("ind", "firstLine"), None);
        assert_eq!(field("ind", "hanging"), Some("120"));
        let runs: Vec<_> = dom
            .descendants()
            .filter(|n| n.has_tag_name((ns, "r")))
            .collect();
        let selected = &xml[runs[1].range()];
        assert!(selected.contains(r#"<w:t xml:space="preserve">📦 </w:t>"#));
        assert!(selected.contains(r#"w:ascii="A&amp;B""#));
        assert!(selected.contains(r#"w:hint="default""#));
        assert!(selected.contains(r#"<w:b w:val="0"/>"#));
        assert!(selected.contains(r#"<w:sz w:val="23"/>"#));
        assert!(!selected.contains("Theme") && !selected.contains("themeColor"));
        assert_eq!(xml.matches("<w:tab/>").count(), 1);
        assert_eq!(xml.matches("<w:i ").count(), 2);
        for name in [
            "_rels/.rels",
            "word/_rels/document.xml.rels",
            "[Content_Types].xml",
            "customXml/item1.xml",
        ] {
            assert_eq!(part(&data, name)?, part(&original, name)?);
        }
        let reopened = Session::from_bytes(data.clone())?;
        assert_eq!(reopened.is_strict(), strict);
        if macros {
            assert_eq!(reopened.format(), Format::Docm);
            assert_eq!(
                part(&data, "word/vbaProject.bin")?,
                part(&original, "word/vbaProject.bin")?
            );
        }
        doc.undo()?;
        assert_eq!(doc.bytes(), &*original);
        doc.redo()?;
        assert_eq!(doc.bytes(), &*data);
    }
    Ok(())
}

#[test]
fn formatting_and_text_share_one_guarded_transaction() -> Result<()> {
    let mut doc = sample(false, false)?;
    let original = doc.snapshot();
    let edit = json!({"op":"patch_cell","table":0,"row":0,"column":0,"from":"99","text":"780"});
    let format = json!({"op":"patch_cell_format","table":0,"row":0,"column":0,"from":"780","spans":[{"start":0,"end":3,"font":{"bold":true}}]});
    assert!(matches!(
        patch(&mut doc, json!([format])),
        Err(Error::Conflict)
    ));
    for bad in [
        json!({"op":"patch_format","paragraph":3,"from":"2","page_break":true}),
        json!({"op":"patch_format","paragraph":2,"from":"","format":{"line_spacing":-10}}),
        json!({"op":"patch_format","paragraph":1,"from":"А\tБВ","spans":[{"start":2,"end":5,"font":{"bold":true}}]}),
        json!({"op":"patch_format","paragraph":1,"from":"А\tБВ","spans":[{"start":0,"end":3,"font":{"bold":true}},{"start":1,"end":2,"font":{"italic":true}}]}),
        json!({"op":"patch_format","paragraph":1,"from":"А\tБВ","spans":[{"start":0,"end":2,"font":{"color":"red"}}]}),
    ] {
        assert!(patch(&mut doc, json!([edit, bad])).is_err());
        assert_eq!(doc.bytes(), &*original);
        assert_eq!(doc.revision(), 0);
    }
    patch(&mut doc, json!([format, edit]))?;
    let buf = part(doc.bytes(), "word/document.xml")?;
    let xml = std::str::from_utf8(&buf).unwrap();
    assert!(xml.contains(r#"<w:rPr><w:b w:val="1"/><w:bCs w:val="1"/></w:rPr><w:t>780</w:t>"#));
    assert_eq!(doc.revision(), 1);
    doc.undo()?;
    assert_eq!(doc.bytes(), &*original);
    Ok(())
}

#[test]
fn edits_on_both_sides_of_an_inline_picture_preserve_the_drawing() -> Result<()> {
    let mut doc = Session::new_word()?;
    patch(
        &mut doc,
        json!([
            {"op":"paragraph","text":"А","font":{"bold":true}},
            {"op":"append_run","paragraph":0,"text":"Б","font":{"italic":true}}
        ]),
    )?;
    let png = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=";
    doc.request(&serde_json::to_vec(
        &json!({"op":"insert_pictures","pictures":[
            {"paragraph":0,"run":1,"png":png,"width_px":48,"height_px":36}
        ]}),
    )?)?;
    let original = doc.snapshot();
    let source = part(&original, "word/document.xml")?;
    let before = std::str::from_utf8(&source).unwrap();
    let start = before.find("<w:drawing>").unwrap();
    let end = before.find("</w:drawing>").unwrap() + "</w:drawing>".len();
    let drawing = &before[start..end];
    patch(
        &mut doc,
        json!([
            {"op":"patch_text","paragraph":0,"from":"АБ","text":"СлеваСправа",
                "fragments":[["А","Слева"],["Б","Справа"]]},
            {"op":"patch_format","paragraph":0,"from":"СлеваСправа",
                "spans":[{"start":0,"end":11,"font":{"color":"BB9911"}}]}
        ]),
    )?;
    let saved = doc.snapshot();
    let output = part(&saved, "word/document.xml")?;
    let xml = std::str::from_utf8(&output).unwrap();
    let offset = xml.find(drawing).unwrap();
    assert!(xml.find("Слева").unwrap() < offset);
    assert!(xml.find("Справа").unwrap() > offset);
    assert_eq!(xml.matches("BB9911").count(), 2);
    for name in [
        "word/media/rusty1.png",
        "word/_rels/document.xml.rels",
        "[Content_Types].xml",
    ] {
        assert_eq!(part(&saved, name)?, part(&original, name)?);
    }
    let reopened = Session::from_bytes(saved)?;
    assert_eq!(reopened.format(), Format::Docx);
    doc.undo()?;
    assert_eq!(doc.bytes(), &*original);
    Ok(())
}

#[test]
fn guarded_external_links_use_distinct_relationships_and_keep_markup() -> Result<()> {
    for (strict, macros) in [(false, false), (true, false), (false, true)] {
        let ns = if strict { STRICT } else { NORMAL };
        let mut doc = sample(strict, macros)?;
        let original = doc.snapshot();
        patch(
            &mut doc,
            json!([
                {"op":"patch_link","paragraph":0,"from":"Я📦 абвСайт","start":6,"end":10,
                 "expected_url":"https://example.org/","url":"mailto:test@example.org?subject=Hello"},
                {"op":"patch_link","paragraph":0,"from":"Я📦 абвСайт","start":1,"end":5,
                 "url":"https://example.org/item?a=1&b=2"},
                {"op":"patch_format","paragraph":0,"from":"Я📦 абвСайт",
                 "spans":[{"start":2,"end":4,"font":{"italic":true}}]}
            ]),
        )?;
        let data = doc.snapshot();
        let body = part(&data, "word/document.xml")?;
        let xml = std::str::from_utf8(&body).unwrap();
        let dom = roxmltree::Document::parse(xml)?;
        let labels: Vec<String> = dom
            .descendants()
            .filter(|n| n.has_tag_name((ns, "hyperlink")))
            .map(|n| {
                n.descendants()
                    .filter(|v| v.has_tag_name((ns, "t")))
                    .filter_map(|t| t.text())
                    .collect()
            })
            .collect();
        assert_eq!(labels, ["📦 аб", "Сайт", "Ещё"]);
        assert!(xml.contains(r#"<w:bookmarkEnd w:id="1"/>"#));
        assert!(xml.contains(r#"ext:marker="keep""#));
        let links = part(&data, "word/_rels/document.xml.rels")?;
        let rels = std::str::from_utf8(&links).unwrap();
        assert!(rels.contains(r#"Target="https://example.org/""#));
        assert!(rels.contains("https://example.org/item?a=1&amp;b=2"));
        assert!(rels.contains("mailto:test@example.org?subject=Hello"));
        assert_eq!(rels.matches("TargetMode=\"External\"").count(), 3);
        if strict {
            assert!(!rels.contains("schemas.openxmlformats.org/officeDocument"));
        }
        for name in ["_rels/.rels", "[Content_Types].xml", "customXml/item1.xml"] {
            assert_eq!(part(&data, name)?, part(&original, name)?);
        }
        let mut copy = Session::from_bytes(data.clone())?;
        patch(
            &mut copy,
            json!([
                {"op":"patch_link","paragraph":0,"from":"Я📦 абвСайт","start":1,"end":5,
                 "expected_url":"https://example.org/item?a=1&b=2","url":null},
                {"op":"patch_link","paragraph":4,"from":"Ещё","start":0,"end":3,"url":null}
            ]),
        )?;
        let after = part(copy.bytes(), "word/_rels/document.xml.rels")?;
        let rels = std::str::from_utf8(&after).unwrap();
        assert_eq!(rels.matches("TargetMode=\"External\"").count(), 1);
        assert!(rels.contains("mailto:"));
        copy.undo()?;
        assert_eq!(copy.bytes(), &*data);
        doc.undo()?;
        assert_eq!(doc.bytes(), &*original);
    }
    Ok(())
}

#[test]
fn bad_link_or_stale_target_cannot_commit_other_edits() -> Result<()> {
    let mut doc = sample(false, false)?;
    let source = doc.snapshot();
    let text = json!({"op":"patch_cell","table":0,"row":0,"column":0,"from":"99","text":"78"});
    let link = json!({"op":"patch_link","paragraph":0,"from":"Я📦 абвСайт","start":6,"end":10,
        "expected_url":"https://example.org/","url":"https://example.net/"});
    for url in [
        "file:///tmp/a",
        "javascript:void(0)",
        "custom:action",
        "http://",
        "https://user:pass@example.org",
        "https://example.org/%G0",
        "mailto:test@example.org?subject=%0dBAD",
        "https://example.org/a b",
    ] {
        let mut bad = link.clone();
        bad["url"] = json!(url);
        assert!(patch(&mut doc, json!([text, bad])).is_err());
    }
    let mut stale = link.clone();
    stale["expected_url"] = json!("https://old.invalid/");
    assert!(matches!(
        patch(&mut doc, json!([text, stale])),
        Err(Error::Conflict)
    ));
    let mut partial = link.clone();
    partial["end"] = json!(9);
    assert!(patch(&mut doc, json!([text, partial])).is_err());
    assert!(patch(&mut doc, json!([text, link, link])).is_err());
    assert_eq!(doc.bytes(), &*source);
    assert_eq!(doc.revision(), 0);
    Ok(())
}
