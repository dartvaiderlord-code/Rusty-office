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
