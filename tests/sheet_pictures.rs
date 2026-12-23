use rusty_office::{Result, Session, rust_xlsxwriter as writer};
use serde_json::{Value, json};
use std::io::{Cursor, Read};

const PNG: &str =
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=";

fn run(s: &mut Session, req: Value) -> Result<Value> {
    Ok(s.execute(serde_json::from_value(req)?)?["result"].take())
}
fn picture(s: &mut Session, pic: Value) -> Result<Value> {
    run(
        s,
        json!({"op":"edit_sheet_picture","sheet":"Sheet1","picture":pic}),
    )
}
fn insert() -> Value {
    json!({"action":"insert","at":"D2","width_px":80,"height_px":48,"png":PNG,"alt":"Фото <1> & \"2\""})
}
fn part(s: &Session, name: &str) -> Result<String> {
    let mut zip = zip::ZipArchive::new(Cursor::new(s.bytes()))?;
    let mut text = String::new();
    zip.by_name(name)?.read_to_string(&mut text)?;
    Ok(text)
}

#[test]
fn picture_lifecycle_preserves_chart_values_and_undo() -> Result<()> {
    let mut book = writer::Workbook::new();
    let sheet = book.add_worksheet();
    sheet.write(0, 0, "Month")?.write(1, 0, 4)?.write(2, 0, 7)?;
    let mut chart = writer::Chart::new(writer::ChartType::Line);
    chart.add_series().set_values(("Sheet1", 1, 0, 2, 0));
    sheet.insert_chart(9, 8, &chart)?;
    let mut s = Session::from_workbook(&mut book)?;
    let chart = part(&s, "xl/charts/chart1.xml")?;
    let xml = part(&s, "xl/worksheets/sheet1.xml")?;
    let id = picture(&mut s, insert())?["id"].clone();
    assert_eq!(s.sheet_pictures("Sheet1")?[0]["alt"], "Фото <1> & \"2\"");
    let original = s.snapshot();
    let mut s = Session::from_bytes(original.clone())?;
    picture(
        &mut s,
        json!({"action":"update","id":id,"at":"C4","offset_x":5,"offset_y":3,
        "width_px":120,"height_px":72,"alt":"Копия\nстрока 2\tтест","png":PNG}),
    )?;
    assert_eq!(part(&s, "xl/worksheets/sheet1.xml")?, xml);
    let list = s.sheet_pictures("Sheet1")?;
    let p = &list[0];
    assert_eq!(p["width_px"], 120);
    assert_eq!(p["offset_x"], 5);
    assert_eq!(p["at"], "C4");
    assert_eq!(p["alt"], "Копия\nстрока 2\tтест");
    s.undo()?;
    assert_eq!(s.bytes(), &*original);
    s.redo()?;
    run(
        &mut s,
        json!({"op":"shift_cells","sheet":"Sheet1","axis":"row","index":4,"count":3,"delete":false}),
    )?;
    assert_eq!(s.sheet_pictures("Sheet1")?[0]["at"], "C7");
    picture(&mut s, json!({"action":"delete","id":id}))?;
    assert_eq!(s.sheet_pictures("Sheet1")?, json!([]));
    assert_eq!(part(&s, "xl/charts/chart1.xml")?, chart);
    let mut z = zip::ZipArchive::new(Cursor::new(s.bytes()))?;
    for i in 0..z.len() {
        assert!(!z.by_index_raw(i)?.name()?.starts_with("xl/media/"));
    }
    Ok(())
}

#[test]
fn picture_validation_rejects_bad_data_protection_and_conflicts() -> Result<()> {
    let mut s = Session::new_excel(&[])?;
    let initial = s.snapshot();
    for (name, value) in [
        ("png", json!("AAAA")),
        ("width_px", json!(0)),
        ("height_px", json!(8193)),
        ("at", json!("XFE1")),
    ] {
        let mut op = insert();
        op[name] = value;
        assert!(picture(&mut s, op).is_err());
    }
    assert!(
        run(
            &mut s,
            json!({"op":"edit_sheet_picture","sheet":"Sheet1","picture":insert(),"revision":42})
        )
        .is_err()
    );
    assert_eq!(s.bytes(), &*initial);
    let mut wb = writer::Workbook::new();
    wb.add_worksheet().protect();
    let mut s = Session::from_workbook(&mut wb)?;
    assert!(picture(&mut s, insert()).is_err());
    assert!(!s.can_undo());
    Ok(())
}

#[test]
fn table_style_is_atomic_and_reuses_cell_definitions() -> Result<()> {
    let mut book = writer::Workbook::new();
    let sheet = book.add_worksheet();
    sheet.write(0, 0, "Цена")?.write_with_format(
        1,
        0,
        2.4,
        &writer::Format::new().set_num_format("0.0000").set_italic(),
    )?;
    let mut s = Session::from_workbook(&mut book)?;
    let req = json!({"op":"change_layout","sheet":"Sheet1","changes":[{"action":"table_style","range":"A1:C8","header":true,"bands":true,"accent":"116655","stripe":"DCEEDD"}]});
    let old = s.snapshot();
    run(&mut s, req.clone())?;
    let styles = part(&s, "xl/styles.xml")?;
    assert!(styles.contains("FF116655") && styles.contains("FFDCEEDD"));
    assert!(styles.contains(r#"<b/><sz val="11"/><color rgb="FFFFFFFF"/>"#));
    s.undo()?;
    assert_eq!(s.bytes(), &*old);
    s.redo()?;
    run(&mut s, req.clone())?;
    assert_eq!(part(&s, "xl/styles.xml")?, styles);
    let last = s.snapshot();
    let mut plain = req.clone();
    plain["changes"][0]["header"] = json!(false);
    run(&mut s, plain)?;
    assert!(part(&s, "xl/styles.xml")?.contains("FF233348"));
    s.undo()?;
    let mut fail = req;
    fail["changes"][0]["range"] = json!("A1:XFD100");
    assert!(run(&mut s, fail).is_err());
    assert_eq!(s.bytes(), &*last);
    Ok(())
}

#[test]
fn shared_picture_and_url_survive_until_last_delete() -> Result<()> {
    use base64::{Engine as _, engine::general_purpose::STANDARD};
    let mut book = writer::Workbook::new();
    let sheet = book.add_worksheet();
    let pic = writer::Image::new_from_buffer(&STANDARD.decode(PNG).unwrap())?
        .set_url("https://example.org/shared-logo")?;
    sheet.insert_image(0, 0, &pic)?;
    sheet.insert_image(10, 4, &pic)?;
    let mut s = Session::from_workbook(&mut book)?;
    let items = s.sheet_pictures("Sheet1")?;
    let rels = "xl/drawings/_rels/drawing1.xml.rels";
    assert!(part(&s, rels)?.contains("shared-logo"));
    picture(&mut s, json!({"action":"delete","id":items[0]["id"]}))?;
    assert_eq!(s.sheet_pictures("Sheet1")?[0], items[1]);
    assert!(part(&s, rels)?.contains("shared-logo"));
    picture(&mut s, json!({"action":"delete","id":items[1]["id"]}))?;
    assert!(!part(&s, rels)?.contains("shared-logo"));
    assert_eq!(s.sheet_pictures("Sheet1")?, json!([]));
    Ok(())
}
