use rusty_office::{
    Result, Session, excel,
    rust_xlsxwriter::{Format, Workbook},
};
use serde_json::{Value, json};
use std::io::{Cursor, Read};
use zip::ZipArchive;

fn request(doc: &mut Session, body: Value) -> Result<Value> {
    let output = doc.request(&serde_json::to_vec(&body)?)?;
    Ok(serde_json::from_slice::<Value>(&output)?["result"].take())
}

fn part(doc: &Session, name: &str) -> Result<String> {
    let mut zip = ZipArchive::new(Cursor::new(doc.bytes()))?;
    let mut text = String::new();
    zip.by_name(name)?.read_to_string(&mut text)?;
    Ok(text)
}

fn grid(doc: &mut Session) -> Result<Value> {
    excel::range(doc.workbook()?, "Sheet1", "A1", 7, 6)
}

#[test]
fn sort_stable_rebases_formulas_keeps_styles_and_recalculates_outside() -> Result<()> {
    let mut file = Workbook::new();
    let ws = file.add_worksheet();
    let bold = Format::new().set_bold();
    ws.write(0, 1, "Name")?
        .write(0, 2, "Amount")?
        .write(0, 3, "Total")?;
    ws.write(1, 0, "Fixed")?
        .write_with_format(1, 1, "Zeta", &bold)?
        .write(1, 2, 12)?;
    ws.write(2, 1, "One")?.write(2, 2, 2)?;
    ws.write(3, 1, "Two")?.write(3, 2, 2)?;
    ws.write(4, 1, "Blank")?;
    ws.write(0, 5, 3)?
        .write_formula(1, 3, "=$C2*$F$1")?
        .write_formula(2, 3, "=$C3*$F$1")?
        .write_formula(3, 3, "=$C4*$F$1")?
        .write_formula(5, 5, "=D2+1")?;
    let mut doc = Session::from_workbook(&mut file)?;
    let initial = doc.snapshot();
    let styles = part(&doc, "xl/styles.xml")?;
    let op = json!({"op":"sort_range","sheet":"Sheet1","range":"B1:D5","column":3,
        "header":true,"descending":false,"revision":0});
    assert_eq!(request(&mut doc, op.clone())?["coverage"], "complete");
    assert_eq!(doc.revision(), 1);
    let sorted = doc.snapshot();
    assert!(request(&mut doc, op).is_err());
    assert_eq!(doc.bytes(), &*sorted);
    assert_eq!(styles, part(&doc, "xl/styles.xml")?);
    let text = part(&doc, "xl/worksheets/sheet1.xml")?;
    let xml = roxmltree::Document::parse(&text)?;
    let cell = |at: &str| {
        xml.descendants()
            .find(|n| n.has_tag_name("c") && n.attribute("r") == Some(at))
            .unwrap()
    };
    assert_eq!(cell("B4").attribute("s"), Some("1"));
    assert_eq!(
        cell("D2")
            .children()
            .find(|n| n.has_tag_name("f"))
            .unwrap()
            .text(),
        Some("$C2*$F$1")
    );
    assert_eq!(
        cell("F6")
            .children()
            .find(|n| n.has_tag_name("v"))
            .and_then(|n| n.text())
            .and_then(|s| s.parse::<f64>().ok()),
        Some(7.)
    );
    let mut reopened = Session::from_bytes(sorted.clone())?;
    let values = grid(&mut reopened)?;
    for (row, title) in ["Name", "One", "Two", "Zeta", "Blank"].iter().enumerate() {
        assert_eq!(values[row][1]["value"], *title);
    }
    assert_eq!(values[1][0]["value"], "Fixed");
    assert_eq!(values[3][3]["value"].as_f64(), Some(36.));
    doc.undo()?;
    assert_eq!(doc.bytes(), &*initial);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*sorted);
    doc.sort_range("Sheet1", "B2:D5", 4, false, true)?;
    let values = grid(&mut doc)?;
    assert_eq!(values[1][1]["value"], "Zeta");
    assert_eq!(values[4][1]["value"], "Blank");
    Ok(())
}

#[test]
fn sparse_dates_text_and_empty_filter_preserve_types() -> Result<()> {
    let mut file = Workbook::new();
    let ws = file.add_worksheet();
    let date = Format::new().set_num_format("yyyy-mm-dd");
    ws.write(0, 0, "Город")?.write(0, 1, "Дата")?;
    ws.write(1, 0, "ярославль")?
        .write_with_format(1, 1, 46000, &date)?;
    ws.write(3, 0, "Астрахань")?
        .write_with_format(3, 1, 45000, &date)?;
    ws.write(4, 0, "астрахань")?
        .write_with_format(4, 1, 45500, &date)?;
    ws.autofilter(0, 0, 4, 1)?;
    let mut doc = Session::from_workbook(&mut file)?;
    doc.sort_range("Sheet1", "A1:B5", 1, true, false)?;
    let values = grid(&mut doc)?;
    assert_eq!(values[1][0]["value"], "Астрахань");
    assert_eq!(values[2][0]["value"], "астрахань");
    assert_eq!(values[3][0]["value"], "ярославль");
    assert_eq!(values[4][0]["value"], Value::Null);
    doc.sort_range("Sheet1", "A1:B5", 2, true, true)?;
    let values = grid(&mut doc)?;
    assert_eq!(values[1][0]["value"], "ярославль");
    assert_eq!(values[2][0]["value"], "астрахань");
    assert_eq!(values[4][0]["value"], Value::Null);
    assert_eq!(
        excel::layout::inspect(doc.bytes(), "Sheet1")?["auto_filter"]["range"],
        "A1:B5"
    );
    Ok(())
}

#[test]
fn unsafe_sort_rolls_back_without_changing_revision() -> Result<()> {
    for case in 0..4 {
        let mut file = Workbook::new();
        let ws = file.add_worksheet();
        ws.write(0, 0, 4)?.write(1, 0, 2)?;
        match case {
            0 => {
                ws.protect();
            }
            1 => {
                ws.set_row_hidden(1)?;
            }
            2 => {
                ws.merge_range(0, 1, 1, 1, "blocked", &Format::new())?;
            }
            _ => {
                ws.write_formula(1, 1, "=A1")?;
            }
        }
        let mut doc = Session::from_workbook(&mut file)?;
        let before = doc.snapshot();
        assert!(doc.sort_range("Sheet1", "A1:B2", 1, false, false).is_err());
        assert!(doc.sort_range("Sheet1", "A1:B2", 3, false, false).is_err());
        assert!(doc.sort_range("Sheet1", "A1:B2", 1, true, false).is_err());
        assert_eq!(doc.bytes(), &*before);
        assert_eq!(doc.revision(), 0);
    }
    Ok(())
}

#[test]
fn sort_mixed_formula_dates_numbers_text_and_logicals() -> Result<()> {
    let mut file = Workbook::new();
    let ws = file.add_worksheet();
    ws.write(0, 0, "20")?.write(0, 1, "text")?;
    ws.write(1, 0, true)?.write(1, 1, "logical")?;
    ws.write_formula(2, 0, "=DATE(2025,1,1)")?
        .write(2, 1, "date")?;
    ws.write(3, 0, 5)?.write(3, 1, "number")?;
    let mut doc = Session::from_workbook(&mut file)?;
    doc.sort_range("Sheet1", "A1:B5", 1, false, false)?;
    let values = grid(&mut doc)?;
    for (row, label) in ["number", "date", "text", "logical"].iter().enumerate() {
        assert_eq!(values[row][1]["value"], *label);
    }
    let before = doc.snapshot();
    let revision = doc.revision();
    doc.sort_range("Sheet1", "A1:B5", 1, false, false)?;
    assert_eq!(doc.bytes(), &*before);
    assert_eq!(doc.revision(), revision);
    Ok(())
}
