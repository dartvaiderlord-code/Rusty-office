use rusty_office::{Result, Session, excel::layout};
use serde_json::{Value, json};
use std::io::{Cursor, Read};
use zip::ZipArchive;

const SINGLE: &[u8] = include_bytes!("fixtures/native-table.xlsx");
const MULTI: &[u8] = include_bytes!("fixtures/table-styles.xlsx");
const TABLE: &str = "xl/tables/table1.xml";

fn part(data: &[u8], name: &str) -> Result<String> {
    let mut pkg = ZipArchive::new(Cursor::new(data))?;
    let mut xml = String::new();
    pkg.by_name(name)?.read_to_string(&mut xml)?;
    Ok(xml)
}
fn update(doc: &mut Session, sheet: &str, change: Value) -> Result<()> {
    doc.request(&serde_json::to_vec(
        &json!({"op":"change_layout","sheet":sheet,"changes":[change]}),
    )?)?;
    Ok(())
}
fn hidden(doc: &Session) -> Result<Vec<u32>> {
    Ok(layout::inspect(doc.bytes(), "Поставки")?["rows"]
        .as_array()
        .unwrap()
        .iter()
        .filter(|r| r["hidden"] == "1")
        .map(|r| r["row"].as_str().unwrap().parse().unwrap())
        .collect())
}

#[test]
fn xlsxwriter_table_style_changes_only_the_related_part() -> Result<()> {
    let mut doc = Session::from_bytes(SINGLE)?;
    let table = &layout::inspect(doc.bytes(), "Поставки")?["tables"][0];
    assert_eq!(table["name"], "Orders");
    assert_eq!(table["range"], "B2:F8");
    assert_eq!(table["header"], true);
    assert_eq!(table["totals"], false);
    assert_eq!(table["style"], "TableStyleMedium9");
    assert_eq!(table["row_stripes"], true);
    assert_eq!(table["column_formats"]["3"]["data"], 0);
    assert_eq!(table["auto_filter"]["supported"], true);
    update(
        &mut doc,
        "Поставки",
        json!({"action":"table_options","name":"Orders","range":"B2:F8","style":"TableStyleDark4","row_stripes":false,"column_stripes":true}),
    )?;
    assert_eq!(
        part(doc.bytes(), TABLE)?,
        part(SINGLE, TABLE)?
            .replace("TableStyleMedium9", "TableStyleDark4")
            .replace("showRowStripes=\"1\"", "showRowStripes=\"0\"")
            .replace("showColumnStripes=\"0\"", "showColumnStripes=\"1\"")
    );
    for key in [
        "xl/styles.xml",
        "xl/worksheets/sheet1.xml",
        "xl/worksheets/_rels/sheet1.xml.rels",
        "xl/sharedStrings.xml",
        "xl/workbook.xml",
    ] {
        assert_eq!(part(doc.bytes(), key)?, part(SINGLE, key)?);
    }
    let edited = doc.snapshot();
    doc.undo()?;
    assert_eq!(doc.bytes(), SINGLE);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*edited);
    let reopened = Session::from_bytes(edited)?;
    assert_eq!(
        layout::inspect(reopened.bytes(), "Поставки")?["tables"][0]["style"],
        "TableStyleDark4"
    );
    Ok(())
}

#[test]
fn table_filter_is_not_a_worksheet_filter_and_respects_manual_rows() -> Result<()> {
    let mut doc = Session::from_bytes(SINGLE)?;
    let change = |filters: Value| json!({"action":"table_filter","name":"Orders","range":"B2:F8","filters":filters});
    update(
        &mut doc,
        "Поставки",
        change(json!([{"column":2,"values":["Север"]}])),
    )?;
    assert_eq!(hidden(&doc)?, vec![4, 6, 7, 8]);
    assert!(part(doc.bytes(), TABLE)?.contains(r#"<filter val="Север"/>"#));
    assert!(!part(doc.bytes(), "xl/worksheets/sheet1.xml")?.contains("<autoFilter"));
    assert_eq!(
        part(doc.bytes(), "xl/workbook.xml")?,
        part(SINGLE, "xl/workbook.xml")?
    );
    let mut again = Session::from_bytes(doc.snapshot())?;
    assert_eq!(
        layout::inspect(again.bytes(), "Поставки")?["tables"][0]["filtered"],
        true
    );
    update(&mut again, "Поставки", change(json!([])))?;
    assert_eq!(hidden(&again)?, vec![8]);
    assert_eq!(
        layout::inspect(again.bytes(), "Поставки")?["tables"][0]["filtered"],
        false
    );
    Ok(())
}

#[test]
fn separate_openpyxl_tables_preserve_custom_style_totals_and_other_ranges() -> Result<()> {
    let mut doc = Session::from_bytes(MULTI)?;
    let tables = &layout::inspect(doc.bytes(), "Отчёт")?["tables"];
    assert_eq!(tables[0]["style"], "Изумруд");
    assert_eq!(tables[0]["header"], true);
    assert_eq!(tables[0]["totals"], true);
    assert_eq!(tables[0]["auto_filter"]["supported"], false);
    assert_eq!(tables[1]["header"], false);
    assert_eq!(tables[1]["column_stripes"], true);
    for bad in [
        json!({"action":"table_options","range":"A1:C6","name":"Sales","style":"TableStyleMedium29"}),
        json!({"action":"table_options","range":"A1:C6","name":"Costs","style":"TableStyleDark1"}),
        json!({"action":"table_options","range":"A1:C5","name":"Sales","row_stripes":false}),
        json!({"action":"table_filter","range":"A1:C6","name":"Sales","filters":[]}),
    ] {
        assert!(update(&mut doc, "Отчёт", bad).is_err());
        assert_eq!(doc.bytes(), MULTI);
    }
    update(
        &mut doc,
        "Отчёт",
        json!({"action":"table_options","range":"A1:C6","name":"Sales","row_stripes":false}),
    )?;
    assert_eq!(
        part(doc.bytes(), TABLE)?,
        part(MULTI, TABLE)?.replace("showRowStripes=\"1\"", "showRowStripes=\"0\"")
    );
    assert_eq!(
        part(doc.bytes(), "xl/tables/table2.xml")?,
        part(MULTI, "xl/tables/table2.xml")?
    );
    assert_eq!(
        part(doc.bytes(), "xl/worksheets/sheet1.xml")?,
        part(MULTI, "xl/worksheets/sheet1.xml")?
    );
    Ok(())
}

#[test]
fn optional_apache_poi_excel_tables() -> Result<()> {
    let Some(dir) = std::env::var_os("RUSTY_TEST_TABLES") else {
        return Ok(());
    };
    for (name, expected, style) in [
        ("tableStyle.xlsx", 1, "TestTableStyle"),
        ("DataTableCities.xlsx", 2, "TableStyleMedium2"),
        ("TablesWithDifferentHeaders.xlsx", 3, "TableStyleMedium2"),
        ("50867_with_table.xlsx", 1, "TableStyleMedium9"),
        ("ExcelTables.xlsx", 1, "TableStyleLight1"),
    ] {
        let path = std::path::Path::new(&dir).join(name);
        eprintln!("checking {name}");
        let mut doc = Session::open(path)?;
        let mut count = 0;
        for sheet in doc.workbook()?.sheet_names().to_vec() {
            let info = layout::inspect(doc.bytes(), &sheet)?;
            for table in info["tables"].as_array().unwrap() {
                assert_eq!(table["style"], style);
                count += 1;
                let before = doc.snapshot();
                update(
                    &mut doc,
                    &sheet,
                    json!({"action":"table_options","range":table["range"],"name":table["name"],"style":"TableStyleMedium11"}),
                )?;
                let opened = Session::from_bytes(doc.snapshot())?;
                assert!(
                    layout::inspect(opened.bytes(), &sheet)?["tables"]
                        .as_array()
                        .unwrap()
                        .iter()
                        .any(|t| t["style"] == "TableStyleMedium11")
                );
                doc.undo()?;
                assert_eq!(doc.bytes(), &*before);
            }
        }
        assert_eq!(count, expected);
    }
    Ok(())
}

fn with_table_filter(content: &str) -> Result<Session> {
    use std::io::Write;
    use zip::{ZipWriter, write::SimpleFileOptions};
    let mut zip = ZipArchive::new(Cursor::new(SINGLE))?;
    let mut output = ZipWriter::new(Cursor::new(Vec::new()));
    for index in 0..zip.len() {
        let mut file = zip.by_index(index)?;
        let name = file.name()?;
        if name != TABLE && name != "xl/worksheets/sheet1.xml" {
            output.raw_copy_file(file)?;
            continue;
        }
        let name = name.to_string();
        let mut xml = String::new();
        file.read_to_string(&mut xml)?;
        if name == TABLE {
            xml = xml.replace(r#"<autoFilter ref="B2:F8"/>"#, content);
        } else {
            for row in [4, 6, 7] {
                let start = format!(r#"<row r="{row}""#);
                xml = xml.replace(&start, &format!(r#"{start} hidden="1""#));
            }
        }
        output.start_file(name, SimpleFileOptions::default())?;
        output.write_all(xml.as_bytes())?;
    }
    Session::from_bytes(output.finish()?.into_inner())
}

#[test]
fn preserve_imported_table_filter_mask_when_editing_a_hidden_value() -> Result<()> {
    let mut doc = with_table_filter(
        r#"<autoFilter ref="B2:F8"><filterColumn colId="0"><filters><filter val="Север"/></filters></filterColumn></autoFilter>"#,
    )?;
    assert_eq!(hidden(&doc)?, vec![4, 6, 7, 8]);
    doc.request(&serde_json::to_vec(&json!({"op":"excel","edits":[
        {"sheet":"Поставки","at":"B4","values":[["Север"]]}
    ]}))?)?;
    assert_eq!(hidden(&doc)?, vec![4, 6, 7, 8]);
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    update(
        &mut reopened,
        "Поставки",
        json!({"action":"table_filter","range":"B2:F8","name":"Orders","filters":[]}),
    )?;
    assert_eq!(hidden(&reopened)?, vec![8]);
    Ok(())
}

#[test]
fn do_not_replace_advanced_rules_or_merge_an_excel_table() -> Result<()> {
    let custom = r#"<autoFilter ref="B2:F8"><filterColumn colId="2"><customFilters><customFilter operator="greaterThan" val="10"/></customFilters></filterColumn></autoFilter>"#;
    let mut doc = with_table_filter(custom)?;
    let table = &layout::inspect(doc.bytes(), "Поставки")?["tables"][0];
    assert_eq!(table["auto_filter"]["supported"], false);
    assert_eq!(table["filtered"], true);
    for change in [
        json!({"action":"table_filter","name":"Orders","range":"B2:F8","filters":[]}),
        json!({"action":"merge","range":"A3:C3"}),
        json!({"action":"table_style","range":"A1:C3","header":true,"bands":true,"stripe":"FFEECC","accent":"1166AA"}),
    ] {
        assert!(update(&mut doc, "Поставки", change).is_err());
    }
    update(
        &mut doc,
        "Поставки",
        json!({"action":"table_options","name":"Orders","range":"B2:F8","style":"TableStyleDark11"}),
    )?;
    assert!(part(doc.bytes(), TABLE)?.contains(custom));
    Ok(())
}
