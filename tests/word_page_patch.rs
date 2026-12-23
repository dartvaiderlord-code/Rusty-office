// Independent packages exercise the actual Word XML and package preservation,
// including Strict, custom prefixes and markup the editor cannot project.
use rusty_office::{Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read, Write};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

const MAIN: &str = "word/document.xml";
const CUSTOM: &str = r#"<x:pgSz x:w="9921" x:h="14173" x:code="119" u:kind="label"/>"#;
const MARGINS: &str = r#"<x:pgMar u:id="42" x:top="1111" x:right="2222" x:bottom="3333" x:left="4444" x:gutter="93" x:header="515" x:footer="641"/>"#;

fn imported(strict: bool, tail: &str) -> Result<Session> {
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
    let types = r#"<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/><Override PartName="/word/header1.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.header+xml"/></Types>"#;
    let root = format!(
        r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{rel}/officeDocument" Target="word/document.xml"/></Relationships>"#
    );
    let links = format!(
        r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId7" Type="{rel}/header" Target="header1.xml"/></Relationships>"#
    );
    let header = format!(
        r#"<x:hdr xmlns:x="{ns}"><x:p><x:fldSimple x:instr="PAGE"><x:r><x:t>5</x:t></x:r></x:fldSimple></x:p></x:hdr>"#
    );
    let xml = format!(
        r#"<x:document xmlns:x="{ns}" xmlns:u="urn:vendor" xmlns:w="urn:other" xmlns:r="{rel}"><x:body>
<x:p u:keep="true"><x:r><x:t>Заказ</x:t></x:r></x:p>
<x:p><x:fldSimple x:instr="DATE"><x:r><x:t>01.01.2026</x:t></x:r></x:fldSimple></x:p>
{tail}</x:body></x:document>"#
    );
    let mut pkg = ZipWriter::new(Cursor::new(Vec::new()));
    for (name, data) in [
        ("[Content_Types].xml", types),
        ("_rels/.rels", &root),
        (MAIN, &xml),
        ("word/header1.xml", &header),
        ("word/_rels/document.xml.rels", &links),
        ("customXml/item1.xml", "<data>Оставить</data>"),
    ] {
        pkg.start_file(name, SimpleFileOptions::default())?;
        pkg.write_all(data.as_bytes())?;
    }
    Session::from_bytes(pkg.finish()?.into_inner())
}

fn part(data: &[u8], name: &str) -> Result<String> {
    let mut pkg = ZipArchive::new(Cursor::new(data))?;
    let mut xml = String::new();
    pkg.by_name(name)?.read_to_string(&mut xml)?;
    Ok(xml)
}

fn patch(session: &mut Session, edits: Value) -> Result<()> {
    session.request(&serde_json::to_vec(&json!({"op":"word","edits":edits}))?)?;
    Ok(())
}

fn page(setup: Value) -> Value {
    json!({"op":"patch_page_setup","setup":setup})
}

fn margins() -> Value {
    json!({"left":25.4,"right":12.7,"top":6.35,"bottom":0})
}

#[test]
fn only_the_four_margins_change_in_an_imported_custom_section() -> Result<()> {
    let tail = format!(
        r#"<x:sectPr u:marker="keep"><x:headerReference x:type="default" r:id="rId7"/>{CUSTOM}{MARGINS}<x:pgBorders><x:top x:val="double"/></x:pgBorders><x:cols x:num="2" x:space="300"/><x:titlePg/></x:sectPr>"#
    );
    for strict in [false, true] {
        let mut doc = imported(strict, &tail)?;
        let before = doc.snapshot();
        let change = page(json!({"section":0,"margins_mm":margins()}));
        patch(&mut doc, json!([change]))?;
        assert_eq!(doc.revision(), 1);
        let expected = part(&before, MAIN)?
            .replace("1111", "360")
            .replace("2222", "720")
            .replace("3333", "0")
            .replace("4444", "1440");
        assert_eq!(part(doc.bytes(), MAIN)?, expected);
        for name in [
            "[Content_Types].xml",
            "_rels/.rels",
            "word/header1.xml",
            "word/_rels/document.xml.rels",
            "customXml/item1.xml",
        ] {
            assert_eq!(part(doc.bytes(), name)?, part(&before, name)?);
        }
        let after = doc.snapshot();
        let mut opened = Session::from_bytes(after.clone())?;
        assert_eq!(opened.is_strict(), strict);
        patch(&mut opened, json!([change]))?;
        assert_eq!(opened.revision(), 0);
        doc.undo()?;
        assert_eq!(doc.bytes(), &*before);
        doc.redo()?;
        assert_eq!(doc.bytes(), &*after);
    }
    Ok(())
}

#[test]
fn orientation_swaps_custom_dimensions_and_paper_is_opt_in() -> Result<()> {
    let mut doc = imported(false, &format!("<x:sectPr>{CUSTOM}{MARGINS}</x:sectPr>"))?;
    patch(
        &mut doc,
        json!([
            {"op":"patch_text","paragraph":0,"from":"Заказ","text":"Счёт"},
            page(json!({"orientation":"landscape"}))
        ]),
    )?;
    let xml = part(doc.bytes(), MAIN)?;
    assert!(xml.contains("<x:t>Счёт</x:t>") && xml.contains(MARGINS));
    assert!(
        xml.contains(r#"x:orient="landscape" x:w="14173" x:h="9921" x:code="119" u:kind="label""#)
    );
    patch(&mut doc, json!([page(json!({"paper":"letter"}))]))?;
    let xml = part(doc.bytes(), MAIN)?;
    assert!(
        xml.contains(r#"x:orient="landscape" x:w="15840" x:h="12240" x:code="1" u:kind="label""#)
    );
    assert!(xml.contains(MARGINS));
    patch(&mut doc, json!([page(json!({"orientation":"portrait"}))]))?;
    let xml = part(doc.bytes(), MAIN)?;
    assert!(xml.contains(r#"x:orient="portrait" x:w="12240" x:h="15840""#));
    assert!(xml.contains(MARGINS));
    Ok(())
}

#[test]
fn absent_section_or_geometry_is_created_once_and_in_schema_order() -> Result<()> {
    for tail in [
        "",
        "<x:sectPr/>",
        r#"<x:sectPr u:flag="ok"><x:type x:val="continuous"/><x:cols x:num="2"/></x:sectPr>"#,
    ] {
        let mut doc = imported(false, tail)?;
        patch(&mut doc, json!([page(json!({"margins_mm":margins()}))]))?;
        let first = part(doc.bytes(), MAIN)?;
        assert!(!first.contains("pgSz"));
        assert!(
            first.contains(r#"x:header="720""#)
                && first.contains(r#"x:footer="720""#)
                && first.contains(r#"x:gutter="0""#)
        );
        patch(
            &mut doc,
            json!([page(json!({"paper":"a4","orientation":"landscape"}))]),
        )?;
        let xml = part(doc.bytes(), MAIN)?;
        for tag in ["<x:sectPr", "<x:pgSz", "<x:pgMar"] {
            assert_eq!(xml.matches(tag).count(), 1);
        }
        let size = xml.find("<x:pgSz").unwrap();
        let margins = xml.find("<x:pgMar").unwrap();
        assert!(size < margins);
        assert!(xml.contains(r#"x:w="16838""#) && xml.contains(r#"x:h="11906""#));
        if tail.contains("cols") {
            assert!(xml.find("<x:type").unwrap() < size && margins < xml.find("<x:cols").unwrap());
            assert!(xml.contains(r#"u:flag="ok""#));
        }
    }
    Ok(())
}

#[test]
fn ambiguous_sections_and_unsupported_edits_leave_the_entire_batch_intact() -> Result<()> {
    let text = json!({"op":"patch_text","paragraph":0,"from":"Заказ","text":"Другая строка"});
    let change = page(json!({"margins_mm":margins()}));
    for tail in [
        "<x:p><x:pPr><x:sectPr/></x:pPr></x:p><x:sectPr/>",
        "<x:p><x:pPr><x:sectPr/></x:pPr></x:p>",
        "<x:sectPr><x:pgMar/><x:pgMar/></x:sectPr>",
        "<x:sectPr><x:pgSz/><x:pgSz/></x:sectPr>",
        "<x:sectPr><x:sectPrChange x:id='9' x:author='Author'><x:sectPr/></x:sectPrChange></x:sectPr>",
        "<x:sectPr><x:pgSz x:w='8000'/></x:sectPr>",
    ] {
        let mut doc = imported(false, tail)?;
        let before = doc.snapshot();
        assert!(patch(&mut doc, json!([text, change])).is_err(), "{tail}");
        assert_eq!(doc.revision(), 0);
        assert_eq!(doc.bytes(), &*before);
    }
    let mut doc = imported(false, &format!("<x:sectPr>{CUSTOM}{MARGINS}</x:sectPr>"))?;
    let before = doc.snapshot();
    for bad in [
        json!({}),
        json!({"section":1,"paper":"a4"}),
        json!({"paper":"b1"}),
        json!({"margins_mm":{"left":-1,"right":0,"top":0,"bottom":0}}),
        json!({"margins_mm":{"left":150,"right":30,"top":1,"bottom":1}}),
        json!({"paper":"a4","start_number":7}),
        json!({"columns":2}),
    ] {
        assert!(patch(&mut doc, json!([text, page(bad)])).is_err());
    }
    assert!(patch(&mut doc, json!([change, change])).is_err());
    assert_eq!(doc.revision(), 0);
    assert_eq!(doc.bytes(), &*before);
    Ok(())
}

#[test]
fn logical_margin_names_and_decimal_custom_dimensions_survive_rotation() -> Result<()> {
    let logical = MARGINS
        .replace("x:left", "x:start")
        .replace("x:right", "x:end");
    let mut doc = imported(
        true,
        &format!(r#"<x:sectPr><x:pgSz x:w="9921.4" x:h="14172.8"/>{logical}</x:sectPr>"#),
    )?;
    patch(
        &mut doc,
        json!([page(
            json!({"margins_mm":margins(),"orientation":"landscape"})
        )]),
    )?;
    let xml = part(doc.bytes(), MAIN)?;
    assert!(xml.contains(r#"x:w="14172.8" x:h="9921.4""#));
    assert!(xml.contains(r#"x:start="1440""#) && xml.contains(r#"x:end="720""#));
    assert!(!xml.contains("x:left=") && !xml.contains("x:right="));
    let mut opened = Session::from_bytes(doc.snapshot())?;
    let sections = opened.request(br#"{"op":"sections"}"#)?;
    let page = &serde_json::from_slice::<Value>(&sections)?["result"][0];
    assert_eq!(page["orientation"], "landscape");
    assert_eq!(page["margins_mm"]["left"], 25.4);
    assert_eq!(page["margins_mm"]["right"], 12.7);
    Ok(())
}

#[test]
fn native_page_setup_keeps_start_number_columns_and_header_story() -> Result<()> {
    let mut doc = Session::new_word()?;
    patch(
        &mut doc,
        json!([
            {"op":"page_setup","setup":{"paper":"a4","start_number":5,"columns":2,"column_gap_mm":6.35,"different_first_page":true}},
            {"op":"header","text":"Смета"},
            {"op":"paragraph","text":"Материалы"}
        ]),
    )?;
    let source = doc.snapshot();
    patch(
        &mut doc,
        json!([page(
            json!({"orientation":"landscape","paper":"letter","margins_mm":margins()})
        )]),
    )?;
    let mut opened = Session::from_bytes(doc.snapshot())?;
    assert_eq!(
        part(opened.bytes(), "word/header1.xml")?,
        part(&source, "word/header1.xml")?
    );
    let response = opened.request(br#"{"op":"sections"}"#)?;
    let page = &serde_json::from_slice::<Value>(&response)?["result"][0];
    assert_eq!(page["width_mm"], 279.4);
    assert_eq!(page["height_mm"], 215.9);
    assert_eq!(page["start_number"], 5);
    assert_eq!(page["columns"], 2);
    assert_eq!(page["column_gap_mm"], 6.35);
    assert_eq!(page["different_first_page"], true);
    assert_eq!(page["margins_mm"]["top"], 6.35);
    assert_eq!(page["margins_mm"]["bottom"], 0.);
    Ok(())
}

#[test]
fn custom_paper_works_for_creation_and_import_without_a_stale_printer_code() -> Result<()> {
    for op in ["page_setup", "patch_page_setup"] {
        let mut doc = if op == "page_setup" {
            Session::new_word()?
        } else {
            imported(true, &format!("<x:sectPr>{CUSTOM}{MARGINS}</x:sectPr>"))?
        };
        let request = |setup: Value| json!([{"op":op,"setup":setup}]);
        let size = json!({"width":185,"height":255});
        let before = doc.snapshot();
        for bad in [
            json!({"paper":"a4","custom_mm":size}),
            json!({"custom_mm":{"width":255,"height":185}}),
            json!({"custom_mm":{"width":185,"height":559}}),
            json!({"custom_mm":{"width":0,"height":255}}),
            json!({"custom_mm":{"width":185}}),
            json!({"custom_mm":{"width":120,"height":150},"margins_mm":{"left":80,"right":40,"top":0,"bottom":0}}),
        ] {
            assert!(patch(&mut doc, request(bad)).is_err());
            assert_eq!(doc.bytes(), &*before);
        }

        patch(&mut doc, request(json!({"custom_mm":size})))?;
        for (width, height) in [(185., 255.), (255., 185.)] {
            if width > height {
                patch(&mut doc, request(json!({"orientation":"landscape"})))?;
            }
            let mut reopened = Session::from_bytes(doc.snapshot())?;
            let response = reopened.request(br#"{"op":"sections"}"#)?;
            let info = &serde_json::from_slice::<Value>(&response)?["result"][0];
            assert!((info["width_mm"].as_f64().unwrap() - width).abs() < 0.02);
            assert!((info["height_mm"].as_f64().unwrap() - height).abs() < 0.02);
            if op == "patch_page_setup" {
                let xml = part(doc.bytes(), MAIN)?;
                assert!(!xml.contains("x:code="));
                assert!(xml.contains(MARGINS));
                assert!(xml.contains(r#"u:kind="label""#));
            }
        }
        let square = json!({"width":150, "height":150});
        patch(
            &mut doc,
            request(json!({"custom_mm":square,"orientation":"landscape"})),
        )?;
    }
    Ok(())
}
