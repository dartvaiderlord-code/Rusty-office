use rusty_office::{Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read, Write};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

fn call(doc: &mut Session, request: Value) -> Result<Value> {
    let output = doc.request(&serde_json::to_vec(&request)?)?;
    Ok(serde_json::from_slice::<Value>(&output)?["result"].take())
}

fn change(at: &str, value: Value) -> Value {
    json!({"op":"excel","edits":[{"sheet":"Sheet1","at":at,"values":[[value]]}]})
}

const PART: &str = "xl/worksheets/sheet1.xml";

fn sample(locked: bool) -> Result<Session> {
    let base = Session::new_excel(&[])?;
    let mut input = ZipArchive::new(Cursor::new(base.bytes()))?;
    let mut zip = ZipWriter::new(Cursor::new(Vec::new()));
    for index in 0..input.len() {
        let item = input.by_index(index)?;
        if item.name()? != PART {
            zip.raw_copy_file(item)?;
            continue;
        }
        let protection = if locked {
            r#"<sheetProtection sheet="1"/>"#
        } else {
            ""
        };
        let xml = format!(
            r#"<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
<dimension ref="A1:G2"/><sheetData>
<row r="1"><c r="A1"><v>1</v></c><c r="B1"><v>2</v></c>
<c r="D1"><f t="array" ref="D1">MDETERM(A1:B2)</f><v>-2</v></c>
<c r="F1"><f t="array" ref="F1:G2">TRANSPOSE(A1:B2)</f><v>1</v></c><c r="G1"><v>3</v></c></row>
<row r="2"><c r="A2"><v>3</v></c><c r="B2"><v>4</v></c>
<c r="F2"><v>2</v></c><c r="G2"><v>4</v></c></row></sheetData>{protection}</worksheet>"#
        );
        zip.start_file(PART, SimpleFileOptions::default())?;
        zip.write_all(xml.as_bytes())?;
    }
    Session::from_bytes(zip.finish()?.into_inner())
}

fn sheet(session: &Session) -> Result<String> {
    let mut zip = ZipArchive::new(Cursor::new(session.bytes()))?;
    let mut data = String::new();
    zip.by_name(PART)?.read_to_string(&mut data)?;
    Ok(data)
}

#[test]
fn array_caches_survive_independent_changes_and_recalculate_direct_inputs() -> Result<()> {
    let mut doc = sample(false)?;
    let original = doc.snapshot();
    let result = call(&mut doc, change("J5", json!("Лист & <данные>")))?;
    assert_eq!(result["requires_excel_recalc"], true);
    assert_eq!(result["coverage"], "partial");
    assert_eq!(result["caches_invalidated"], 0);
    let text = sheet(&doc)?;
    assert!(text.contains(r#"<f t="array" ref="D1">MDETERM(A1:B2)</f><v>-2</v>"#));
    assert!(text.contains(r#"<c r="G2"><v>4</v></c>"#));
    let first = doc.snapshot();
    doc.undo()?;
    assert_eq!(doc.bytes(), &*original);
    assert_eq!(
        call(&mut doc, json!({"op":"info"}))?["requires_excel_recalc"],
        false
    );
    doc.redo()?;
    assert_eq!(doc.bytes(), &*first);
    let mut reopened = Session::from_bytes(first)?;
    assert_eq!(
        call(&mut reopened, json!({"op":"info"}))?["requires_excel_recalc"],
        true
    );
    let report = call(&mut reopened, change("A1", json!(5)))?;
    assert_eq!(report["caches_invalidated"], 0);
    assert_eq!(report["caches_updated"], 5);
    let viewport = json!({"op":"range","sheet":"Sheet1","at":"D1","rows":2,"columns":4});
    let grid = call(&mut reopened, viewport.clone())?;
    assert!((grid[0][0]["value"].as_f64().unwrap() - 14.).abs() < 1e-10);
    assert_eq!(grid[0][2]["value"].as_f64(), Some(5.));
    assert_eq!(grid[1][3]["value"].as_f64(), Some(4.));
    let xml = sheet(&reopened)?;
    let source = roxmltree::Document::parse(&xml)?;
    for (address, value) in [("D1", 14.), ("F1", 5.), ("G1", 3.), ("F2", 2.), ("G2", 4.)] {
        let v = source
            .descendants()
            .find(|c| c.attribute("r") == Some(address))
            .and_then(|c| c.children().find(|n| n.has_tag_name("v")))
            .and_then(|v| v.text())
            .and_then(|s| s.parse::<f64>().ok())
            .unwrap();
        assert!((v - value).abs() < 1e-10);
    }
    let report = call(&mut reopened, change("A1", json!("не число")))?;
    assert_eq!(report["caches_invalidated"], 5);
    let grid = call(&mut reopened, viewport)?;
    assert!(grid[0][0]["value"].is_null() && grid[1][3]["value"].is_null());
    let xml = sheet(&reopened)?;
    let source = roxmltree::Document::parse(&xml)?;
    for address in ["D1", "F1", "G1", "F2", "G2"] {
        let cell = source
            .descendants()
            .find(|c| c.attribute("r") == Some(address))
            .unwrap();
        assert!(!cell.children().any(|c| c.has_tag_name("v")));
    }
    assert!(xml.contains("MDETERM(A1:B2)"));
    assert!(xml.contains("TRANSPOSE(A1:B2)"));
    Ok(())
}

#[test]
fn array_protection_and_intersection_fail_atomically() -> Result<()> {
    let mut locked = sample(true)?;
    let original = locked.snapshot();
    assert!(call(&mut locked, change("J5", json!(2))).is_err());
    assert_eq!(locked.bytes(), &*original);
    assert_eq!(locked.revision(), 0);
    let mut doc = sample(false)?;
    let before = doc.snapshot();
    for at in ["D1", "F1", "G2"] {
        let mut batch = change("J1", json!(10));
        batch["edits"]
            .as_array_mut()
            .unwrap()
            .push(change(at, json!(3))["edits"][0].take());
        assert!(call(&mut doc, batch).is_err());
        assert_eq!(doc.bytes(), &*before);
        assert_eq!(doc.revision(), 0);
    }
    Ok(())
}
