use rusty_office::{
    Error, Format, Result, Session,
    excel::{self, Address},
    protocol::Export,
    rust_xlsxwriter as writer,
};
use serde_json::{Value, json};

fn call(doc: &mut Session, value: Value) -> Result<Value> {
    let data = doc.request(&serde_json::to_vec(&value)?)?;
    Ok(serde_json::from_slice::<Value>(&data)?["result"].take())
}

#[test]
fn word_roundtrip_history_and_failed_batch() -> Result<()> {
    let mut doc = Session::new_word()?;
    let original = doc.snapshot();
    let result = call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"paragraph","text":"Смета — март","align":"center","font":{"bold":true,"points":18,"color":"123456"}},
            {"op":"paragraph","text":"Заказчик: Ирина"},
            {"op":"replace","find":"Ирина","with":"Ольга"},
            {"op":"table","rows":[["Товар","Руб."],["Книга","120"]]},
            {"op":"list_item","text":"Доставка","numbered":true},
            {"op":"header","text":"Москва"},
            {"op":"footer","text":"Приложение"}
        ]}),
    )?;
    assert_eq!(result[2], 1);
    let edited = doc.snapshot();
    let mut reopened = Session::from_bytes(edited.clone())?;
    assert_eq!(reopened.format(), Format::Docx);
    assert!(reopened.word()?.text().contains("Ольга"));
    assert_eq!(reopened.word()?.header_text().as_deref(), Some("Москва"));
    assert_eq!(
        call(&mut reopened, json!({"op":"table","index":0}))?[1][0],
        "Книга"
    );
    let runs = call(
        &mut reopened,
        json!({"op":"paragraphs","start":0,"count":1}),
    )?;
    assert_eq!(runs[0]["runs"][0]["bold"], true);
    assert!(call(&mut doc,json!({"op":"word","edits":[{"op":"paragraph","text":"abc"},{"op":"delete","paragraph":333}]})).is_err());
    assert_eq!(doc.bytes(), &*edited);
    assert!(!doc.word()?.text().contains("abc"));
    assert!(matches!(
        call(&mut doc, json!({"op":"undo","revision":0})),
        Err(Error::Conflict)
    ));
    doc.undo()?;
    assert_eq!(doc.bytes(), &*original);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*edited);
    doc.undo()?;
    doc.edit_word(|d| {
        d.add_paragraph("другое");
        Ok(())
    })?;
    assert!(!doc.can_redo());
    Ok(())
}

#[test]
fn word_comments_and_unicode_runs() -> Result<()> {
    let mut doc = Session::new_word()?;
    call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"paragraph","text":"Итог 2026"},
            {"op":"split_run","paragraph":0,"run":0,"offset":4},
            {"op":"format_run","paragraph":0,"run":1,"font":{"italic":true}},
            {"op":"comment","anchor":"Итог","text":"Сверить","author":"Анна"}
        ]}),
    )?;
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    assert_eq!(
        call(&mut reopened, json!({"op":"comments"}))?[0]["text"],
        "Сверить"
    );
    assert_eq!(reopened.word()?.paragraph(0).unwrap().text(), "Итог 2026");
    Ok(())
}

#[test]
fn native_rendering() -> Result<()> {
    let mut doc = Session::new_word()?;
    doc.edit_word(|d| {
        d.add_paragraph("Тест 123");
        Ok(())
    })?;
    assert!(doc.export(Export::Pdf)?.starts_with(b"%PDF-"));
    assert!(
        doc.export(Export::Png { page: 0, dpi: 72.0 })?
            .starts_with(b"\x89PNG")
    );
    assert!(
        doc.export(Export::Png {
            page: 32,
            dpi: 72.0
        })
        .is_err()
    );
    Ok(())
}

#[test]
fn addresses() {
    assert_eq!(
        Address::parse("$xfd$1048576").unwrap(),
        Address {
            row: 1048576,
            column: 16384
        }
    );
    for addr in [
        "A0",
        "XFE1",
        "A1048577",
        "",
        "A01",
        "AA+1",
        "a",
        "A2:B3",
        "Я1",
        "🐈",
        "1",
        "$1",
        "AA99999999999999",
    ] {
        assert!(Address::parse(addr).is_err(), "{addr}");
    }
}

#[test]
fn excel_recalculate_and_reopen() -> Result<()> {
    let mut doc = Session::new_excel(&["Цена".into(), "Отчёт".into()])?;
    let start = doc.snapshot();
    let receipt = call(
        &mut doc,
        json!({"op":"excel","revision":0,"edits":[
            {"sheet":"Цена","at":"A1","values":[[3,4],[12,7],["=1+1",true]]},
            {"sheet":"Отчёт","at":"B2","values":[[{"formula":"=SUM('Цена'!A1:B2)"},{"formula":"IF(B2<30,\"да\",\"нет\")"}]]}
        ]}),
    )?;
    assert_eq!(receipt["formulas"], 2);
    assert_eq!(receipt["errors"], 0);
    let mut doc2 = Session::from_bytes(doc.snapshot())?;
    let values = excel::range(doc2.workbook()?, "Отчёт", "B2", 1, 2)?;
    assert_eq!(values[0][0]["value"].as_f64(), Some(26.0));
    assert_eq!(values[0][1]["value"], "да");
    assert_eq!(
        excel::range(doc2.workbook()?, "Цена", "A3", 1, 2)?[0][0]["value"],
        "=1+1"
    );
    call(
        &mut doc2,
        json!({"op":"excel","edits":[{"sheet":"Цена","at":"A1","values":[[14]]}]}),
    )?;
    assert_eq!(
        excel::range(doc2.workbook()?, "Отчёт", "C2", 1, 1)?[0][0]["value"],
        "нет"
    );
    doc.undo()?;
    assert_eq!(doc.bytes(), &*start);
    Ok(())
}

#[test]
fn excel_rollback_and_preservation() -> Result<()> {
    let mut wb = writer::Workbook::new();
    let sheet = wb.add_worksheet();
    let format = writer::Format::new().set_bold().set_num_format("#,##0.00");
    sheet
        .write_number_with_format(0, 0, 9, &format)?
        .write_formula(0, 1, "=A1*2")?;
    sheet.merge_range(2, 0, 2, 2, "Объединено", &format)?;
    let mut doc = Session::from_workbook(&mut wb)?;
    let start = doc.snapshot();
    let mut unchanged = Session::from_bytes(start.clone())?;
    let read = excel::range(unchanged.workbook()?, "Sheet1", "B1", 1, 1)?;
    assert_eq!(read[0][0]["value"].as_f64(), Some(18.0));
    assert_eq!(unchanged.bytes(), &*start);
    let result = call(
        &mut doc,
        json!({"op":"excel","edits":[
            {"sheet":"Sheet1","at":"A1","values":[[80]]},
            {"sheet":"Sheet1","at":"B3","values":[[0]]}
        ]}),
    );
    assert!(result.is_err());
    assert_eq!(doc.bytes(), &*start);
    assert_eq!(
        excel::range(doc.workbook()?, "Sheet1", "A1", 1, 1)?[0][0]["value"].as_f64(),
        Some(9.0)
    );
    call(
        &mut doc,
        json!({"op":"excel","edits":[{"sheet":"Sheet1","at":"A1","values":[[10]]}]}),
    )?;
    assert_eq!(
        excel::range(doc.workbook()?, "Sheet1", "B1", 1, 1)?[0][0]["value"].as_f64(),
        Some(20.0)
    );
    Ok(())
}

#[test]
fn malformed_package_and_requests() -> Result<()> {
    assert!(Session::from_bytes(vec![0; 128]).is_err());
    let mut doc = Session::new_word()?;
    assert!(
        doc.request(br#"{"op":"word","edits":[{"op":"paragraph","text":"bad","bold":true}]}"#)
            .is_err()
    );
    assert!(doc.request(br#"{"op":"excel","edits":[]}"#).is_err());
    assert_eq!(doc.revision(), 0);
    Ok(())
}

#[test]
fn layout_and_protected_content() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    call(
        &mut doc,
        json!({"op":"excel","edits":[{"sheet":"Sheet1","at":"A1","values":[["Итого",30],["Заказ",25]]}]}),
    )?;
    let before = doc.snapshot();
    let fail = call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[
            {"action":"column_width","column":1,"width":20},
            {"action":"merge","range":"A1:B1"}
        ]}),
    );
    assert!(fail.is_err());
    assert_eq!(doc.bytes(), &*before);
    call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[
            {"action":"freeze","rows":1,"columns":1},
            {"action":"style","range":"A1:B1","format":{"bold":true,"color":"F4AACC","fill":"003366","points":14}},
            {"action":"column_width","column":1,"width":23},
            {"action":"row_height","row":1,"points":27},
            {"action":"merge","range":"B2:D2"}
        ]}),
    )?;
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    let layout = call(&mut reopened, json!({"op":"layout","sheet":"Sheet1"}))?;
    assert_eq!(layout["merges"][0], "B2:D2");
    assert_eq!(layout["pane"]["top_left"], "B2");
    assert_eq!(layout["columns"][0]["width"], "23");
    assert_eq!(layout["rows"][0]["height"], "27");
    call(
        &mut reopened,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[
            {"action":"unmerge","range":"B2:D2"},{"action":"freeze","rows":0,"columns":0}
        ]}),
    )?;
    let layout = call(&mut reopened, json!({"op":"layout","sheet":"Sheet1"}))?;
    assert_eq!(layout["merges"], json!([]));
    assert!(layout["pane"].is_null());
    Ok(())
}

#[test]
fn append_sheet_and_cross_sheet_references() -> Result<()> {
    let mut doc = Session::new_excel(&["Продажи".into()])?;
    doc.add_sheet("Итого & НДС")?;
    assert!(doc.add_sheet("продажи").is_err());
    assert!(doc.add_sheet("a/b").is_err());
    call(
        &mut doc,
        json!({"op":"excel","edits":[
            {"sheet":"Продажи","at":"D2","values":[[100]]},
            {"sheet":"Итого & НДС","at":"A1","values":[[{"formula":"='Продажи'!D2*1.2"}]]}
        ]}),
    )?;
    let mut saved = Session::from_bytes(doc.snapshot())?;
    assert_eq!(
        saved.workbook()?.sheet_names(),
        vec!["Продажи", "Итого & НДС"]
    );
    assert_eq!(
        excel::range(saved.workbook()?, "Итого & НДС", "A1", 1, 1)?[0][0]["value"].as_f64(),
        Some(120.0)
    );
    Ok(())
}

#[test]
fn append_preserves_styles_unicode_and_xml() -> Result<()> {
    let mut doc = Session::new_word()?;
    call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"paragraph","text":" пример <🚀> & текст ","font":{"bold":true,"color":"238177"}},
            {"op":"paragraph","text":"Вторая строка","align":"right","new_page":true}
        ]}),
    )?;
    let mut saved = Session::from_bytes(doc.snapshot())?;
    let first = saved.word()?.paragraph(0).unwrap();
    assert_eq!(first.text(), " пример <🚀> & текст ");
    assert!(first.runs().next().unwrap().is_bold());
    assert!(saved.word()?.paragraph(1).unwrap().is_page_break_before());
    let last = doc.snapshot();
    let result = call(
        &mut doc,
        json!({"op":"word","edits":[{"op":"paragraph","text":"invalid\u{1}"}]}),
    );
    assert!(result.is_err());
    assert_eq!(doc.bytes(), &*last);
    Ok(())
}

#[test]
fn formula_replacement_clear_and_invalid_expression() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    let start = doc.snapshot();
    let bad = call(
        &mut doc,
        json!({"op":"excel","edits":[{"sheet":"Sheet1","at":"B2","values":[[7,{"formula":"=1+"}]]}]}),
    );
    assert!(bad.is_err());
    assert_eq!(doc.bytes(), &*start);
    call(
        &mut doc,
        json!({"op":"excel","edits":[
            {"sheet":"Sheet1","at":"A1","values":[[3,{"formula":"=A1+1"}]]},
            {"sheet":"Sheet1","at":"B1","values":[[{"formula":"=A1+2"}]]}
        ]}),
    )?;
    call(
        &mut doc,
        json!({"op":"excel","edits":[{"sheet":"Sheet1","at":"B1","values":[[{"formula":"=A1*4"}]]}]}),
    )?;
    assert_eq!(
        excel::range(doc.workbook()?, "Sheet1", "B1", 1, 1)?[0][0]["value"].as_f64(),
        Some(12.0)
    );
    call(
        &mut doc,
        json!({"op":"excel","edits":[{"sheet":"Sheet1","at":"B1","values":[[null]]}]}),
    )?;
    let cell = excel::range(doc.workbook()?, "Sheet1", "B1", 1, 1)?;
    assert!(cell[0][0]["formula"].is_null());
    assert!(cell[0][0]["value"].is_null());
    Ok(())
}

#[test]
fn new_workbook_cache_and_repeated_edits() -> Result<()> {
    let mut wb = writer::Workbook::new();
    wb.add_worksheet()
        .write(0, 0, 9)?
        .write_formula(0, 1, "=A1*2")?;
    let mut doc = Session::from_workbook(&mut wb)?;
    use std::io::{Cursor, Read};
    let mut archive = zip::ZipArchive::new(Cursor::new(doc.snapshot()))?;
    let mut xml = String::new();
    archive
        .by_name("xl/worksheets/sheet1.xml")?
        .read_to_string(&mut xml)?;
    assert!(xml.contains("<v>18</v>"));
    for n in [2, 3, 7, 9] {
        let reply = call(
            &mut doc,
            json!({"op":"excel","edits":[{"sheet":"Sheet1","at":"A1","values":[[n]]}]}),
        )?;
        assert_eq!(reply["coverage"], "complete");
        assert_eq!(
            excel::range(doc.workbook()?, "Sheet1", "B1", 1, 1)?[0][0]["value"].as_f64(),
            Some((2 * n) as f64)
        );
    }
    Ok(())
}

#[test]
fn targeted_edit_keeps_other_runs_and_respects_character_boundaries() -> Result<()> {
    let mut doc = Session::new_word()?;
    call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"paragraph","text":"А🚲Б","font":{"bold":true}},
            {"op":"append_run","paragraph":0,"text":" дом","font":{"italic":true}},
            {"op":"paragraph","text":"дом"}
        ]}),
    )?;
    let result = call(
        &mut doc,
        json!({"op":"word","revision":1,"edits":[
            {"op":"splice","paragraph":0,"run":0,"start":1,"end":2,"text":"🤝!"},
            {"op":"replace_in","paragraph":0,"find":"дом","with":"город","expected":1}
        ]}),
    )?;
    assert_eq!(result, json!([3, 1]));
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    let first = reopened.word()?.paragraph(0).unwrap();
    assert_eq!(first.text(), "А🤝!Б город");
    assert!(first.runs().next().unwrap().is_bold());
    assert!(first.runs().nth(1).unwrap().is_italic());
    assert_eq!(reopened.word()?.paragraph(1).unwrap().text(), "дом");
    let conflict = call(
        &mut reopened,
        json!({"op":"word","edits":[
            {"op":"replace_in","paragraph":0,"find":"город","with":"посёлок","expected":2}
        ]}),
    );
    assert!(matches!(conflict, Err(Error::Conflict)));
    assert_eq!(doc.bytes(), reopened.bytes());
    Ok(())
}

#[test]
fn protected_worksheet_rejects_batch_without_modifying_other_sheets() -> Result<()> {
    let mut wb = writer::Workbook::new();
    wb.add_worksheet()
        .set_name("Open")?
        .write(0, 0, "sheetProtection")?;
    wb.add_worksheet()
        .set_name("Locked")?
        .write(0, 0, 9)?
        .protect();
    let mut doc = Session::from_workbook(&mut wb)?;
    assert_eq!(
        call(&mut doc, json!({"op":"layout","sheet":"Locked"}))?["protected"],
        true
    );
    let initial = doc.snapshot();
    let batch = json!({"op":"excel","edits":[
        {"sheet":"Open","at":"A1","values":[[32]]},
        {"sheet":"Locked","at":"A1","values":[[{"formula":"=2*4"}]]}
    ]});
    assert!(call(&mut doc, batch).is_err());
    assert_eq!(doc.bytes(), &*initial);
    assert!(!doc.can_undo());
    call(
        &mut doc,
        json!({"op":"excel","edits":[{"sheet":"Open","at":"A1","values":[[32]]}]}),
    )?;
    assert_eq!(
        excel::range(doc.workbook()?, "Locked", "A1", 1, 1)?[0][0]["value"].as_f64(),
        Some(9.0)
    );
    Ok(())
}

#[test]
fn strict_word_preserves_dialect_and_rejects_lossy_changes() -> Result<()> {
    use std::io::{Cursor, Read, Write};
    const NS: &str = "http://purl.oclc.org/ooxml/wordprocessingml/main";
    const REL: &str = "http://purl.oclc.org/ooxml/officeDocument/relationships";
    let rels = format!(
        r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{REL}/officeDocument" Target="word/document.xml"/></Relationships>"#
    );
    let main = format!(
        r#"<w:document xmlns:w="{NS}" xmlns:r="{REL}"><w:body><w:p><w:r><w:t>{NS}</w:t></w:r></w:p><w:sectPr/></w:body></w:document>"#
    );
    let types = r#"<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>"#;
    let mut pkg = zip::ZipWriter::new(Cursor::new(Vec::new()));
    for (name, data) in [
        ("[Content_Types].xml", types),
        ("_rels/.rels", &rels),
        ("word/document.xml", &main),
    ] {
        pkg.start_file(name, zip::write::SimpleFileOptions::default())?;
        pkg.write_all(data.as_bytes())?;
    }
    let mut doc = Session::from_bytes(pkg.finish()?.into_inner())?;
    let original = doc.snapshot();
    assert!(doc.is_strict());
    assert_eq!(doc.word()?.text().trim(), NS);
    call(
        &mut doc,
        json!({"op":"word","edits":[{"op":"paragraph","text":"А & Б"}]}),
    )?;
    let changed = doc.snapshot();
    let mut zip = zip::ZipArchive::new(Cursor::new(changed.clone()))?;
    let mut xml = String::new();
    zip.by_name("word/document.xml")?.read_to_string(&mut xml)?;
    let parsed = roxmltree::Document::parse(&xml).unwrap();
    assert_eq!(
        parsed
            .descendants()
            .filter(|n| n.has_tag_name((NS, "p")))
            .count(),
        2
    );
    assert_eq!(
        parsed
            .descendants()
            .filter(|n| n.has_tag_name((NS, "t")))
            .filter_map(|n| n.text())
            .collect::<Vec<_>>(),
        [NS, "А & Б"]
    );
    let mut saved_rels = String::new();
    zip.by_name("_rels/.rels")?
        .read_to_string(&mut saved_rels)?;
    assert_eq!(saved_rels, rels);
    assert!(
        call(
            &mut doc,
            json!({"op":"word","edits":[{"op":"replace","find":"А","with":"В"}]})
        )
        .is_err()
    );
    assert_eq!(doc.bytes(), &*changed);
    doc.undo()?;
    assert_eq!(doc.bytes(), &*original);
    Ok(())
}

#[test]
fn size_empty_rows_and_batch_columns_without_creating_data() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    let original = doc.snapshot();
    let mut changes = vec![
        json!({"action":"row_height","row":9,"points":30}),
        json!({"action":"row_height","row":2,"points":18}),
        json!({"action":"row_height","row":1048576,"points":22}),
        json!({"action":"row_height","row":9,"points":21.5}),
    ];
    changes.extend(
        (2..=121)
            .rev()
            .map(|i| json!({"action":"column_width","column":i,"width":i})),
    );
    changes.push(json!({"action":"column_width","column":4,"width":13.75}));
    call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":changes}),
    )?;
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    let layout = call(&mut reopened, json!({"op":"layout","sheet":"Sheet1"}))?;
    assert_eq!(layout["dimension"], "A1");
    assert_eq!(
        layout["rows"],
        json!([
            {"row":"2","height":"18","hidden":null},
            {"row":"9","height":"21.5","hidden":null},
            {"row":"1048576","height":"22","hidden":null}
        ])
    );
    assert_eq!(layout["columns"].as_array().unwrap().len(), 120);
    assert_eq!(layout["columns"][2]["width"], "13.75");
    assert_eq!(layout["columns"][119]["last"], "121");
    doc.undo()?;
    assert_eq!(doc.bytes(), &*original);
    doc.redo()?;
    let before = doc.snapshot();
    for row in [0, 1048577] {
        assert!(
            call(
                &mut doc,
                json!({"op":"change_layout","sheet":"Sheet1","changes":[
                    {"action":"column_width","column":3,"width":30},
                    {"action":"row_height","row":row,"points":32}
                ]})
            )
            .is_err()
        );
        assert_eq!(doc.bytes(), &*before);
    }
    Ok(())
}

#[test]
fn adjust_columns_inside_existing_spans_and_gaps() -> Result<()> {
    let mut book = writer::Workbook::new();
    let sheet = book.add_worksheet();
    for col in 2..=7 {
        sheet.set_column_width(col, 15.)?;
        sheet.set_column_hidden(col)?;
    }
    sheet.set_column_width(10, 9.)?;
    sheet.write(5, 2, "Осталось")?;
    let mut doc = Session::from_bytes(book.save_to_buffer()?)?;
    call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[
            {"action":"column_width","column":2,"width":10},
            {"action":"column_width","column":4,"width":12},
            {"action":"column_width","column":6,"width":17},
            {"action":"column_width","column":9,"width":18},
            {"action":"column_width","column":13,"width":19},
            {"action":"row_height","row":5,"points":23}
        ]}),
    )?;
    let layout = excel::layout::inspect(doc.bytes(), "Sheet1")?;
    let mut prev = 0;
    for col in layout["columns"].as_array().unwrap() {
        let start = col["first"].as_str().unwrap().parse::<i32>().unwrap();
        let end = col["last"].as_str().unwrap().parse::<i32>().unwrap();
        assert!(prev < start && start <= end);
        if (3..=8).contains(&start) {
            assert_eq!(col["hidden"], "1");
        }
        prev = end;
    }
    assert_eq!(prev, 13);
    assert_eq!(layout["dimension"], "C6");
    Ok(())
}
