use rusty_office::{
    Result, Session,
    excel::{self, sort::SortLevel},
    rust_xlsxwriter::{Format, Url, Workbook},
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

fn level(column: u32, descending: bool) -> SortLevel {
    SortLevel { column, descending }
}

#[test]
fn sort_three_levels_roundtrip_links_styles_and_formulas() -> Result<()> {
    let mut book = Workbook::new();
    let sheet = book.add_worksheet();
    let bold = Format::new().set_bold();
    sheet
        .write(0, 1, "Регион")?
        .write(0, 2, "Цена")?
        .write(0, 3, "Приоритет")?
        .write(0, 4, "Заказ")?
        .write(0, 5, "Итого")?
        .write(0, 6, 2)?;
    for (row, region, amount, priority, id) in [
        (1, "Юг", 10, 3, "A"),
        (2, "север", 20, 2, "B"),
        (3, "Север", 40, 4, "C"),
        (4, "Север", 20, 1, "D"),
        (5, "Север", 20, 1, "E"),
        (6, "Север", 0, 1, "F"),
        (7, "", 100, 1, "G"),
        (8, "", 101, 2, "H"),
    ] {
        sheet.write(row, 1, region)?.write(row, 3, priority)?;
        if amount > 0 {
            sheet.write(row, 2, amount)?;
        }
        match id {
            "D" => {
                sheet.write_url(
                    row,
                    4,
                    Url::new("https://example.org/doc/4")
                        .set_text(id)
                        .set_tip("Открыть"),
                )?;
            }
            "C" => {
                sheet.write_with_format(row, 4, id, &bold)?;
            }
            "A" => {
                sheet.write_url(row, 4, Url::new("internal:Sheet1!G1").set_text(id))?;
            }
            _ => {
                sheet.write(row, 4, id)?;
            }
        }
        sheet.write_formula(row, 5, format!("=$C{}*$G$1", row + 1).as_str())?;
    }
    sheet.write_url(1, 0, "https://example.org/fixed")?;
    sheet.write_formula(1, 6, "=F2+1")?;
    let mut doc = Session::from_workbook(&mut book)?;
    let before = doc.snapshot();
    let relationships = "xl/worksheets/_rels/sheet1.xml.rels";
    let rels = part(&doc, relationships)?;
    let request = json!({
        "op":"sort_range","sheet":"Sheet1","range":"B1:F9","header":true,"revision":0,
        "column":2,"descending":false,
        "then_by":[{"column":6,"descending":true},{"column":4,"descending":false}]
    });
    let result: Value = serde_json::from_slice(&doc.request(&serde_json::to_vec(&request)?)?)?;
    assert_eq!(result["result"]["coverage"], "complete");
    assert_eq!(doc.revision(), 1);
    let sorted = doc.snapshot();
    assert!(doc.request(&serde_json::to_vec(&request)?).is_err());
    let mut loaded = Session::from_bytes(sorted.clone())?;
    let values = excel::range(loaded.workbook()?, "Sheet1", "A1", 9, 7)?;
    for (r, title) in ["Заказ", "C", "D", "E", "B", "F", "A", "H", "G"]
        .into_iter()
        .enumerate()
    {
        assert_eq!(values[r][4]["value"], title, "row {}", r + 1);
    }
    assert_eq!(values[1][6]["value"].as_f64(), Some(81.0));
    assert_eq!(values[5][2]["value"], Value::Null);
    assert_eq!(rels, part(&loaded, relationships)?);
    let sheet_xml = part(&loaded, "xl/worksheets/sheet1.xml")?;
    let xml = roxmltree::Document::parse(&sheet_xml)?;
    let link = |at: &str| {
        xml.descendants()
            .find(|n| n.has_tag_name("hyperlink") && n.attribute("ref") == Some(at))
            .unwrap()
    };
    assert_eq!(link("E3").attribute("tooltip"), Some("Открыть"));
    assert_eq!(link("E7").attribute("location"), Some("Sheet1!G1"));
    assert!(link("A2").attributes().any(|a| a.name() == "id"));
    assert!(
        xml.descendants()
            .any(|n| n.has_tag_name("c") && n.attribute("r") == Some("E2") && n.has_attribute("s"))
    );
    assert!(xml.descendants().any(|n| n.has_tag_name("f")
        && n.text() == Some("$C2*$G$1")
        && n.parent().unwrap().attribute("r") == Some("F2")));
    doc.undo()?;
    assert_eq!(doc.bytes(), &*before);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*sorted);
    Ok(())
}

#[test]
fn case_handling_blank_keys_and_stable_ties() -> Result<()> {
    let mut book = Workbook::new();
    let ws = book.add_worksheet();
    ws.write(0, 0, "Омск")?
        .write(0, 1, "a")?
        .write(0, 2, "first")?;
    ws.write(1, 0, "Омск")?
        .write(1, 1, "A")?
        .write(1, 2, "second")?;
    ws.write(2, 0, "Омск")?.write(2, 2, "blank")?;
    ws.write(3, 0, "Омск")?
        .write(3, 1, "A")?
        .write(3, 2, "third")?;
    let mut doc = Session::from_workbook(&mut book)?;
    for (case_sensitive, expected) in [
        (false, ["first", "second", "third", "blank"]),
        (true, ["second", "third", "first", "blank"]),
    ] {
        doc.sort_range_by(
            "Sheet1",
            "A1:C4",
            &[level(1, true), level(2, false)],
            false,
            case_sensitive,
        )?;
        let rows = excel::range(doc.workbook()?, "Sheet1", "C1", 4, 1)?;
        for (r, id) in expected.iter().enumerate() {
            assert_eq!(rows[r][0]["value"], *id);
        }
    }
    Ok(())
}

#[test]
fn reject_ambiguous_priorities_and_unknown_fields_atomically() -> Result<()> {
    let mut book = Workbook::new();
    let ws = book.add_worksheet();
    ws.write(0, 1, 42)?.write(1, 1, 21)?;
    let mut doc = Session::from_workbook(&mut book)?;
    let before = doc.snapshot();
    for levels in [
        vec![],
        vec![level(2, false), level(2, true)],
        vec![level(2, false), level(1, true)],
        vec![level(2, false), level(67, true)],
        (2..=66).map(|c| level(c, false)).collect(),
    ] {
        assert!(
            doc.sort_range_by("Sheet1", "B1:BN2", &levels, false, false)
                .is_err()
        );
    }
    let bogus = json!({"op":"sort_range","sheet":"Sheet1","range":"B1:D2","header":false,
        "column":2,"descending":false,"then_by":[{"column":3,"descending":true,"desc":false}]});
    assert!(doc.request(&serde_json::to_vec(&bogus)?).is_err());
    assert_eq!(doc.bytes(), &*before);
    assert_eq!(doc.revision(), 0);
    let limits: Vec<_> = (2..=65).map(|c| level(c, false)).collect();
    doc.sort_range_by("Sheet1", "B1:BN2", &limits, false, false)?;
    assert_eq!(doc.revision(), 1);
    Ok(())
}

fn with_sheet(doc: &Session, xml: &str) -> Result<Session> {
    use std::io::Write;
    use zip::{ZipWriter, write::SimpleFileOptions};
    let path = "xl/worksheets/sheet1.xml";
    let mut zip = ZipArchive::new(Cursor::new(doc.bytes()))?;
    let mut output = ZipWriter::new(Cursor::new(Vec::new()));
    for i in 0..zip.len() {
        let file = zip.by_index_raw(i)?;
        if file.name()? != path {
            output.raw_copy_file(file)?;
        }
    }
    output.start_file(path, SimpleFileOptions::default())?;
    output.write_all(xml.as_bytes())?;
    Session::from_bytes(output.finish()?.into_inner())
}

#[test]
fn shared_formulas_cross_selection_and_drive_secondary_sort() -> Result<()> {
    let mut book = Workbook::new();
    let ws = book.add_worksheet();
    ws.write(0, 3, 2)?;
    for (row, value) in [100, 25, 30, 12, 70].into_iter().enumerate() {
        ws.write(row as u32, 0, "group")?
            .write(row as u32, 1, value)?
            .write_formula(row as u32, 2, format!("=$B{}*$D$1", row + 1).as_str())?;
    }
    let base = Session::from_workbook(&mut book)?;
    let path = "xl/worksheets/sheet1.xml";
    let mut xml = part(&base, path)?.replace(
        "<f>$B1*$D$1</f>",
        r#"<f t="shared" si="7" ref="C1:C5">$B1*$D$1</f>"#,
    );
    for row in 2..=5 {
        xml = xml.replace(&format!("<f>$B{row}*$D$1</f>"), r#"<f t="shared" si="7"/>"#);
    }
    assert_eq!(xml.matches("shared").count(), 5);
    // The master claims a sixth row with no follower. Reject the operation
    // before replacing any formulas, even when the missing row isn't selected.
    let incomplete = xml.replace("C1:C5", "C1:C6");
    let mut broken = with_sheet(&base, &incomplete)?;
    let snapshot = broken.snapshot();
    assert!(
        broken
            .sort_range("Sheet1", "A2:C4", 2, false, false)
            .is_err()
    );
    assert_eq!(broken.bytes(), &*snapshot);
    assert_eq!(broken.revision(), 0);
    let mut doc = with_sheet(&base, &xml)?;
    let original = doc.snapshot();
    doc.sort_range_by(
        "Sheet1",
        "A2:C4",
        &[level(1, false), level(3, true)],
        false,
        false,
    )?;
    let text = part(&doc, path)?;
    assert!(!text.contains("shared"));
    let mut loaded = Session::from_bytes(doc.snapshot())?;
    let values = excel::range(loaded.workbook()?, "Sheet1", "B1", 5, 2)?;
    for (r, value) in [100., 30., 25., 12., 70.].into_iter().enumerate() {
        assert_eq!(values[r][0]["value"].as_f64(), Some(value));
        assert_eq!(values[r][1]["value"].as_f64(), Some(value * 2.));
        assert!(text.contains(&format!("<f>$B{}*$D$1</f>", r + 1)));
    }
    doc.undo()?;
    assert_eq!(doc.bytes(), &*original);
    // A sort that changes nothing must not expand the source XML on disk.
    doc.sort_range("Sheet1", "A2:C4", 1, false, false)?;
    assert_eq!(doc.bytes(), &*original);
    Ok(())
}

#[test]
fn multi_cell_link_rejects_sort_before_writing() -> Result<()> {
    let mut book = Workbook::new();
    book.add_worksheet()
        .write(0, 0, 9)?
        .write(1, 0, 1)?
        .write_url(0, 1, "https://example.org/")?;
    let base = Session::from_workbook(&mut book)?;
    let xml = part(&base, "xl/worksheets/sheet1.xml")?
        .replace(r#"<hyperlink ref="B1""#, r#"<hyperlink ref="B1:B2""#);
    assert!(xml.contains("B1:B2"));
    let mut doc = with_sheet(&base, &xml)?;
    let original = doc.snapshot();
    assert!(doc.sort_range("Sheet1", "A1:B2", 1, false, false).is_err());
    assert_eq!(doc.bytes(), &*original);
    assert_eq!(doc.revision(), 0);
    Ok(())
}
