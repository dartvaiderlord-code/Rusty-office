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
    with_expression(locked, "TRANSPOSE(A1:B2)")
}

fn with_expression(locked: bool, expression: &str) -> Result<Session> {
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
<c r="F1"><f t="array" ref="F1:G2">{expression}</f><v>1</v></c><c r="G1"><v>3</v></c></row>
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
    let mut repaired = Session::from_bytes(reopened.snapshot())?;
    let result = call(&mut repaired, change("A1", json!(7)))?;
    assert_eq!(result["caches_updated"], 5);
    let restored = call(
        &mut repaired,
        json!({"op":"range","sheet":"Sheet1","at":"F1","rows":2,"columns":2}),
    )?;
    assert_eq!(restored[0][0]["value"].as_f64(), Some(7.));
    assert_eq!(restored[1][1]["value"].as_f64(), Some(4.));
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

#[test]
fn array_broadcasts_scalars_vectors_and_signed_constants() -> Result<()> {
    for (formula, expected) in [
        ("$A$1:$B$2 * -2.5", [-12.5, -5., -7.5, -10.]),
        ("1E-2+A1:B2", [5.01, 2.01, 3.01, 4.01]),
        ("A1:B2/$A$1", [1., 0.4, 0.6, 0.8]),
        ("A1:A2*B1:B2", [10., 10., 12., 12.]),
        ("A1:A2-A1:B1", [0., 3., -2., 1.]),
        ("12 / A1:B2", [2.4, 6., 4., 3.]),
    ] {
        let mut book = with_expression(false, formula)?;
        let result = call(&mut book, change("A1", json!(5)))?;
        assert_eq!(result["caches_updated"], 5, "{formula}: {result}");
        assert_eq!(result["caches_invalidated"], 0);
        let mut reopened = Session::from_bytes(book.snapshot())?;
        let data = call(
            &mut reopened,
            json!({"op":"range","sheet":"Sheet1","at":"F1","rows":2,"columns":2}),
        )?;
        for (i, n) in expected.into_iter().enumerate() {
            let value = data[i / 2][i % 2]["value"].as_f64().unwrap();
            assert!((value - n).abs() < 1e-10, "{formula}: {data}");
        }
        assert!(sheet(&reopened)?.contains(formula));
    }
    Ok(())
}

#[test]
fn array_unsupported_arithmetic_never_reuses_old_results() -> Result<()> {
    for formula in ["A1:B2/0", "A1:B2*2+3", "A1:B2+F1:G2", "A1:B2*1E309"] {
        let mut book = with_expression(false, formula)?;
        let result = call(&mut book, change("A1", json!(5)))?;
        assert_eq!(result["caches_invalidated"], 5, "{formula}: {result}");
        assert_eq!(result["requires_excel_recalc"], true);
        assert!(sheet(&book)?.contains(formula));
    }
    Ok(())
}

#[test]
fn elementwise_fixed_arrays_recalculate_each_numeric_cell() -> Result<()> {
    for (formula, value, expected) in [
        ("ABS($A$1:$B$2)", -2.75, [2.75, 2., 3., 4.]),
        ("INT(A1:B2)", -2.75, [-3., 2., 3., 4.]),
        ("int(A1:B2)", 2.75, [2., 2., 3., 4.]),
        ("SQRT(A1:B2)", 0., [0., 2_f64.sqrt(), 3_f64.sqrt(), 2.]),
    ] {
        let mut book = with_expression(false, formula)?;
        let untouched = call(&mut book, change("J5", json!(1)))?;
        assert_eq!(untouched["caches_invalidated"], 0);
        assert_eq!(untouched["caches_updated"], 0);
        let before = book.snapshot();
        let report = call(&mut book, change("A1", json!(value)))?;
        assert_eq!(report["coverage"], "partial");
        assert_eq!(report["requires_excel_recalc"], true);
        assert_eq!(report["caches_invalidated"], 0, "{formula}: {report}");
        assert_eq!(report["caches_updated"], 5);
        let mut reopened = Session::from_bytes(book.snapshot())?;
        let grid = call(
            &mut reopened,
            json!({"op":"range","sheet":"Sheet1","at":"F1","rows":2,"columns":2}),
        )?;
        for (i, n) in expected.into_iter().enumerate() {
            let actual = grid[i / 2][i % 2]["value"].as_f64().unwrap();
            assert!((actual - n).abs() < 1e-12, "{formula}: {grid}");
        }
        assert!(sheet(&reopened)?.contains(formula));
        book.undo()?;
        assert_eq!(book.bytes(), &*before);
    }
    Ok(())
}

#[test]
fn uncertain_elementwise_arrays_drop_stale_values_and_recover() -> Result<()> {
    for (formula, value) in [
        ("SQRT(A1:B2)", json!(-4)),
        ("ABS(A1:B2)", json!("7")),
        ("INT(A1:B2)", json!(true)),
        ("ABS(A1:A2)", json!(8)),
        ("SQRT(ABS(A1:B2))", json!(9)),
        ("INT(A1:G2)", json!(1.75)),
        // D1 is itself an affected array, computed from the edited A1.
        ("ABS(D1:E2)", json!(2.5)),
    ] {
        let mut book = with_expression(false, formula)?;
        let report = call(&mut book, change("A1", value))?;
        assert_eq!(report["caches_invalidated"], 5, "{formula}: {report}");
        assert_eq!(report["caches_updated"], 0);
        assert_eq!(report["requires_excel_recalc"], true);
        let mut reopened = Session::from_bytes(book.snapshot())?;
        assert!(sheet(&reopened)?.contains(formula));
        let viewport = json!({"op":"range","sheet":"Sheet1","at":"F1","rows":2,"columns":2});
        let grid = call(&mut reopened, viewport.clone())?;
        for i in 0..4 {
            assert!(grid[i / 2][i % 2]["value"].is_null(), "{formula}: {grid}");
        }
        if formula == "SQRT(A1:B2)" {
            let report = call(&mut reopened, change("A1", json!(9)))?;
            assert_eq!(report["caches_updated"], 5);
            let restored = call(&mut reopened, viewport)?;
            assert_eq!(restored[0][0]["value"].as_f64(), Some(3.));
        }
    }
    Ok(())
}
