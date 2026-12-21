use roxmltree::Document;
use rusty_office::{
    Result, Session,
    rust_xlsxwriter::{Chart, ChartType, Workbook},
};
use serde_json::{Value,json};
use std::io::{Cursor,Read};
use zip::ZipArchive;

const SHEET:&str="O'Brien & Co";
const DRAWING:&str="xl/drawings/drawing1.xml";
const CHART:&str="xl/charts/chart1.xml";

fn part(doc:&Session,path:&str)->Result<String>{
    let mut zip=ZipArchive::new(Cursor::new(doc.bytes()))?;
    let mut xml=String::new();
    zip.by_name(path)?.read_to_string(&mut xml)?;
    Ok(xml)
}

fn workbook(locked:bool, existing:bool)->Result<Session>{
    let mut wb=Workbook::new();
    let sheet=wb.add_worksheet().set_name(SHEET)?;
    sheet.write(0,0,"Month")?.write(0,1,"Orders")?.write(0,2,"Total")?
        .write(1,0,"Jan")?.write(1,1,1)?.write(1,2,20)?
        .write(2,0,"Feb")?.write(2,1,2)?.write(2,2,30)?;
    if existing {
        let mut chart=Chart::new(ChartType::Line);
        chart.add_series().set_values((SHEET,1,1,2,1));
        sheet.insert_chart(2,6,&chart)?;
    }
    if locked {sheet.protect();}
    wb.add_worksheet().set_name("Other")?.write(0,0,"Leave me alone")?;
    Session::from_workbook(&mut wb)
}

fn apply(doc:&mut Session,spec:Value)->Result<Value>{
    doc.execute(serde_json::from_value(json!({"op":"edit_chart","sheet":SHEET,"chart":spec}))?)
}

fn create(kind:&str)->Value {
    json!({"action":"create","kind":kind,"title":"Q1 <sales> & orders","range":"A1:C3","anchor":"E4"})
}

#[test]
fn linked_chart_round_trip_preserves_other_parts_and_undo()->Result<()>{
    let mut doc=workbook(false,false)?;
    let original=doc.snapshot();
    let other=part(&doc,"xl/worksheets/sheet2.xml")?;
    assert_eq!(apply(&mut doc,create("column"))?["result"]["index"],0);
    let drawing=part(&doc,DRAWING)?;
    assert!(drawing.contains("<xdr:col>4</xdr:col>"));
    assert!(drawing.contains("<xdr:row>3</xdr:row>"));
    let chart=part(&doc,CHART)?;
    let parsed=Document::parse(&chart)?;
    assert_eq!(parsed.descendants().filter(|n|n.has_tag_name("ser")).count(),2);
    assert!(parsed.descendants().any(|n|n.has_tag_name("f") && n.text()==Some("'O''Brien & Co'!$C$2:$C$3")));
    assert!(parsed.descendants().any(|n|n.has_tag_name("t") && n.text()==Some("Q1 <sales> & orders")));
    assert!(chart.contains("<c:v>30</c:v>"));
    assert_eq!(part(&doc,"xl/worksheets/sheet2.xml")?,other);
    let with_chart=doc.snapshot();
    doc.undo()?;
    assert_eq!(doc.bytes(),original.as_ref());
    doc.redo()?;
    assert_eq!(doc.bytes(),with_chart.as_ref());
    let mut reopened=Session::from_bytes(doc.snapshot())?;
    for (kind,marker) in [("bar","barDir val=\"bar\""),("line","lineChart"),("pie","pieChart")] {
        apply(&mut reopened,json!({"action":"replace","index":0,"kind":kind,"title":"New","range":"A1:B3"}))?;
        let updated=part(&reopened,CHART)?;
        assert!(updated.contains(marker) && updated.contains("<a:t>New</a:t>"));
        assert!(!updated.contains("$C$3"));
        assert_eq!(part(&reopened,DRAWING)?,drawing);
    }
    apply(&mut reopened,json!({"action":"delete","index":0}))?;
    assert!(part(&reopened,CHART).is_err());
    assert!(!part(&reopened,"[Content_Types].xml")?.contains("/xl/charts/chart1.xml"));
    assert!(!part(&reopened,"xl/drawings/_rels/drawing1.xml.rels")?.contains("chart1.xml"));
    assert!(!part(&reopened,DRAWING)?.contains("oneCellAnchor"));
    apply(&mut reopened,create("line"))?;
    assert!(part(&reopened,CHART)?.contains("lineChart"));
    Ok(())
}

#[test]
fn append_beside_imported_chart_preserves_its_drawing_and_content()->Result<()>{
    let mut doc=workbook(false,true)?;
    let existing=part(&doc,CHART)?;
    let sheet=part(&doc,"xl/worksheets/sheet1.xml")?;
    assert_eq!(apply(&mut doc,create("line"))?["result"]["index"],1);
    assert_eq!(part(&doc,CHART)?,existing);
    assert_eq!(part(&doc,"xl/worksheets/sheet1.xml")?,sheet);
    let second=part(&doc,"xl/charts/chart2.xml")?;
    apply(&mut doc,json!({"action":"delete","index":0}))?;
    assert_eq!(part(&doc,"xl/charts/chart2.xml")?,second);
    assert!(part(&doc,CHART).is_err());
    Ok(())
}

#[test]
fn protection_revision_and_bad_chart_input_leave_workbook_untouched()->Result<()>{
    let mut locked=workbook(true,false)?;
    assert!(apply(&mut locked,create("column")).is_err());
    assert_eq!(locked.revision(),0);
    let mut doc=workbook(false,false)?;
    let original=doc.snapshot();
    for spec in [
        create("pie"),
        json!({"action":"delete","index":5}),
        json!({"action":"create","kind":"line","range":"A1:B999999","anchor":"D2"}),
        json!({"action":"create","kind":"line","range":"A1:B3","anchor":"XFE1"}),
        json!({"action":"create","kind":"bar","range":"C1:D3","anchor":"E1"}),
        json!({"action":"create","kind":"bar","range":"Other!A1:B3","anchor":"E1"}),
    ] {assert!(apply(&mut doc,spec).is_err());}
    let stale=json!({"op":"edit_chart","sheet":SHEET,"revision":45,"chart":create("line")});
    assert!(doc.request(&serde_json::to_vec(&stale)?).is_err());
    assert_eq!(doc.bytes(),original.as_ref());
    assert_eq!(doc.revision(),0);
    Ok(())
}
