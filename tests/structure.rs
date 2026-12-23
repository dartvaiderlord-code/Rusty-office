use rusty_office::{
    Result, Session, excel,
    excel::structure::Axis,
    rust_xlsxwriter::{Format, Workbook},
};
use serde_json::{Value, json};
use std::io::{Cursor, Read};
use zip::ZipArchive;

fn part(doc: &Session, name: &str) -> Result<String> {
    let mut zip = ZipArchive::new(Cursor::new(doc.bytes()))?;
    let mut text = String::new();
    zip.by_name(name)?.read_to_string(&mut text)?;
    Ok(text)
}

#[test]
fn shift_rows_preserves_styles_and_updates_cross_sheet_formula_caches() -> Result<()> {
    let mut file = Workbook::new();
    let ws = file.add_worksheet();
    let bold = Format::new().set_bold();
    ws.write(0, 0, "Item")?.write(0, 1, "Qty")?;
    ws.write(1, 1, 7)?.write_with_format(2, 1, 11, &bold)?;
    ws.set_row_height(2, 27)?;
    ws.write_formula(3, 1, "=SUM($B$2:B3)")?;
    ws.autofilter(0, 0, 2, 1)?;
    file.add_worksheet()
        .write(0, 0, 5)?
        .write_formula(0, 1, "=Sheet1!$B$4+A1")?;
    let mut doc = Session::from_workbook(&mut file)?;
    let before = doc.snapshot();
    let styles = part(&doc, "xl/styles.xml")?;
    let req = serde_json::to_vec(&json!({
        "op":"shift_cells","revision":0,"sheet":"Sheet1",
        "axis":"row","index":3,"count":2,"delete":false
    }))?;
    let response: Value = serde_json::from_slice(&doc.request(&req)?)?;
    assert_eq!(response["result"]["coverage"], "complete");
    assert_eq!(doc.revision(), 1);
    let after = doc.snapshot();
    assert!(doc.request(&req).is_err());
    assert_eq!(doc.bytes(), &*after);
    let text = part(&doc, "xl/worksheets/sheet1.xml")?;
    let xml = roxmltree::Document::parse(&text)?;
    let moved = xml
        .descendants()
        .find(|n| n.has_tag_name("c") && n.attribute("r") == Some("B5"))
        .unwrap();
    assert!(moved.has_attribute("s"));
    assert_eq!(moved.parent().unwrap().attribute("ht"), Some("27"));
    assert_eq!(styles, part(&doc, "xl/styles.xml")?);
    assert!(text.contains("SUM($B$2:B5)"));
    assert!(part(&doc, "xl/worksheets/sheet2.xml")?.contains("Sheet1!$B$6+A1"));
    assert!(part(&doc, "xl/workbook.xml")?.contains("$A$1:$B$5"));
    assert_eq!(
        excel::layout::inspect(doc.bytes(), "Sheet1")?["auto_filter"]["range"],
        "A1:B5"
    );
    let mut reopened = Session::from_bytes(after.clone())?;
    let cells = excel::range(reopened.workbook()?, "Sheet2", "B1", 1, 1)?;
    assert_eq!(cells[0][0]["value"].as_f64(), Some(23.));
    doc.undo()?;
    assert_eq!(doc.bytes(), &*before);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*after);
    doc.shift_cells("Sheet1", Axis::Row, 2, 3, true)?;
    let cells = excel::range(doc.workbook()?, "Sheet2", "B1", 1, 1)?;
    assert_eq!(cells[0][0]["value"].as_f64(), Some(16.));
    Ok(())
}

#[test]
fn columns_resize_merged_areas_and_keep_column_properties() -> Result<()> {
    let mut file = Workbook::new();
    let ws = file.add_worksheet();
    ws.merge_range(0, 0, 0, 2, "Title", &Format::new())?;
    ws.set_column_width(2, 23)?;
    ws.write(1, 0, 4)?
        .write(1, 2, 9)?
        .write_formula(1, 3, "=A2+$C2")?;
    let mut doc = Session::from_workbook(&mut file)?;
    doc.shift_cells("Sheet1", Axis::Column, 2, 2, false)?;
    let xml = part(&doc, "xl/worksheets/sheet1.xml")?;
    assert!(xml.contains("A1:E1"));
    assert!(xml.contains("A2+$E2"));
    assert!(roxmltree::Document::parse(&xml)?.descendants().any(|n| {
        n.has_tag_name("col") && n.attribute("min") == Some("5") && n.attribute("max") == Some("5")
    }));
    doc.shift_cells("Sheet1", Axis::Column, 2, 3, true)?;
    let xml = part(&doc, "xl/worksheets/sheet1.xml")?;
    assert!(xml.contains("A1:B1"));
    assert!(xml.contains("A2+$B2"));
    let cells = excel::range(doc.workbook()?, "Sheet1", "C2", 1, 1)?;
    assert_eq!(cells[0][0]["value"].as_f64(), Some(13.));
    Ok(())
}

#[test]
fn structural_failures_are_atomic() -> Result<()> {
    let mut file = Workbook::new();
    file.add_worksheet()
        .merge_range(0, 0, 1, 1, "Title", &Format::new())?;
    let mut doc = Session::from_workbook(&mut file)?;
    let before = doc.snapshot();
    for (axis, at, count, delete) in [
        (Axis::Row, 0, 1, false),
        (Axis::Column, 16384, 2, false),
        (Axis::Row, 1, 1, true),
        (Axis::Column, 1, 1, true),
        (Axis::Row, 1, 0, false),
        (Axis::Row, u32::MAX, u32::MAX, true),
    ] {
        assert!(doc.shift_cells("Sheet1", axis, at, count, delete).is_err());
        assert_eq!(doc.revision(), 0);
        assert_eq!(doc.bytes(), &*before);
    }
    doc.shift_cells("Sheet1", Axis::Row, 1, 2, true)?;
    assert!(!part(&doc, "xl/worksheets/sheet1.xml")?.contains("mergeCells"));
    Ok(())
}

#[test]
fn deletion_rebases_relative_rules_at_first_surviving_cell() -> Result<()> {
    use rusty_office::rust_xlsxwriter::{ConditionalFormatFormula, DataValidation};
    let mut wb = Workbook::new();
    let sheet = wb.add_worksheet();
    sheet.write(0, 0, 2)?.write(5, 3, 7)?;
    sheet.add_conditional_format(
        2,
        1,
        7,
        3,
        &ConditionalFormatFormula::new()
            .set_rule("=B3>$A$1")
            .set_format(Format::new().set_bold()),
    )?;
    sheet.add_data_validation(
        2,
        1,
        7,
        3,
        &DataValidation::new().allow_custom("=B3+$A$1>0".into()),
    )?;
    let mut doc = Session::from_workbook(&mut wb)?;
    for (axis, at, count, area) in [(Axis::Row, 3, 2, "B3:D6"), (Axis::Column, 2, 1, "B3:C6")] {
        doc.shift_cells("Sheet1", axis, at, count, true)?;
        let xml = part(&doc, "xl/worksheets/sheet1.xml")?;
        let tree = roxmltree::Document::parse(&xml)?;
        for (tag, formula) in [("formula", "B3>$A$1"), ("formula1", "B3+$A$1>0")] {
            let rule = tree.descendants().find(|n| n.has_tag_name(tag)).unwrap();
            assert_eq!(rule.text(), Some(formula));
            let range = rule.ancestors().find_map(|n| n.attribute("sqref"));
            assert_eq!(range, Some(area));
        }
    }
    Ok(())
}
