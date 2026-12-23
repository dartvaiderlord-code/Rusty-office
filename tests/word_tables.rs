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

fn properties(doc: &mut Session) -> Result<Value> {
    call(doc, json!({"op":"table_properties"}))
}

fn layout(doc: &mut Session, properties: Value) -> Result<()> {
    edit(
        doc,
        json!([{"op":"patch_table_properties","table":0,"properties":properties}]),
    )
}

fn names(node: roxmltree::Node<'_, '_>) -> Vec<String> {
    node.children()
        .filter(|n| n.is_element())
        .map(|n| n.tag_name().name().into())
        .collect()
}

#[test]
fn properties_example_is_ordered_reopenable_and_undoable() -> Result<()> {
    let mut doc = Session::new_word()?;
    call(
        &mut doc,
        serde_json::from_str(include_str!("../examples/word.json"))?,
    )?;
    let before = doc.snapshot();
    let revision = doc.revision();
    call(
        &mut doc,
        serde_json::from_str(include_str!("../examples/word-table-properties.json"))?,
    )?;
    assert_eq!(doc.revision(), revision + 1);
    let after = doc.snapshot();
    let mut reopened = Session::from_bytes(after.clone())?;
    let view = properties(&mut reopened)?;
    let table = &view[0];
    assert_eq!(table["align"], "center");
    assert_eq!(table["autofit"], false);
    assert_eq!(table["header"], true);
    assert_eq!(table["widths_cm"], json!([9.0, 5.0]));
    assert_eq!(table["heights_cm"], json!([1.2, 0.9, 0.0]));
    assert_eq!(table["height_rules"], json!(["exact", "at_least", "auto"]));
    assert_eq!(table["padding_cm"]["bottom"], 0.15);
    assert_eq!(table["borders"]["top"]["width_pt"], 1.5);
    assert_eq!(table["borders"]["inside_h"]["style"], "dashed");
    assert_eq!(table["borders"]["inside_v"]["style"], "dotted");
    let last = &table["cells"][3];
    assert_eq!(last["fill"], "FFF0D0");
    assert_eq!(last["padding_cm"]["right"], 0.4);
    assert_eq!(last["borders"]["top"]["style"], "none");
    assert_eq!(last["borders"]["bottom"]["width_pt"], 2.);
    assert_eq!(last["valign"], "center");
    assert_eq!(styles(&mut reopened)?[0]["header_fill"], "C7DFEF");
    let xml = part(&after, MAIN)?;
    let dom = roxmltree::Document::parse(&xml)?;
    let find = |name: &str| dom.descendants().find(|n| n.has_tag_name(name)).unwrap();
    assert_eq!(
        names(find("tblPr")),
        [
            "tblW",
            "jc",
            "tblBorders",
            "shd",
            "tblLayout",
            "tblCellMar",
            "tblLook"
        ]
    );
    assert_eq!(
        names(find("tblBorders")),
        ["top", "left", "bottom", "right", "insideH", "insideV"]
    );
    assert_eq!(
        names(find("tblCellMar")),
        ["top", "left", "bottom", "right"]
    );
    assert_eq!(names(find("trPr")), ["trHeight", "tblHeader"]);
    let last_tc = dom.descendants().rfind(|n| n.has_tag_name("tcPr")).unwrap();
    assert_eq!(
        names(last_tc),
        ["tcW", "tcBorders", "shd", "tcMar", "vAlign"]
    );
    assert!(xml.contains(r#"<w:tblHeader w:val="on"/>"#));
    assert!(xml.contains(r#"w:hRule="atLeast""#));
    assert!(xml.contains(r#"<w:jc w:val="right"/>"#));
    for name in [
        "word/styles.xml",
        "[Content_Types].xml",
        "word/_rels/document.xml.rels",
        "word/footer1.xml",
    ] {
        assert_eq!(part(&after, name)?, part(&before, name)?);
    }
    doc.undo()?;
    assert_eq!(doc.bytes(), &*before);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*after);
    Ok(())
}

#[test]
fn sparse_dimension_edits_keep_other_rows_and_individual_cell_widths() -> Result<()> {
    let mut doc = created()?;
    let before = properties(&mut doc)?;
    layout(
        &mut doc,
        json!({
            "widths_cm":[null,4.0],"heights_cm":[1.25,null,null,null],
            "height_rules":["exact",null,null,null],"padding_cm":{"left":0.0,"right":5.0},
            "cells":[{"row":2,"column":1,"width_cm":3.5,"valign":"bottom","padding_cm":{"top":0.3}}]
        }),
    )?;
    let first = properties(&mut doc)?;
    assert_eq!(first[0]["widths_cm"][0], before[0]["widths_cm"][0]);
    assert_eq!(first[0]["widths_cm"][1], 4.);
    assert_eq!(first[0]["cells"][0]["width_cm"], 3.5);
    assert_eq!(first[0]["padding_cm"]["right"], 5.);
    assert_eq!(first[1], before[1]);
    let rev = doc.revision();
    layout(
        &mut doc,
        json!({"widths_cm":[null,null],"padding_cm":{"right":5.0}}),
    )?;
    assert_eq!(doc.revision(), rev);
    layout(
        &mut doc,
        json!({
            "heights_cm":[null,1.4,null,null],"autofit":true,
            "cells":[{"row":2,"column":1,"width_cm":0,"padding_cm":{"left":0.2}}]
        }),
    )?;
    let view = properties(&mut doc)?;
    assert_eq!(view[0]["autofit"], true);
    assert_eq!(view[0]["heights_cm"], json!([1.25, 1.4, 0., 0.]));
    assert_eq!(
        view[0]["height_rules"],
        json!(["exact", "at_least", "auto", "auto"])
    );
    assert_eq!(
        view[0]["cells"][0]["padding_cm"],
        json!({"top":0.3,"left":0.2})
    );
    assert!(view[0]["cells"][0].get("width_cm").is_none());
    assert_eq!(view[0]["cells"][0]["valign"], "bottom");
    let xml = part(doc.bytes(), MAIN)?;
    assert!(xml.contains(r#"w:type="autofit""#));
    Ok(())
}

#[test]
fn strict_partial_updates_preserve_unselected_sides_and_cell_extensions() -> Result<()> {
    for strict in [false, true] {
        let mut doc = imported(
            strict,
            r#"<x:trPr><x:trHeight x:hRule="exact" x:val="720"/></x:trPr>"#,
        )?;
        let view = properties(&mut doc)?;
        assert_eq!(view[0]["widths_cm"][0], 5.08);
        assert_eq!(view[0]["heights_cm"][0], 1.27);
        assert_eq!(view[0]["cells"][0]["fill"], "AA0000");
        assert_eq!(view[0]["cells"][0]["borders"]["bottom"]["style"], "double");
        let before = doc.snapshot();
        layout(
            &mut doc,
            json!({
                "align":"right","autofit":false,"header":true,
                "borders":{"left":{"style":"single","width_pt":0.5,"color":"123456"}},
                "padding_cm":{"left":0.2,"right":0.4},
                "cells":[{"row":0,"column":0,"borders":{"right":{"style":"dashed","color":"2468AB","width_pt":2.25}}}]
            }),
        )?;
        let snapshot = doc.snapshot();
        let mut reopened = Session::from_bytes(snapshot.clone())?;
        assert_eq!(reopened.is_strict(), strict);
        let view = properties(&mut reopened)?;
        assert_eq!(view[0]["align"], "right");
        assert_eq!(view[0]["header"], true);
        assert_eq!(view[0]["padding_cm"]["right"], 0.4);
        assert_eq!(view[0]["borders"]["left"]["color"], "123456");
        assert_eq!(view[0]["cells"][0]["borders"]["right"]["width_pt"], 2.25);
        let xml = part(&snapshot, MAIN)?;
        let dom = roxmltree::Document::parse(&xml)?;
        let borders = dom
            .descendants()
            .find(|n| n.has_tag_name("tcBorders"))
            .unwrap();
        let expected = if strict { "end" } else { "right" };
        assert_eq!(names(borders), ["bottom", expected, "tl2br"]);
        assert!(xml.contains(&format!(r#"<x:jc x:val="{expected}"/>"#)));
        for literal in [
            r#"<x:bottom x:val="double" x:color="000000"/>"#,
            r#"<x:trHeight x:hRule="exact" x:val="720"/>"#,
            r#"<x:fldSimple x:instr="PAGE"><x:r><x:t>5</x:t></x:r></x:fldSimple>"#,
            r#"x:themeFill="accent1" u:token="preserved""#,
            r#"<x:tblLook x:val="0680" x:firstColumn="1" u:info="keep"/>"#,
        ] {
            assert!(xml.contains(literal), "missing {literal}: {xml}");
        }
        assert_eq!(
            part(&snapshot, "customXml/item1.xml")?,
            part(&before, "customXml/item1.xml")?
        );
    }
    Ok(())
}

#[test]
fn borders_and_alignment_override_the_palette_in_one_transaction() -> Result<()> {
    let mut doc = created()?;
    let all_off = json!({"top":{"style":"none"},"left":{"style":"none"},"bottom":{"style":"none"},
        "right":{"style":"none"},"inside_h":{"style":"none"},"inside_v":{"style":"none"}});
    edit(
        &mut doc,
        json!([
            {"op":"patch_table_properties","table":0,"properties":{"borders":all_off,"cells":[
                {"row":1,"column":1,"align":"right","borders":{"top":{"style":"double","width_pt":3,"color":"AA3040"}}}]}},
            {"op":"patch_cell_format","table":0,"row":1,"column":1,"from":"250","format":{"align":"left"},"spans":[{"start":0,"end":3,"font":{"italic":true}}]},
            {"op":"patch_table_style","table":0,"style":palette()},
            {"op":"patch_cell","table":0,"row":1,"column":1,"from":"20","text":"250"}
        ]),
    )?;
    let xml = part(doc.bytes(), MAIN)?;
    assert!(xml.contains(r#"<w:jc w:val="right"/>"#));
    assert!(xml.contains(r#"<w:i w:val="1"/>"#));
    assert!(xml.contains(r#"<w:t>250</w:t>"#));
    assert_eq!(
        properties(&mut doc)?[0]["cells"][0]["borders"]["top"]["style"],
        "double"
    );
    let mut expected = palette();
    expected["border"] = json!("none");
    assert_eq!(styles(&mut doc)?[0], expected);
    layout(
        &mut doc,
        json!({"borders":{"inside_h":{"style":"dotted","color":"554433","width_pt":1.25}}}),
    )?;
    assert_eq!(
        properties(&mut doc)?[0]["cells"][0]["borders"]["top"]["style"],
        "dotted"
    );
    assert_eq!(properties(&mut doc)?[0]["borders"]["top"]["style"], "none");
    layout(&mut doc, json!({"borders":all_off}))?;
    assert_eq!(styles(&mut doc)?[0], expected);
    assert!(!part(doc.bytes(), MAIN)?.contains("AA3040"));
    Ok(())
}

#[test]
fn invalid_properties_roll_back_text_and_table_edits() -> Result<()> {
    let mut doc = created()?;
    let before = doc.snapshot();
    let revision = doc.revision();
    let first = json!({"op":"patch_cell","table":0,"row":2,"column":0,"from":"Сок","text":"Вода"});
    for bad in [
        json!({"widths_cm":[1.0]}),
        json!({"widths_cm":[0,3.0]}),
        json!({"heights_cm":[0,-1,0,0]}),
        json!({"height_rules":["exact",null,null,null]}),
        json!({"align":"justify"}),
        json!({"padding_cm":{"top":5.1}}),
        json!({"padding_cm":{"inside_v":0.2}}),
        json!({"cells":[{"row":0,"column":2,"fill":"778899"}]}),
        json!({"cells":[{"row":0,"column":0,"fill":"invalid"}]}),
        json!({"cells":[{"row":0,"column":0,"valign":"justify"}]}),
        json!({"cells":[{"row":0,"column":0,"width_cm":56}]}),
        json!({"cells":[{"row":0,"column":0,"borders":{"inside_h":{"style":"none"}}}]}),
        json!({"cells":[{"row":0,"column":0,"fill":"000000"},{"row":0,"column":0,"valign":"top"}]}),
        json!({"borders":{"top":{"style":"thin"}}}),
        json!({"borders":{"top":{"style":"single","color":"1\"/>"}}}),
        json!({"borders":{"left":{"style":"dotted","width_pt":0.01}}}),
    ] {
        let result = edit(
            &mut doc,
            json!([first,{"op":"patch_table_properties","table":0,"properties":bad}]),
        );
        assert!(result.is_err(), "accepted {bad}");
        assert_eq!(doc.bytes(), &*before);
        assert_eq!(doc.revision(), revision);
    }
    let change = json!({"op":"patch_table_properties","table":0,"properties":{"autofit":false}});
    assert!(edit(&mut doc, json!([change, change])).is_err());
    Ok(())
}

#[test]
fn row_exceptions_follow_only_the_changed_table_properties() -> Result<()> {
    let extra = r#"<x:tblPrEx><x:jc x:val="left"/><x:tblBorders><x:top x:val="double"/><x:right x:val="dotted"/></x:tblBorders><x:tblCellMar><x:top x:type="dxa" x:w="30"/><x:left x:type="dxa" x:w="25"/></x:tblCellMar></x:tblPrEx>"#;
    let mut doc = imported(false, extra)?;
    layout(
        &mut doc,
        json!({"padding_cm":{"left":0.2},"align":"center","borders":{"top":{"style":"none"}}}),
    )?;
    let xml = part(doc.bytes(), MAIN)?;
    assert!(xml.contains(r#"<x:tblPrEx><x:tblBorders><x:right x:val="dotted"/></x:tblBorders><x:tblCellMar><x:top x:type="dxa" x:w="30"/></x:tblCellMar></x:tblPrEx>"#));
    assert_eq!(properties(&mut doc)?[0]["borders"]["top"]["style"], "none");
    assert_eq!(properties(&mut doc)?[0]["padding_cm"]["left"], 0.2);
    Ok(())
}

#[test]
fn unsafe_geometry_is_not_projected_or_rewritten() -> Result<()> {
    for markup in [
        r#"<x:trPr><x:gridBefore x:val="1"/></x:trPr>"#,
        r#"<x:trPr><x:del x:id="1" x:author="Office"/></x:trPr>"#,
        r#"<x:tblPrEx><x:tblPrExChange x:id="1" x:author="Office"><x:tblPrEx/></x:tblPrExChange></x:tblPrEx>"#,
    ] {
        let mut doc = imported(false, markup)?;
        let before = doc.snapshot();
        assert_eq!(properties(&mut doc)?, json!([null]));
        assert!(layout(&mut doc, json!({"widths_cm":[5.0],"header":true})).is_err());
        assert_eq!(doc.bytes(), &*before);
    }
    let mut doc = created()?;
    edit(
        &mut doc,
        json!([{"op":"merge","table":0,"from":[0,0],"to":[0,1]}]),
    )?;
    let before = doc.snapshot();
    assert!(properties(&mut doc)?[0].is_null());
    assert!(
        layout(
            &mut doc,
            json!({"cells":[{"row":0,"column":1,"fill":"AAAAAA"}]})
        )
        .is_err()
    );
    assert_eq!(doc.bytes(), &*before);
    Ok(())
}
