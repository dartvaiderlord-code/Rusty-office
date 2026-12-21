use rusty_office::{
    Result, Session, excel,
    rust_xlsxwriter::{Chart, ChartType, Workbook},
};
use serde_json::json;
use std::io::{Cursor, Read};

fn part(data: &[u8], path: &str) -> Result<String> {
    let mut zip = zip::ZipArchive::new(Cursor::new(data))?;
    let mut xml = String::new();
    zip.by_name(path)?.read_to_string(&mut xml)?;
    Ok(xml)
}

#[test]
fn rename_updates_formulas_print_area_chart_and_undo() -> Result<()> {
    let mut wb = Workbook::new();
    wb.add_worksheet()
        .set_name("Data")?
        .write(0, 0, 5)?
        .write(1, 0, 8)?
        .set_print_area(0, 0, 1, 1)?;
    let report = wb.add_worksheet().set_name("Report")?;
    report.write_formula(0, 0, "=SUM(Data!A1:A2)")?;
    report.write(0, 1, "Data!A1")?;
    let mut chart = Chart::new(ChartType::Column);
    chart.add_series().set_values(("Data", 0, 0, 1, 0));
    report.insert_chart(2, 0, &chart)?;
    let mut doc = Session::from_workbook(&mut wb)?;
    let original = doc.snapshot();
    let request = json!({"op":"rename_sheet","sheet":"Data","name":"Смета июля","revision":0});
    doc.request(&serde_json::to_vec(&request)?)?;
    assert_eq!(doc.revision(), 1);
    let mut restored = Session::from_bytes(doc.snapshot())?;
    let cells = excel::range(restored.workbook()?, "Report", "A1", 1, 2)?;
    assert_eq!(cells[0][0]["value"].as_f64(), Some(13.));
    assert_eq!(cells[0][1]["value"], "Data!A1");
    assert_eq!(
        excel::range(restored.workbook()?, "Смета июля", "A1", 1, 1)?[0][0]["value"].as_f64(),
        Some(5.)
    );
    for path in [
        "xl/workbook.xml",
        "xl/charts/chart1.xml",
        "xl/worksheets/sheet2.xml",
    ] {
        let xml = part(doc.bytes(), path)?;
        assert!(xml.contains("'Смета июля'!"), "{path}");
    }
    let links = "xl/_rels/workbook.xml.rels";
    assert_eq!(part(doc.bytes(), links)?, part(&original, links)?);
    let saved = doc.snapshot();
    assert!(doc.request(&serde_json::to_vec(&request)?).is_err());
    assert_eq!(doc.bytes(), &*saved);
    doc.undo()?;
    assert_eq!(doc.bytes(), &*original);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*saved);
    Ok(())
}

#[test]
fn invalid_or_protected_rename_is_transactional() -> Result<()> {
    let mut book = Workbook::new();
    book.add_worksheet().set_name("Input")?;
    book.add_worksheet().set_name("Locked")?.protect();
    let mut doc = Session::from_workbook(&mut book)?;
    let before = doc.snapshot();
    for (sheet, name) in [
        ("Missing", "Report"),
        ("Locked", "Report"),
        ("Input", "locked"),
        ("Input", "History"),
        ("Input", "a/b"),
        ("Input", "  "),
        ("Input", "bad\nname"),
        ("Input", "12345678901234567890123456789012"),
    ] {
        assert!(doc.rename_sheet(sheet, name).is_err(), "{sheet} -> {name}");
        assert_eq!(doc.bytes(), &*before);
        assert_eq!(doc.revision(), 0);
    }
    doc.rename_sheet("Input", "INPUT")?;
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    assert!(
        reopened
            .workbook()?
            .sheet_names()
            .iter()
            .any(|name| name == "INPUT")
    );
    Ok(())
}
