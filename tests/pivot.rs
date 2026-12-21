use rusty_office::{Result, Session, excel, rust_xlsxwriter::Workbook};
use serde_json::{Value,json};
use std::io::{Cursor,Read};
use zip::ZipArchive;

fn request(doc:&mut Session, body:Value) -> Result<Value> {
    let output=doc.request(&serde_json::to_vec(&body)?)?;
    Ok(serde_json::from_slice::<Value>(&output)?["result"].take())
}

fn part(doc:&Session,name:&str) -> Result<String> {
    let mut zip=ZipArchive::new(Cursor::new(doc.bytes()))?;
    let mut out=String::new();
    zip.by_name(name)?.read_to_string(&mut out)?;
    roxmltree::Document::parse(&out)?;
    Ok(out)
}

fn source(protected:bool) -> Result<Session> {
    let mut file=Workbook::new();
    let ws=file.add_worksheet();
    ws.set_name("Продажи & заказы")?;
    ws.write(1,1,"Город")?.write(1,2,"Месяц")?.write(1,3,"Число")?;
    for (r,city,month,x) in [
        (2,"Казань","Январь",2),(3,"Москва","Январь",1),
        (4,"Москва","Февраль",4),(5,"Казань","Январь",5)
    ] {
        ws.write(r,1,city)?.write(r,2,month)?.write(r,3,x)?;
    }
    if protected { ws.protect(); }
    Session::from_workbook(&mut file)
}

fn create(target:&str,function:&str,column:Option<u32>) -> Value {
    json!({"op":"pivot_table","pivot":{"sheet":"Продажи & заказы","range":"B2:D6","target":target,
        "row":2,"column":column,"value":4,"function":function}})
}

#[test]
fn pivot_parts_source_preservation_grand_totals_and_undo() -> Result<()> {
    let mut doc=source(false)?;
    let old=doc.snapshot();
    let source=part(&doc,"xl/worksheets/sheet1.xml")?;
    let info=request(&mut doc,create("Отчёт","sum",Some(3)))?;
    assert_eq!(info["range"],"A1:D5");
    assert_eq!(part(&doc,"xl/worksheets/sheet1.xml")?,source);
    let links=part(&doc,"xl/worksheets/_rels/sheet2.xml.rels")?;
    assert!(links.contains("../pivotTables/pivotTable1.xml"));
    let table=part(&doc,"xl/pivotTables/pivotTable1.xml")?;
    assert!(table.contains("axisCol") && table.contains("axisRow"));
    let cache=part(&doc,"xl/pivotCache/pivotCacheDefinition1.xml")?;
    assert!(cache.contains("B2:D6") && cache.contains("Продажи &amp; заказы"));
    let records=part(&doc,"xl/pivotCache/pivotCacheRecords1.xml")?;
    assert_eq!(records.matches("<r>").count(),4);
    assert_eq!(records.matches("<x ").count(),12);
    for file in ["xl/pivotTables/_rels/pivotTable1.xml.rels","xl/pivotCache/_rels/pivotCacheDefinition1.xml.rels",
        "[Content_Types].xml","xl/workbook.xml","xl/_rels/workbook.xml.rels"] {
        part(&doc,file)?;
    }
    let bytes=doc.snapshot();
    let mut reopened=Session::from_bytes(bytes.clone())?;
    let values=excel::range(reopened.workbook()?,"Отчёт","A1",5,4)?;
    assert_eq!(values[2][0]["value"],"Казань");
    assert_eq!(values[2][1]["value"].as_f64(),Some(7.));
    assert!(values[2][2]["value"].is_null());
    assert_eq!(values[3][3]["value"].as_f64(),Some(5.));
    assert_eq!(values[4][1]["value"].as_f64(),Some(8.));
    assert_eq!(values[4][3]["value"].as_f64(),Some(12.));
    doc.undo()?;
    assert_eq!(doc.bytes(),&*old);
    doc.redo()?;
    assert_eq!(doc.bytes(),&*bytes);
    Ok(())
}

#[test]
fn weighted_averages_distinct_caches_and_count() -> Result<()> {
    let mut doc=source(false)?;
    request(&mut doc,create("Среднее","average",Some(3)))?;
    let table=part(&doc,"xl/pivotTables/pivotTable1.xml")?;
    request(&mut doc,create("Количество","count",None))?;
    assert_eq!(part(&doc,"xl/pivotTables/pivotTable1.xml")?,table);
    let grid=excel::range(doc.workbook()?,"Среднее","A1",5,4)?;
    assert_eq!(grid[4][1]["value"].as_f64(),Some(8./3.));
    assert_eq!(grid[4][3]["value"].as_f64(),Some(3.));
    let grid=excel::range(doc.workbook()?,"Количество","A1",4,2)?;
    assert_eq!(grid[3][1]["value"].as_f64(),Some(4.));
    Ok(())
}

#[test]
fn refresh_updates_records_and_refuses_user_edits() -> Result<()> {
    let mut doc=source(false)?;
    request(&mut doc,create("Report","sum",None))?;
    request(&mut doc,json!({"op":"excel","edits":[{"sheet":"Продажи & заказы","at":"D3","values":[[9]]}]}))?;
    let mut doc=Session::from_bytes(doc.snapshot())?;
    let refresh=json!({"op":"refresh_pivot","sheet":"Report"});
    request(&mut doc,refresh.clone())?;
    let grid=excel::range(doc.workbook()?,"Report","A1",4,2)?;
    assert_eq!(grid[3][1]["value"].as_f64(),Some(19.));
    request(&mut doc,json!({"op":"excel","edits":[{"sheet":"Report","at":"F9","values":[[42]]}]}))?;
    let state=doc.snapshot();
    assert!(request(&mut doc,refresh).is_err());
    assert_eq!(doc.bytes(),&*state);
    Ok(())
}

#[test]
fn pivot_refuses_protected_sources_duplicate_sheets_and_invalid_fields() -> Result<()> {
    let mut doc=source(true)?;
    let before=doc.snapshot();
    assert!(request(&mut doc,create("Report","sum",None)).is_err());
    assert_eq!(doc.bytes(),&*before);
    let mut doc=source(false)?;
    let before=doc.snapshot();
    for op in [create("Report","sum",Some(2)),create("Report","count",Some(5)),
        create("Продажи & заказы","average",None),create("Report","bad",None)] {
        assert!(request(&mut doc,op).is_err());
        assert_eq!(doc.bytes(),&*before);
    }
    Ok(())
}
