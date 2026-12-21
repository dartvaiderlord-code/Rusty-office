use rusty_office::{Result, Session, excel, rust_xlsxwriter::Workbook};
use serde_json::{Value, json};
use std::io::{Cursor, Read, Write};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

fn part(data: &[u8], name: &str) -> Result<String> {
    let mut zip = ZipArchive::new(Cursor::new(data))?;
    let mut xml = String::new();
    zip.by_name(name)?.read_to_string(&mut xml)?;
    Ok(xml)
}

fn filter(doc: &mut Session, sheet: &str, range: Option<&str>, filters: Value) -> Result<()> {
    doc.request(&serde_json::to_vec(
        &json!({"op":"change_layout","sheet":sheet,
       "changes":[{"action":"auto_filter","range":range,"filters":filters}]}),
    )?)?;
    Ok(())
}

fn hidden(doc: &Session, sheet: &str) -> Result<Vec<u32>> {
    let layout = excel::layout::inspect(doc.bytes(), sheet)?;
    Ok(layout["rows"]
        .as_array()
        .unwrap()
        .iter()
        .filter(|row| matches!(row["hidden"].as_str(), Some("1" | "true")))
        .map(|row| row["row"].as_str().unwrap().parse().unwrap())
        .collect())
}

#[test]
fn filter_with_offset_shared_strings_sparse_rows_and_manual_visibility() -> Result<()> {
    let mut book = Workbook::new();
    book.add_worksheet()
        .set_name("Index")?
        .write(0, 0, "Первый")?
        .set_print_area(0, 0, 1, 1)?;
    let name = "July's report";
    let ws = book.add_worksheet().set_name(name)?;
    ws.write(1, 1, "Команда")?.write(1, 2, "Количество")?;
    for (r, team, num) in [
        (2, "R & D", 2),
        (3, "Sales", 2),
        (4, "Sales", 5),
        (6, "R & D", 3),
        (7, "r & d", 2),
    ] {
        ws.write(r, 1, team)?.write(r, 2, num)?;
    }
    ws.set_row_hidden(4)?;
    ws.write(8, 1, "Итого")?
        .write_formula(8, 2, "=SUM(C3:C8)")?;
    let mut doc = Session::from_workbook(&mut book)?;
    let initial = doc.snapshot();
    let criteria = json!([
        {"column":2,"values":["R & D"],"blank":false},
        {"column":3,"values":["2.0"],"blank":false}
    ]);
    filter(&mut doc, name, Some("B2:C8"), criteria.clone())?;
    assert_eq!(doc.revision(), 1);
    let snap = doc.snapshot();
    doc.undo()?;
    assert_eq!(doc.bytes(), &*initial);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*snap);
    let mut reopened = Session::from_bytes(snap)?;
    assert_eq!(hidden(&reopened, name)?, vec![4, 5, 6, 7]);
    let layout = excel::layout::inspect(reopened.bytes(), name)?;
    assert_eq!(
        layout["auto_filter"],
        json!({"range":"B2:C8","filters":criteria,"supported":true})
    );
    let sheet = part(reopened.bytes(), "xl/worksheets/sheet2.xml")?;
    assert!(sheet.contains(r#"filterMode="1""#));
    assert!(sheet.contains(r#"<filterColumn colId="0">"#));
    assert!(sheet.contains(r#"<filter val="R &amp; D"/>"#));
    let workbook = part(reopened.bytes(), "xl/workbook.xml")?;
    assert!(workbook.contains(r#"_xlnm._FilterDatabase" localSheetId="1""#));
    assert!(workbook.contains("'July''s report'!$B$2:$C$8"));
    assert!(workbook.contains("_xlnm.Print_Area"));
    for key in [
        "xl/styles.xml",
        "xl/worksheets/sheet1.xml",
        "xl/sharedStrings.xml",
    ] {
        assert_eq!(part(reopened.bytes(), key)?, part(&initial, key)?);
    }
    assert_eq!(
        excel::range(reopened.workbook()?, name, "C9", 1, 1)?[0][0]["value"].as_f64(),
        Some(14.)
    );
    filter(
        &mut reopened,
        name,
        Some("B2:C8"),
        json!([{"column":2,"values":["Sales"],"blank":true}]),
    )?;
    assert_eq!(hidden(&reopened, name)?, vec![3, 5, 7, 8]);
    filter(&mut reopened, name, Some("B2:C8"), json!([]))?;
    assert_eq!(hidden(&reopened, name)?, vec![5]);
    assert!(
        excel::layout::inspect(reopened.bytes(), name)?["auto_filter"]["supported"]
            .as_bool()
            .unwrap()
    );
    filter(&mut reopened, name, None, json!([]))?;
    assert_eq!(hidden(&reopened, name)?, vec![5]);
    assert!(excel::layout::inspect(reopened.bytes(), name)?["auto_filter"].is_null());
    let workbook = part(reopened.bytes(), "xl/workbook.xml")?;
    assert!(!workbook.contains("_xlnm._FilterDatabase"));
    assert!(workbook.contains("_xlnm.Print_Area"));
    Ok(())
}

#[test]
fn filter_inline_values_booleans_and_blanks_and_reopen() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    let request = json!({"op":"excel","edits":[
        {"sheet":"Sheet1","at":"A1","values":[["Город","В наличии"],["Ростов",true],["Москва",true],["Ростов",false],[null,true]]}
    ]});
    doc.request(&serde_json::to_vec(&request)?)?;
    let criteria =
        json!([{"column":1,"values":["ростов"],"blank":true},{"column":2,"values":["TRUE"]}]);
    filter(&mut doc, "Sheet1", Some("A1:B5"), criteria)?;
    assert_eq!(hidden(&doc, "Sheet1")?, vec![3, 4]);
    doc.rename_sheet("Sheet1", "Итоги января")?;
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    assert_eq!(hidden(&reopened, "Итоги января")?, vec![3, 4]);
    filter(&mut reopened, "Итоги января", None, json!([]))?;
    assert!(hidden(&reopened, "Итоги января")?.is_empty());
    assert!(!part(reopened.bytes(), "xl/workbook.xml")?.contains("<definedNames"));
    Ok(())
}

#[test]
fn reject_invalid_overlapping_and_protected_filters_without_publication() -> Result<()> {
    let mut workbook = Workbook::new();
    workbook
        .add_worksheet()
        .set_name("Data")?
        .write(0, 0, "Name")?;
    workbook.add_worksheet().set_name("Locked")?.protect();
    let mut doc = Session::from_workbook(&mut workbook)?;
    let before = doc.snapshot();
    for (name, range, conditions) in [
        ("Locked", Some("A1:A5"), json!([])),
        ("Data", Some("A1:A100002"), json!([])),
        ("Data", Some("C1:C5"), json!([{"column":1,"values":["x"]}])),
        (
            "Data",
            Some("A1:B4"),
            json!([{"column":1,"values":["x"]},{"column":1,"values":["y"]}]),
        ),
        ("Data", Some("A1:B4"), json!([{"column":2,"values":[]} ])),
        ("Data", None, json!([{"column":2,"values":["x"]}])),
    ] {
        assert!(filter(&mut doc, name, range, conditions).is_err());
        assert_eq!(doc.bytes(), &*before);
        assert_eq!(doc.revision(), 0);
    }
    let request = json!({"op":"change_layout","sheet":"Data","changes":[
        {"action":"auto_filter","range":"A1:A5","filters":[]},
        {"action":"row_height","row":1,"points":500}
    ]});
    assert!(doc.request(&serde_json::to_vec(&request)?).is_err());
    assert_eq!(doc.bytes(), &*before);
    Ok(())
}

#[test]
fn imported_custom_filter_survives_refused_change() -> Result<()> {
    let mut workbook = Workbook::new();
    workbook
        .add_worksheet()
        .write(0, 0, "Число")?
        .write(1, 0, 2)?;
    let source = Session::from_workbook(&mut workbook)?;
    let mut zip = ZipArchive::new(Cursor::new(source.bytes()))?;
    let mut output = ZipWriter::new(Cursor::new(Vec::new()));
    for index in 0..zip.len() {
        let mut file = zip.by_index(index)?;
        if file.name()? == "xl/worksheets/sheet1.xml" {
            let mut xml = String::new();
            file.read_to_string(&mut xml)?;
            let changed=xml.replace("</sheetData>",r#"</sheetData><autoFilter ref="A1:A2"><filterColumn colId="0"><customFilters><customFilter operator="greaterThan" val="1"/></customFilters></filterColumn></autoFilter>"#);
            output.start_file("xl/worksheets/sheet1.xml", SimpleFileOptions::default())?;
            output.write_all(changed.as_bytes())?;
        } else {
            output.raw_copy_file(file)?;
        }
    }
    let mut doc = Session::from_bytes(output.finish()?.into_inner())?;
    let before = doc.snapshot();
    assert_eq!(
        excel::layout::inspect(doc.bytes(), "Sheet1")?["auto_filter"]["supported"],
        false
    );
    assert!(filter(&mut doc, "Sheet1", None, json!([])).is_err());
    assert_eq!(doc.bytes(), &*before);
    Ok(())
}

fn check_total(doc: &mut Session, addr: &str, expected: f64) -> Result<()> {
    let value = excel::range(doc.workbook()?, "Sheet1", addr, 1, 1)?;
    assert_eq!(value[0][0]["value"].as_f64(), Some(expected), "{addr}");
    let xml = part(doc.bytes(), "xl/worksheets/sheet1.xml")?;
    let parsed = roxmltree::Document::parse(&xml)?;
    let cell = parsed
        .descendants()
        .find(|n| n.has_tag_name("c") && n.attribute("r") == Some(addr))
        .unwrap();
    let cache = cell
        .children()
        .find(|n| n.has_tag_name("v"))
        .and_then(|n| n.text())
        .unwrap();
    assert_eq!(cache.parse::<f64>().unwrap(), expected, "cache {addr}");
    Ok(())
}

#[test]
fn visibility_dependent_totals_request_recalculation() -> Result<()> {
    let mut workbook = Workbook::new();
    workbook
        .add_worksheet()
        .write(0, 0, "Количество")?
        .write(1, 0, 12)?
        .write(2, 0, 15)?
        .write_formula(3, 0, "=SUBTOTAL(9,A2:A3)")?
        .write_formula(4, 0, "=A4*2")?;
    let mut doc = Session::from_workbook(&mut workbook)?;
    filter(
        &mut doc,
        "Sheet1",
        Some("A1:A3"),
        json!([{"column":1,"values":["12"]}]),
    )?;
    assert_eq!(hidden(&doc, "Sheet1")?, vec![3]);
    let response: Value = serde_json::from_slice(&doc.request(br#"{"op":"info"}"#)?)?;
    assert_eq!(response["result"]["requires_excel_recalc"], true);
    assert!(part(doc.bytes(), "xl/worksheets/sheet1.xml")?.contains("SUBTOTAL(9,A2:A3)"));
    check_total(&mut doc, "A4", 12.)?;
    check_total(&mut doc, "A5", 24.)?;
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    check_total(&mut reopened, "A4", 12.)?;
    reopened
        .request(br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"A2","values":[[17]]}]}"#)?;
    check_total(&mut reopened, "A4", 17.)?;
    check_total(&mut reopened, "A5", 34.)?;
    assert_eq!(hidden(&reopened, "Sheet1")?, vec![3]);
    reopened.request(br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"A6","values":[[{"formula":"SUBTOTAL(109,A2:A3)"}]]}]}"#)?;
    check_total(&mut reopened, "A6", 17.)?;
    filter(&mut reopened, "Sheet1", None, json!([]))?;
    check_total(&mut reopened, "A4", 32.)?;
    check_total(&mut reopened, "A5", 64.)?;
    check_total(&mut reopened, "A6", 32.)?;
    Ok(())
}

#[test]
fn subtotals_on_another_sheet_distinguish_manual_hiding() -> Result<()> {
    let mut workbook = Workbook::new();
    let totals = workbook.add_worksheet();
    totals
        .write_formula(0, 0, "=SUBTOTAL(9,Data!A2:A4)")?
        .write_formula(1, 0, "=SUBTOTAL(109,Data!A2:A4)")?
        .write_formula(2, 0, "=SUM(Data!A2:A4)")?;
    workbook
        .add_worksheet()
        .set_name("Data")?
        .write(0, 0, "Count")?
        .write(1, 0, 10)?
        .write(2, 0, 20)?
        .write(3, 0, 30)?
        .set_row_hidden(3)?;
    let mut doc = Session::from_workbook(&mut workbook)?;
    filter(
        &mut doc,
        "Data",
        Some("A1:A4"),
        json!([{"column":1,"values":["10","30"]}]),
    )?;
    check_total(&mut doc, "A1", 40.)?;
    check_total(&mut doc, "A2", 10.)?;
    check_total(&mut doc, "A3", 60.)?;
    filter(
        &mut doc,
        "Data",
        Some("A1:A4"),
        json!([{"column":1,"values":["10"]}]),
    )?;
    check_total(&mut doc, "A1", 10.)?;
    check_total(&mut doc, "A2", 10.)?;
    filter(&mut doc, "Data", None, json!([]))?;
    check_total(&mut doc, "A1", 60.)?;
    check_total(&mut doc, "A2", 30.)?;
    assert_eq!(hidden(&doc, "Data")?, vec![4]);
    Ok(())
}

#[test]
fn imported_filter_recalculates_aggregate_and_subtotal_without_private_metadata() -> Result<()> {
    let mut workbook = Workbook::new();
    let sheet = workbook.add_worksheet();
    sheet
        .write(0, 0, "Count")?
        .write(0, 1, "Group")?
        .write(1, 0, 2)?
        .write(1, 1, "A")?
        .write(2, 0, 3)?
        .write(2, 1, "B")?
        .write_formula(3, 0, "=AGGREGATE(9,1,A2:A3)")?
        .write_formula(4, 0, "=SUBTOTAL(9,A2:A3)")?
        .autofilter(0, 0, 2, 1)?;
    let rule = rusty_office::rust_xlsxwriter::FilterCondition::new().add_list_filter("B");
    sheet.filter_column(1, &rule)?;
    let mut doc = Session::from_workbook(&mut workbook)?;
    let xml = part(doc.bytes(), "xl/worksheets/sheet1.xml")?;
    assert!(xml.contains(r#"<filter val="B""#));
    assert!(!xml.contains("RustyOffice.AutoFilter.Rows"));
    check_total(&mut doc, "A4", 3.)?;
    check_total(&mut doc, "A5", 3.)?;
    let imported = doc.snapshot();
    doc.request(br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"B2","values":[["B"]]}]}"#)?;
    check_total(&mut doc, "A5", 3.)?;
    doc.undo()?;
    assert_eq!(doc.bytes(), &*imported);
    doc.redo()?;
    let mut doc = Session::from_bytes(doc.snapshot())?;
    assert_eq!(hidden(&doc, "Sheet1")?, vec![2]);
    check_total(&mut doc, "A5", 3.)?;
    filter(&mut doc, "Sheet1", None, json!([]))?;
    assert!(hidden(&doc, "Sheet1")?.is_empty());
    check_total(&mut doc, "A4", 5.)?;
    check_total(&mut doc, "A5", 5.)?;
    Ok(())
}

#[test]
fn imported_filter_without_totals_remembers_hidden_rows_across_edits() -> Result<()> {
    let mut workbook = Workbook::new();
    let sheet = workbook.add_worksheet();
    sheet
        .write(0, 0, "Group")?
        .write(1, 0, "A")?
        .write(2, 0, "B")?
        .write(3, 0, "B")?
        .autofilter(0, 0, 3, 0)?;
    let rule = rusty_office::rust_xlsxwriter::FilterCondition::new().add_list_filter("B");
    sheet.filter_column(0, &rule)?;
    sheet.set_row_hidden(3)?;
    let mut doc = Session::from_workbook(&mut workbook)?;
    assert_eq!(hidden(&doc, "Sheet1")?, vec![2, 4]);
    doc.request(br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"A2","values":[["B"]]}]}"#)?;
    doc.request(br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"A4","values":[["A"]]}]}"#)?;
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    assert_eq!(hidden(&reopened, "Sheet1")?, vec![2, 4]);
    filter(&mut reopened, "Sheet1", None, json!([]))?;
    assert_eq!(hidden(&reopened, "Sheet1")?, vec![4]);
    let data = excel::range(reopened.workbook()?, "Sheet1", "A2", 3, 1)?;
    assert_eq!(data[0][0]["value"], "B");
    assert_eq!(data[2][0]["value"], "A");
    Ok(())
}

#[test]
fn dependent_multiline_text_cache_tracks_filtered_totals() -> Result<()> {
    let mut workbook = Workbook::new();
    let text = "Видно\n12\t<шт.> & итог";
    workbook
        .add_worksheet()
        .write(0, 0, "Count")?
        .write(1, 0, 12)?
        .write(2, 0, 15)?
        .write_formula(3, 0, "=SUBTOTAL(9,A2:A3)")?
        .write(0, 1, text)?
        .write(1, 1, "Все")?
        .write_formula(4, 0, "=IF(A4=12,B1,B2)")?;
    let mut doc = Session::from_workbook(&mut workbook)?;
    filter(
        &mut doc,
        "Sheet1",
        Some("A1:A3"),
        json!([{"column":1,"values":["12"]}]),
    )?;
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    let value = excel::range(reopened.workbook()?, "Sheet1", "A5", 1, 1)?;
    assert_eq!(value[0][0]["value"], text);
    let xml = part(reopened.bytes(), "xl/worksheets/sheet1.xml")?;
    let parsed = roxmltree::Document::parse(&xml)?;
    let cell = parsed
        .descendants()
        .find(|n| n.has_tag_name("c") && n.attribute("r") == Some("A5"))
        .unwrap();
    assert_eq!(cell.attribute("t"), Some("str"));
    let cached = cell
        .children()
        .find(|n| n.has_tag_name("v"))
        .and_then(|n| n.text());
    assert_eq!(cached, Some(text));
    Ok(())
}

#[test]
fn edit_report_counts_errors_after_hydrating_filtered_totals() -> Result<()> {
    let mut workbook = Workbook::new();
    workbook
        .add_worksheet()
        .write(0, 0, "Count")?
        .write(1, 0, 0)?
        .write(2, 0, 1)?
        .write_formula(3, 0, "=1/SUBTOTAL(9,A2:A3)")?;
    let mut doc = Session::from_workbook(&mut workbook)?;
    filter(
        &mut doc,
        "Sheet1",
        Some("A1:A3"),
        json!([{"column":1,"values":["0"]}]),
    )?;
    // The full sum is one, but only the zero-valued row is visible.
    let response: Value = serde_json::from_slice(
        &doc.request(br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"B2","values":[[7]]}]}"#)?,
    )?;
    assert_eq!(response["result"]["errors"], 1);
    let info: Value = serde_json::from_slice(&doc.request(br#"{"op":"info"}"#)?)?;
    assert_eq!(
        response["result"]["requires_excel_recalc"],
        info["result"]["requires_excel_recalc"]
    );
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    let cell = excel::range(reopened.workbook()?, "Sheet1", "A4", 1, 1)?;
    assert_eq!(cell[0][0]["value"]["error"], "#DIV/0!");
    let xml = part(reopened.bytes(), "xl/worksheets/sheet1.xml")?;
    let parsed = roxmltree::Document::parse(&xml)?;
    let total = parsed
        .descendants()
        .find(|n| n.has_tag_name("c") && n.attribute("r") == Some("A4"))
        .unwrap();
    assert_eq!(total.attribute("t"), Some("e"));
    assert_eq!(
        total
            .children()
            .find(|n| n.has_tag_name("v"))
            .and_then(|n| n.text()),
        Some("#DIV/0!")
    );
    // The reverse case: the full sum is zero but the visible sum is -1.
    let response: Value = serde_json::from_slice(
        &reopened
            .request(br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"A2","values":[[-1]]}]}"#)?,
    )?;
    assert_eq!(response["result"]["errors"], 0);
    check_total(&mut reopened, "A4", -1.)?;
    Ok(())
}
