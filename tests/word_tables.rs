use rusty_office::{Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read, Write};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

const MAIN: &str = "word/document.xml";

fn call(doc: &mut Session, request: Value) -> Result<Value> {
    let reply = doc.request(&serde_json::to_vec(&request)?)?;
    Ok(serde_json::from_slice::<Value>(&reply)?["result"].take())
}

fn edit(doc: &mut Session, edits: Value) -> Result<()> {
    call(doc, json!({"op":"word","edits":edits}))?;
    Ok(())
}

fn styles(doc: &mut Session) -> Result<Value> {
    call(doc, json!({"op":"table_styles"}))
}

fn palette() -> Value {
    json!({"header":true,"banded":true,"header_fill":"C6D9EE","row_fill":"E3EEF7","fill":"FFFFFF","border":"607894"})
}

fn part(data: &[u8], name: &str) -> Result<String> {
    let mut pkg = ZipArchive::new(Cursor::new(data))?;
    let mut contents = String::new();
    pkg.by_name(name)?.read_to_string(&mut contents)?;
    Ok(contents)
}

fn created() -> Result<Session> {
    let mut doc = Session::new_word()?;
    edit(
        &mut doc,
        json!([
            {"op":"table","style":"TableGrid","rows":[["Товар","Цена"],["Чай","20"],["Сок","30"],["Кофе","40"]]},
            {"op":"table","rows":[["Новая"]]}
        ]),
    )?;
    Ok(doc)
}

#[test]
fn style_text_and_font_share_one_undo_unit() -> Result<()> {
    let mut doc = created()?;
    assert_eq!(styles(&mut doc)?, json!([null, null]));
    let before = doc.snapshot();
    let revision = doc.revision();
    edit(
        &mut doc,
        json!([
            {"op":"patch_table_style","table":0,"style":palette()},
            {"op":"patch_cell_format","table":0,"row":1,"column":1,"from":"250","spans":[{"start":1,"end":2,"font":{"bold":true}}]},
            {"op":"patch_cell","table":0,"row":1,"column":1,"from":"20","text":"250"}
        ]),
    )?;
    assert_eq!(doc.revision(), revision + 1);
    let after = doc.snapshot();
    let mut reopened = Session::from_bytes(after.clone())?;
    assert_eq!(styles(&mut reopened)?, json!([palette(), null]));
    assert_eq!(
        call(&mut reopened, json!({"op":"table","index":0}))?[1][1],
        "250"
    );
    let xml = part(&after, MAIN)?;
    assert!(xml.contains(r#"<w:tblStyle w:val="TableGrid"/>"#));
    assert!(xml.contains(r#"<w:b w:val="1"/>"#));
    assert_eq!(xml.matches("<w:tblHeader ").count(), 1);
    assert_eq!(xml.matches("C6D9EE").count(), 2);
    assert_eq!(xml.matches("E3EEF7").count(), 4);
    assert_eq!(xml.matches("607894").count(), 6);
    doc.undo()?;
    assert_eq!(doc.bytes(), &*before);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*after);
    Ok(())
}

#[test]
fn repeated_changes_replace_properties_and_disable_borders() -> Result<()> {
    let mut doc = created()?;
    let mut plain = palette();
    plain["header"] = json!(false);
    plain["banded"] = json!(false);
    plain["border"] = json!("none");
    for style in [palette(), plain] {
        edit(
            &mut doc,
            json!([
                {"op":"patch_table_style","table":0,"style":style},
                {"op":"patch_table_style","table":1,"style":palette()}
            ]),
        )?;
    }
    let xml = part(doc.bytes(), MAIN)?;
    let dom = roxmltree::Document::parse(&xml)?;
    let table = dom.descendants().find(|n| n.has_tag_name("tbl")).unwrap();
    let raw = &xml[table.range()];
    assert_eq!(raw.matches("<w:tblBorders>").count(), 1);
    assert_eq!(raw.matches("<w:tblLook ").count(), 1);
    assert_eq!(raw.matches("w:val=\"nil\"").count(), 6);
    assert_eq!(raw.matches("w:fill=\"FFFFFF\"").count(), 9);
    assert!(!raw.contains("C6D9EE") && !raw.contains("E3EEF7"));
    let values = styles(&mut doc)?;
    assert_eq!(values[0]["header"], false);
    assert_eq!(values[0]["banded"], false);
    assert_eq!(values[0]["border"], "none");
    assert_eq!(values[1]["header_fill"], "C6D9EE");
    Ok(())
}

// The source uses its own namespace prefix, non-empty properties, a table
// style ID, column widths, a field and vendor extensions.
fn imported(strict: bool, extra: &str) -> Result<Session> {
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
    let main = format!(
        r#"<x:document xmlns:x="{ns}" xmlns:u="urn:vendor" xmlns:w="urn:other"><x:body>
<x:tbl u:id="42"><x:tblPr><x:tblStyle x:val="Imported"/><x:tblW x:w="2880" x:type="dxa"/><x:tblLook x:val="0680" x:firstColumn="1" u:info="keep"/><x:tblCaption x:val="Итоги"/></x:tblPr>
<x:tblGrid><x:gridCol x:w="2880"/></x:tblGrid>
<x:tr>{extra}<x:tc><x:tcPr><x:tcW x:w="2880" x:type="dxa"/><x:tcBorders><x:bottom x:val="double" x:color="000000"/><x:tl2br x:val="dotted"/></x:tcBorders><x:shd x:val="clear" x:fill="AA0000" x:themeFill="accent1" u:token="preserved"/><x:vAlign x:val="center"/></x:tcPr>
<x:p><x:fldSimple x:instr="PAGE"><x:r><x:t>5</x:t></x:r></x:fldSimple></x:p></x:tc></x:tr>
<x:tr><x:trPr><x:tblHeader/></x:trPr><x:tc><x:tcPr/><x:p/></x:tc></x:tr>
<x:tr><x:tc><x:p><x:r><x:t>Итого</x:t></x:r></x:p></x:tc></x:tr>
</x:tbl><x:sectPr/></x:body></x:document>"#
    );
    let mut zip = ZipWriter::new(Cursor::new(Vec::new()));
    for (name, data) in [
        ("[Content_Types].xml", types),
        ("_rels/.rels", &root),
        (MAIN, &main),
        ("customXml/item1.xml", "<data>Оставить</data>"),
    ] {
        zip.start_file(name, SimpleFileOptions::default())?;
        zip.write_all(data.as_bytes())?;
    }
    Session::from_bytes(zip.finish()?.into_inner())
}

#[test]
fn imported_styles_keep_unrelated_xml_and_strict_dialect() -> Result<()> {
    for strict in [false, true] {
        let mut doc = imported(strict, "<x:trPr/>")?;
        assert_eq!(doc.is_strict(), strict);
        let before = doc.snapshot();
        assert_eq!(styles(&mut doc)?, json!([null]));
        edit(
            &mut doc,
            json!([{"op":"patch_table_style","table":0,"style":palette()}]),
        )?;
        assert_eq!(styles(&mut doc)?, json!([palette()]));
        let xml = part(doc.bytes(), MAIN)?;
        for literal in [
            r#"<x:tbl u:id="42">"#,
            r#"<x:tblStyle x:val="Imported"/>"#,
            r#"<x:tblCaption x:val="Итоги"/>"#,
            r#"<x:tcW x:w="2880" x:type="dxa"/>"#,
            r#"<x:vAlign x:val="center"/>"#,
            r#"<x:tl2br x:val="dotted"/>"#,
            r#"x:firstColumn="1" u:info="keep""#,
            r#"<x:fldSimple x:instr="PAGE"><x:r><x:t>5</x:t></x:r></x:fldSimple>"#,
            r#"<x:tblHeader x:val="off"/>"#,
            r#"<x:tblHeader x:val="on"/>"#,
        ] {
            assert!(xml.contains(literal), "missing {literal}: {xml}");
        }
        assert!(xml.contains(if strict { "<x:start " } else { "<x:left " }));
        assert_eq!(xml.matches("607894").count(), 7);
        assert!(!xml.contains("themeFill") && !xml.contains("AA0000"));
        for name in ["_rels/.rels", "customXml/item1.xml", "[Content_Types].xml"] {
            assert_eq!(part(doc.bytes(), name)?, part(&before, name)?);
        }
    }
    Ok(())
}

#[test]
fn rejected_table_styles_have_no_side_effects() -> Result<()> {
    let mut doc = created()?;
    let original = doc.snapshot();
    let revision = doc.revision();
    let first = json!({"op":"patch_cell","table":0,"row":2,"column":0,"from":"Сок","text":"Вода"});
    let one = json!({"op":"patch_table_style","table":0,"style":palette()});
    for bad in [
        ("fill", "#FF0000"),
        ("border", "none\"/><w:t>"),
        ("header_fill", ""),
        ("row_fill", "00000Z"),
        ("unrecognized", "000000"),
    ] {
        let mut value = one.clone();
        value["style"][bad.0] = json!(bad.1);
        assert!(edit(&mut doc, json!([first, value])).is_err());
    }
    assert!(edit(&mut doc, json!([one, one])).is_err());
    assert!(
        edit(
            &mut doc,
            json!([first,{"op":"patch_table_style","table":20,"style":palette()}])
        )
        .is_err()
    );
    assert_eq!(doc.bytes(), &*original);
    assert_eq!(doc.revision(), revision);
    Ok(())
}

#[test]
fn row_exceptions_keep_margins_and_duplicate_style_is_a_noop() -> Result<()> {
    let extra = r#"<x:tblPrEx><x:tblBorders><x:top x:val="double"/></x:tblBorders><x:shd x:val="clear" x:fill="FFFF00"/><x:tblCellMar><x:top x:type="dxa" x:w="30"/></x:tblCellMar></x:tblPrEx>"#;
    let mut doc = imported(false, extra)?;
    let changes = json!([{"op":"patch_table_style","table":0,"style":palette()}]);
    edit(&mut doc, changes.clone())?;
    let xml = part(doc.bytes(), MAIN)?;
    assert!(xml.contains(r#"<x:tblPrEx><x:tblCellMar><x:top x:type="dxa" x:w="30"/></x:tblCellMar></x:tblPrEx><x:trPr>"#));
    assert!(xml.contains(r#"u:token="preserved""#));
    assert_eq!(styles(&mut doc)?, json!([palette()]));
    let rev = doc.revision();
    let before = doc.snapshot();
    edit(&mut doc, changes.clone())?;
    assert_eq!(doc.bytes(), &*before);
    assert_eq!(doc.revision(), rev);
    let mut tracked = imported(
        false,
        r#"<x:trPr><x:ins x:id="1" x:author="Office"/></x:trPr>"#,
    )?;
    let source = tracked.snapshot();
    assert!(edit(&mut tracked, changes).is_err());
    assert_eq!(tracked.bytes(), &*source);
    Ok(())
}
