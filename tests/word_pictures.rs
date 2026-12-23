use base64::{Engine as _, engine::general_purpose::STANDARD};
use rusty_office::{Error, Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read};

const PNG: &str =
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=";
const W: &str = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
const WP: &str = "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing";
const R: &str = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";

fn picture(paragraph: usize, run: usize, width: u32) -> Value {
    json!({"paragraph":paragraph,"run":run,"png":PNG,"width_px":width,"height_px":80})
}

fn request(doc: &mut Session, body: Value) -> Result<Value> {
    let reply = doc.request(&serde_json::to_vec(&body)?)?;
    Ok(serde_json::from_slice::<Value>(&reply)?["result"].take())
}

fn sample() -> Result<Session> {
    let mut doc = Session::new_word()?;
    request(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"paragraph","text":"А","font":{"bold":true}},
            {"op":"append_run","paragraph":0,"text":"Б","font":{"italic":true}},
            {"op":"table","rows":[["Текст в таблице"]]},
            {"op":"paragraph","text":""},
            {"op":"footer","text":"Нижний колонтитул"}
        ]}),
    )?;
    Ok(doc)
}

#[test]
fn picture_positions_relationships_and_undo() -> Result<()> {
    let mut doc = sample()?;
    let original = doc.snapshot();
    let count = request(
        &mut doc,
        json!({"op":"insert_pictures","pictures":[
            picture(0, 1000, 10), picture(0, 0, 20), picture(0, 1, 30),
            picture(0, 1, 40), picture(1, 0, 50)
        ]}),
    )?;
    assert_eq!(count, 5);
    let edited = doc.snapshot();
    let mut reopened = Session::from_bytes(edited.clone())?;
    assert_eq!(
        reopened.word()?.footer_text().as_deref(),
        Some("Нижний колонтитул")
    );
    assert_eq!(
        reopened
            .word()?
            .table(0)
            .unwrap()
            .cell(0, 0)
            .unwrap()
            .text(),
        "Текст в таблице"
    );
    let mut zip = zip::ZipArchive::new(Cursor::new(edited.as_ref()))?;
    let mut xml = String::new();
    zip.by_name("word/document.xml")?.read_to_string(&mut xml)?;
    let document = roxmltree::Document::parse(&xml)?;
    let sequence: Vec<_> = document
        .descendants()
        .filter_map(|n| {
            if n.has_tag_name((WP, "extent")) {
                assert_eq!(n.attribute("cy"), Some("762000"));
                n.attribute("cx")
                    .map(|v| (v.parse::<u32>().unwrap() / 9525).to_string())
            } else if n.has_tag_name((W, "t")) {
                n.text().map(str::to_owned)
            } else {
                None
            }
        })
        .collect();
    assert_eq!(
        sequence,
        ["20", "А", "30", "40", "Б", "10", "Текст в таблице", "50"]
    );
    let mut relationships = String::new();
    zip.by_name("word/_rels/document.xml.rels")?
        .read_to_string(&mut relationships)?;
    let rels = roxmltree::Document::parse(&relationships)?;
    let mut types = String::new();
    zip.by_name("[Content_Types].xml")?
        .read_to_string(&mut types)?;
    let types = roxmltree::Document::parse(&types)?;
    let mut ids = std::collections::HashSet::new();
    for rid in document
        .descendants()
        .filter_map(|n| n.attribute((R, "embed")))
    {
        assert!(ids.insert(rid));
        let rel = rels
            .descendants()
            .find(|n| n.attribute("Id") == Some(rid))
            .unwrap();
        assert_eq!(rel.attribute("TargetMode"), None);
        assert!(rel.attribute("Type").unwrap().ends_with("/image"));
        let path = format!("word/{}", rel.attribute("Target").unwrap());
        assert!(types.descendants().any(|n| n.attribute("PartName")
            == Some(format!("/{path}").as_str())
            && n.attribute("ContentType") == Some("image/png")));
        let mut bytes = vec![];
        zip.by_name(&path)?.read_to_end(&mut bytes)?;
        assert_eq!(bytes, STANDARD.decode(PNG).unwrap());
    }
    assert_eq!(ids.len(), 5);
    doc.undo()?;
    assert_eq!(doc.bytes(), &*original);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*edited);
    request(
        &mut reopened,
        json!({"op":"insert_pictures","pictures":[picture(0, 0, 60)]}),
    )?;
    let mut second = zip::ZipArchive::new(Cursor::new(reopened.bytes()))?;
    assert_eq!(second.len(), zip.len() + 1);
    let mut original_picture = vec![];
    second
        .by_name("word/media/rusty1.png")?
        .read_to_end(&mut original_picture)?;
    assert_eq!(original_picture, STANDARD.decode(PNG).unwrap());
    Ok(())
}

#[test]
fn invalid_picture_batch_rolls_back() -> Result<()> {
    let mut doc = sample()?;
    let source = doc.snapshot();
    let revision = doc.revision();
    let good = picture(0, 1, 100);
    let mut external = good.clone();
    external["png"] = json!("https://example.org/picture.png");
    let mut broken = STANDARD.decode(PNG).unwrap();
    broken[43] ^= 0x80;
    let mut damaged = good.clone();
    damaged["png"] = json!(STANDARD.encode(broken));
    for bad in [
        external,
        damaged,
        picture(2, 0, 100),
        picture(0, 0, 0),
        picture(0, 0, 4097),
    ] {
        assert!(
            request(
                &mut doc,
                json!({"op":"insert_pictures","pictures":[good,bad]})
            )
            .is_err()
        );
    }
    for pictures in [vec![], vec![good.clone(); 257]] {
        assert!(
            request(
                &mut doc,
                json!({"op":"insert_pictures","pictures":pictures})
            )
            .is_err()
        );
    }
    assert!(matches!(
        request(
            &mut doc,
            json!({"op":"insert_pictures","revision":0,"pictures":[good]})
        ),
        Err(Error::Conflict)
    ));
    assert_eq!(doc.bytes(), &*source);
    assert_eq!(doc.revision(), revision);
    let mut excel = Session::new_excel(&[])?;
    assert!(
        request(
            &mut excel,
            json!({"op":"insert_pictures","pictures":[good]})
        )
        .is_err()
    );
    Ok(())
}

fn resize(offset: usize, old: u32, width: f64, height: f64) -> Value {
    json!({"op":"patch_picture_size","paragraph":0,"offset":offset,
        "from_width_px":old,"from_height_px":80,"width_px":width,"height_px":height})
}

fn part(data: &[u8], name: &str) -> Result<Vec<u8>> {
    let mut pkg = zip::ZipArchive::new(Cursor::new(data))?;
    let mut bytes = Vec::new();
    pkg.by_name(name)?.read_to_end(&mut bytes)?;
    Ok(bytes)
}

#[test]
fn guarded_resize_keeps_image_data_and_original_relationships() -> Result<()> {
    let mut doc = sample()?;
    request(
        &mut doc,
        json!({"op":"insert_pictures","pictures":[picture(0,1,100),picture(0,1,70)]}),
    )?;
    let original = doc.snapshot();
    let revision = doc.revision();
    request(
        &mut doc,
        json!({"op":"word","edits":[resize(1,100,150.5,120.),resize(1,70,90.,81.)]}),
    )?;
    assert_eq!(doc.revision(), revision + 1);
    let saved = doc.snapshot();
    let main = "word/document.xml";
    let before = String::from_utf8(part(&original, main)?).unwrap();
    let after = String::from_utf8(part(&saved, main)?).unwrap();
    let expected = before
        .replace(r#"cx="952500" cy="762000""#, r#"cx="1433513" cy="1143000""#)
        .replace(r#"cx="666750" cy="762000""#, r#"cx="857250" cy="771525""#);
    assert_eq!(after, expected);
    assert_eq!(after.matches("1433513").count(), 2);
    for name in [
        "word/media/rusty1.png",
        "word/media/rusty2.png",
        "word/_rels/document.xml.rels",
        "[Content_Types].xml",
    ] {
        assert_eq!(part(&original, name)?, part(&saved, name)?);
    }
    doc.undo()?;
    assert_eq!(doc.bytes(), &*original);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*saved);
    Ok(())
}

#[test]
fn picture_offsets_use_original_unicode_text_before_guarded_edits() -> Result<()> {
    let mut doc = Session::new_word()?;
    request(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"paragraph","text":"А📦"},
            {"op":"append_run","paragraph":0,"text":"Б"}
        ]}),
    )?;
    request(
        &mut doc,
        json!({"op":"insert_pictures","pictures":[picture(0,1,100)]}),
    )?;
    request(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"patch_text","paragraph":0,"from":"А📦Б","text":"Склад📦Б","fragments":[["А📦","Склад📦"],["Б","Б"]]},
            resize(2,100,120.,90.),
            {"op":"patch_format","paragraph":0,"from":"Склад📦Б","spans":[{"start":6,"end":7,"font":{"italic":true}}]}
        ]}),
    )?;
    let xml = String::from_utf8(part(doc.bytes(), "word/document.xml")?).unwrap();
    let image = xml.find("<w:drawing>").unwrap();
    assert!(xml.find("Склад📦").unwrap() < image);
    assert!(image < xml.find(">Б<").unwrap());
    assert_eq!(xml.matches(r#"cx="1143000" cy="857250""#).count(), 2);
    assert_eq!(
        Session::from_bytes(doc.snapshot())?
            .word()?
            .paragraph(0)
            .unwrap()
            .text(),
        "Склад📦Б"
    );
    Ok(())
}

#[test]
fn stale_ambiguous_and_invalid_resizes_are_atomic() -> Result<()> {
    let mut doc = sample()?;
    request(
        &mut doc,
        json!({"op":"insert_pictures","pictures":[picture(0,1,100),picture(0,1,100),picture(0,0,40)]}),
    )?;
    let original = doc.snapshot();
    let revision = doc.revision();
    let first = resize(0, 40, 70., 70.);
    for bad in [
        resize(1, 100, 130., 90.),
        resize(2, 100, 130., 90.),
        resize(0, 41, 20., 10.),
        resize(1, 100, 0., 20.),
        resize(1, 100, 50., 4097.),
        first.clone(),
    ] {
        assert!(request(&mut doc, json!({"op":"word","edits":[first,bad]})).is_err());
        assert_eq!(doc.bytes(), &*original);
        assert_eq!(doc.revision(), revision);
    }
    Ok(())
}

#[test]
fn strict_picture_size_patch_never_rewrites_the_package_dialect() -> Result<()> {
    use std::io::Write;
    let mut doc = sample()?;
    request(
        &mut doc,
        json!({"op":"insert_pictures","pictures":[picture(0,1,100)]}),
    )?;
    let mut input = zip::ZipArchive::new(Cursor::new(doc.bytes()))?;
    let mut strict = zip::ZipWriter::new(Cursor::new(Vec::new()));
    for index in 0..input.len() {
        let mut item = input.by_index(index)?;
        let name = item.name()?.to_string();
        if name.ends_with(".rels") || name.ends_with(".xml") {
            let mut xml = String::new();
            item.read_to_string(&mut xml)?;
            let strict_xml = xml
                .replace(W, "http://purl.oclc.org/ooxml/wordprocessingml/main")
                .replace(R, "http://purl.oclc.org/ooxml/officeDocument/relationships")
                .replace(
                    "http://schemas.openxmlformats.org/drawingml/2006/",
                    "http://purl.oclc.org/ooxml/drawingml/",
                );
            strict.start_file(name, zip::write::SimpleFileOptions::default())?;
            strict.write_all(strict_xml.as_bytes())?;
        } else {
            strict.raw_copy_file(item)?;
        }
    }
    let mut source = Session::from_bytes(strict.finish()?.into_inner())?;
    assert!(source.is_strict());
    let original = source.snapshot();
    request(
        &mut source,
        json!({"op":"word","edits":[resize(1,100,200.,160.)]}),
    )?;
    let main = "word/document.xml";
    let before = String::from_utf8(part(&original, main)?).unwrap();
    let after = String::from_utf8(part(source.bytes(), main)?).unwrap();
    assert_eq!(
        after,
        before.replace(r#"cx="952500" cy="762000""#, r#"cx="1905000" cy="1524000""#)
    );
    assert!(after.contains("http://purl.oclc.org/ooxml/drawingml/wordprocessingDrawing"));
    assert!(Session::from_bytes(source.snapshot())?.is_strict());
    request(
        &mut source,
        json!({"op":"word","edits":[
            {"op":"patch_picture_move","paragraph":0,"offset":1,"from_width_px":200,
             "from_height_px":160,"to_paragraph":1,"to_offset":0}
        ]}),
    )?;
    let moved = String::from_utf8(part(source.bytes(), main)?).unwrap();
    let seq = sequences(
        &moved,
        "http://purl.oclc.org/ooxml/wordprocessingml/main",
        "http://purl.oclc.org/ooxml/drawingml/wordprocessingDrawing",
    )?;
    assert_eq!(seq[0], ["А", "Б"]);
    assert_eq!(seq[1], ["200"]);
    assert!(Session::from_bytes(source.snapshot())?.is_strict());
    Ok(())
}

fn relocate(offset: usize, old: u32, to_paragraph: usize, to_offset: usize) -> Value {
    json!({"op":"patch_picture_move","paragraph":0,"offset":offset,
        "from_width_px":old,"from_height_px":80,"to_paragraph":to_paragraph,"to_offset":to_offset})
}

fn sequences(xml: &str, w: &str, wp: &str) -> Result<Vec<Vec<String>>> {
    let doc = roxmltree::Document::parse(xml)?;
    let body = doc
        .descendants()
        .find(|n| n.has_tag_name((w, "body")))
        .unwrap();
    Ok(body
        .children()
        .filter(|n| n.has_tag_name((w, "p")))
        .map(|p| {
            p.descendants()
                .filter_map(|n| {
                    if n.has_tag_name((wp, "extent")) {
                        Some(
                            (n.attribute("cx").unwrap().parse::<u32>().unwrap() / 9525).to_string(),
                        )
                    } else if n.has_tag_name((w, "t")) {
                        n.text().map(str::to_owned)
                    } else {
                        None
                    }
                })
                .collect()
        })
        .collect())
}

#[test]
fn picture_move_splits_final_unicode_text_and_keeps_package_objects() -> Result<()> {
    let mut doc = sample()?;
    request(
        &mut doc,
        json!({"op":"insert_pictures","pictures":[picture(0,1,100),picture(0,2,70),picture(0,0,45)]}),
    )?;
    let before = doc.snapshot();
    request(
        &mut doc,
        json!({"op":"word","edits":[
            resize(1,100,150.,120.),
            relocate(2,70,1,2),relocate(1,100,1,2),relocate(0,45,1,5),
            {"op":"patch_text","paragraph":0,"from":"АБ","text":"АБВ"},
            {"op":"patch_text","paragraph":1,"from":"","text":"Х📦 & Я"},
            {"op":"patch_format","paragraph":1,"from":"Х📦 & Я","spans":[{"start":0,"end":6,"font":{"italic":true}}]}
        ]}),
    )?;
    let saved = doc.snapshot();
    let xml = String::from_utf8(part(&saved, "word/document.xml")?).unwrap();
    let seq = sequences(&xml, W, WP)?;
    assert_eq!(seq[0].concat(), "АБВ");
    assert_eq!(seq[1], ["Х📦", "70", "150", " & ", "45", "Я"]);
    assert_eq!(xml.matches("<w:drawing>").count(), 3);
    assert_eq!(xml.matches(r#"cx="1428750" cy="1143000""#).count(), 2);
    assert!(xml.contains(r#"xml:space="preserve"> &amp; "#));
    for name in [
        "word/media/rusty1.png",
        "word/media/rusty2.png",
        "word/media/rusty3.png",
        "word/_rels/document.xml.rels",
        "[Content_Types].xml",
    ] {
        assert_eq!(part(&before, name)?, part(&saved, name)?);
    }
    let mut reopened = Session::from_bytes(saved.clone())?;
    assert_eq!(reopened.word()?.paragraph(1).unwrap().text(), "Х📦 & Я");
    assert_eq!(
        reopened
            .word()?
            .table(0)
            .unwrap()
            .cell(0, 0)
            .unwrap()
            .text(),
        "Текст в таблице"
    );
    doc.undo()?;
    assert_eq!(doc.bytes(), &*before);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*saved);
    Ok(())
}

#[test]
fn picture_moves_in_one_paragraph_use_original_positions_and_request_order() -> Result<()> {
    let mut doc = sample()?;
    request(
        &mut doc,
        json!({"op":"insert_pictures","pictures":[picture(0,0,20),picture(0,1,30),picture(0,2,40)]}),
    )?;
    request(
        &mut doc,
        json!({"op":"word","edits":[
            relocate(0,20,0,2),resize(0,20,25.,90.),relocate(2,40,0,1)
        ]}),
    )?;
    let xml = String::from_utf8(part(doc.bytes(), "word/document.xml")?).unwrap();
    assert_eq!(sequences(&xml, W, WP)?[0], ["А", "30", "40", "Б", "25"]);
    request(&mut doc, json!({"op":"word","edits":[relocate(1,40,1,0)]}))?;
    let xml = String::from_utf8(part(doc.bytes(), "word/document.xml")?).unwrap();
    let seq = sequences(&xml, W, WP)?;
    assert_eq!(seq[0], ["А", "30", "Б", "25"]);
    assert_eq!(seq[1], ["40"]);
    Ok(())
}

#[test]
fn ambiguous_duplicate_and_out_of_bounds_moves_keep_original_package() -> Result<()> {
    let mut doc = sample()?;
    request(
        &mut doc,
        json!({"op":"insert_pictures","pictures":[picture(0,1,100),picture(0,1,100),picture(0,0,40)]}),
    )?;
    let before = doc.snapshot();
    let revision = doc.revision();
    for invalid in [
        relocate(1, 100, 1, 0),
        relocate(0, 41, 1, 0),
        relocate(0, 40, 2, 0),
        relocate(0, 40, 1, 1),
        relocate(0, 40, 0, 3),
    ] {
        assert!(
            request(
                &mut doc,
                json!({"op":"word","edits":[resize(0,40,70.,90.),invalid]})
            )
            .is_err()
        );
        assert_eq!(doc.bytes(), &*before);
        assert_eq!(doc.revision(), revision);
    }
    assert!(
        request(
            &mut doc,
            json!({"op":"word","edits":[relocate(0,40,0,1),relocate(0,40,1,0)]})
        )
        .is_err()
    );
    assert_eq!(doc.bytes(), &*before);
    Ok(())
}

#[test]
fn picture_only_paragraph_accepts_text_after_drawing_moves_away() -> Result<()> {
    let mut doc = sample()?;
    request(
        &mut doc,
        json!({"op":"insert_pictures","pictures":[picture(1,0,45)]}),
    )?;
    let text = json!({"op":"patch_text","paragraph":1,"from":"","text":"Подпись"});
    let original = doc.snapshot();
    assert!(request(&mut doc, json!({"op":"word","edits":[text]})).is_err());
    assert_eq!(doc.bytes(), &*original);
    request(
        &mut doc,
        json!({"op":"word","edits":[text,
            {"op":"patch_picture_move","paragraph":1,"offset":0,"from_width_px":45,"from_height_px":80,"to_paragraph":0,"to_offset":1}
        ]}),
    )?;
    let xml = String::from_utf8(part(doc.bytes(), "word/document.xml")?).unwrap();
    let seq = sequences(&xml, W, WP)?;
    assert_eq!(seq[0], ["А", "45", "Б"]);
    assert_eq!(seq[1], ["Подпись"]);
    Ok(())
}

fn mixed_run(rotated: bool) -> Result<Session> {
    use std::io::Write;
    let mut doc = sample()?;
    request(
        &mut doc,
        json!({"op":"insert_pictures","pictures":[picture(0,1,100)]}),
    )?;
    let mut zip = zip::ZipArchive::new(Cursor::new(doc.bytes()))?;
    let mut out = zip::ZipWriter::new(Cursor::new(Vec::new()));
    for index in 0..zip.len() {
        let mut item = zip.by_index(index)?;
        if item.name()? == "word/document.xml" {
            let mut xml = String::new();
            item.read_to_string(&mut xml)?;
            if rotated {
                xml = xml
                    .replace("<a:xfrm>", r#"<a:xfrm rot="5400000">"#)
                    .replace(
                        r#"<a:ext cx="952500" cy="762000"/>"#,
                        r#"<a:ext cx="762000" cy="952500"/>"#,
                    );
            }
            let xml = xml
                .replace(
                    "<w:drawing>",
                    "<w:rPr><w:smallCaps/></w:rPr><w:t>Х</w:t><w:drawing>",
                )
                .replace("</w:drawing>", "</w:drawing><w:t>Я</w:t>");
            out.start_file(
                "word/document.xml",
                zip::write::SimpleFileOptions::default(),
            )?;
            out.write_all(xml.as_bytes())?;
        } else {
            out.raw_copy_file(item)?;
        }
    }
    Session::from_bytes(out.finish()?.into_inner())
}

#[test]
fn moving_an_embedded_picture_out_of_a_mixed_run_keeps_its_neighbours() -> Result<()> {
    let mut mixed = mixed_run(false)?;
    request(
        &mut mixed,
        json!({"op":"word","edits":[relocate(2,100,1,0),resize(2,100,120.,120.)]}),
    )?;
    let xml = String::from_utf8(part(mixed.bytes(), "word/document.xml")?).unwrap();
    let seq = sequences(&xml, W, WP)?;
    assert_eq!(seq[0], ["А", "Х", "Я", "Б"]);
    assert_eq!(seq[1], ["120"]);
    assert_eq!(xml.matches("<w:smallCaps/>").count(), 2);
    assert_eq!(xml.matches("<w:drawing>").count(), 1);
    Ok(())
}

#[test]
fn moving_a_rotated_drawing_preserves_transform_and_still_guards_resize() -> Result<()> {
    let mut doc = mixed_run(true)?;
    let source = doc.snapshot();
    let before = String::from_utf8(part(&source, "word/document.xml")?).unwrap();
    let drawing =
        &before[before.find("<w:drawing>").unwrap()..before.find("</w:drawing>").unwrap()];
    assert!(drawing.contains(r#"rot="5400000""#));
    assert!(drawing.contains(r#"<a:ext cx="762000" cy="952500"/>"#));
    assert!(
        request(
            &mut doc,
            json!({"op":"word","edits":[relocate(2,100,1,0),resize(2,100,125.,120.)]})
        )
        .is_err()
    );
    assert_eq!(doc.bytes(), &*source);
    request(&mut doc, json!({"op":"word","edits":[relocate(2,100,1,0)]}))?;
    let after = String::from_utf8(part(doc.bytes(), "word/document.xml")?).unwrap();
    assert!(after.contains(drawing));
    assert_eq!(sequences(&after, W, WP)?[1], ["100"]);
    Ok(())
}
