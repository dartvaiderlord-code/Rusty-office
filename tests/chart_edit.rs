use roxmltree::Document;
use rusty_office::{
    Result, Session,
    rust_xlsxwriter::{Chart, ChartType, Workbook},
};
use serde_json::{Value, json};
use std::io::{Cursor, Read};
use zip::ZipArchive;

const SHEET: &str = "O'Brien & Co";
const DRAWING: &str = "xl/drawings/drawing1.xml";
const CHART: &str = "xl/charts/chart1.xml";

fn part(doc: &Session, path: &str) -> Result<String> {
    let mut zip = ZipArchive::new(Cursor::new(doc.bytes()))?;
    let mut xml = String::new();
    zip.by_name(path)?.read_to_string(&mut xml)?;
    Ok(xml)
}

fn workbook(locked: bool, existing: bool) -> Result<Session> {
    let mut wb = Workbook::new();
    let sheet = wb.add_worksheet().set_name(SHEET)?;
    sheet
        .write(0, 0, "Month")?
        .write(0, 1, "Orders")?
        .write(0, 2, "Total")?
        .write(1, 0, "Jan")?
        .write(1, 1, 1)?
        .write(1, 2, 20)?
        .write(2, 0, "Feb")?
        .write(2, 1, 2)?
        .write(2, 2, 30)?;
    if existing {
        let mut chart = Chart::new(ChartType::Line);
        chart.add_series().set_values((SHEET, 1, 1, 2, 1));
        sheet.insert_chart(2, 6, &chart)?;
    }
    if locked {
        sheet.protect();
    }
    wb.add_worksheet()
        .set_name("Other")?
        .write(0, 0, "Leave me alone")?;
    Session::from_workbook(&mut wb)
}

fn apply(doc: &mut Session, spec: Value) -> Result<Value> {
    doc.execute(serde_json::from_value(
        json!({"op":"edit_chart","sheet":SHEET,"chart":spec}),
    )?)
}

fn create(kind: &str) -> Value {
    json!({"action":"create","kind":kind,"title":"Q1 <sales> & orders","range":"A1:C3","anchor":"E4"})
}

#[test]
fn linked_chart_round_trip_preserves_other_parts_and_undo() -> Result<()> {
    let mut doc = workbook(false, false)?;
    let original = doc.snapshot();
    let other = part(&doc, "xl/worksheets/sheet2.xml")?;
    assert_eq!(apply(&mut doc, create("column"))?["result"]["index"], 0);
    let drawing = part(&doc, DRAWING)?;
    assert!(drawing.contains("<xdr:col>4</xdr:col>"));
    assert!(drawing.contains("<xdr:row>3</xdr:row>"));
    let chart = part(&doc, CHART)?;
    let parsed = Document::parse(&chart)?;
    assert_eq!(
        parsed
            .descendants()
            .filter(|n| n.has_tag_name("ser"))
            .count(),
        2
    );
    assert!(
        parsed
            .descendants()
            .any(|n| n.has_tag_name("f") && n.text() == Some("'O''Brien & Co'!$C$2:$C$3"))
    );
    assert!(
        parsed
            .descendants()
            .any(|n| n.has_tag_name("t") && n.text() == Some("Q1 <sales> & orders"))
    );
    assert!(chart.contains("<c:v>30</c:v>"));
    assert_eq!(part(&doc, "xl/worksheets/sheet2.xml")?, other);
    let with_chart = doc.snapshot();
    doc.undo()?;
    assert_eq!(doc.bytes(), original.as_ref());
    doc.redo()?;
    assert_eq!(doc.bytes(), with_chart.as_ref());
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    for (kind, marker) in [
        ("bar", "barDir val=\"bar\""),
        ("line", "lineChart"),
        ("pie", "pieChart"),
    ] {
        apply(
            &mut reopened,
            json!({"action":"replace","index":0,"kind":kind,"title":"New","range":"A1:B3"}),
        )?;
        let updated = part(&reopened, CHART)?;
        assert!(updated.contains(marker) && updated.contains("<a:t>New</a:t>"));
        assert!(!updated.contains("$C$3"));
        assert_eq!(part(&reopened, DRAWING)?, drawing);
    }
    apply(&mut reopened, json!({"action":"delete","index":0}))?;
    assert!(part(&reopened, CHART).is_err());
    assert!(!part(&reopened, "[Content_Types].xml")?.contains("/xl/charts/chart1.xml"));
    assert!(!part(&reopened, "xl/drawings/_rels/drawing1.xml.rels")?.contains("chart1.xml"));
    assert!(!part(&reopened, DRAWING)?.contains("oneCellAnchor"));
    apply(&mut reopened, create("line"))?;
    assert!(part(&reopened, CHART)?.contains("lineChart"));
    Ok(())
}

#[test]
fn append_beside_imported_chart_preserves_its_drawing_and_content() -> Result<()> {
    let mut doc = workbook(false, true)?;
    let existing = part(&doc, CHART)?;
    let sheet = part(&doc, "xl/worksheets/sheet1.xml")?;
    assert_eq!(apply(&mut doc, create("line"))?["result"]["index"], 1);
    assert_eq!(part(&doc, CHART)?, existing);
    assert_eq!(part(&doc, "xl/worksheets/sheet1.xml")?, sheet);
    let second = part(&doc, "xl/charts/chart2.xml")?;
    apply(&mut doc, json!({"action":"delete","index":0}))?;
    assert_eq!(part(&doc, "xl/charts/chart2.xml")?, second);
    assert!(part(&doc, CHART).is_err());
    Ok(())
}

#[test]
fn protection_revision_and_bad_chart_input_leave_workbook_untouched() -> Result<()> {
    let mut locked = workbook(true, false)?;
    assert!(apply(&mut locked, create("column")).is_err());
    assert_eq!(locked.revision(), 0);
    let mut doc = workbook(false, false)?;
    let original = doc.snapshot();
    for spec in [
        create("pie"),
        json!({"action":"delete","index":5}),
        json!({"action":"create","kind":"line","range":"A1:B999999","anchor":"D2"}),
        json!({"action":"create","kind":"line","range":"A1:B3","anchor":"XFE1"}),
        json!({"action":"create","kind":"bar","range":"C1:D3","anchor":"E1"}),
        json!({"action":"create","kind":"bar","range":"Other!A1:B3","anchor":"E1"}),
    ] {
        assert!(apply(&mut doc, spec).is_err());
    }
    let stale = json!({"op":"edit_chart","sheet":SHEET,"revision":45,"chart":create("line")});
    assert!(doc.request(&serde_json::to_vec(&stale)?).is_err());
    assert_eq!(doc.bytes(), original.as_ref());
    assert_eq!(doc.revision(), 0);
    Ok(())
}

const CHART_RELS: &str = "xl/charts/_rels/chart1.xml.rels";
const SECOND_RELS: &str = "xl/charts/_rels/chart2.xml.rels";
const STYLE: &str = "xl/charts/style1.xml";
const COLORS: &str = "xl/charts/colors1.xml";

fn styled_book(color_target: &str) -> Result<Session> {
    use std::io::Write;
    use zip::{ZipWriter, write::SimpleFileOptions};
    let mut doc = workbook(false, false)?;
    apply(&mut doc, create("column"))?;
    apply(&mut doc, create("line"))?;
    let types = part(&doc, "[Content_Types].xml")?.replace(
        "</Types>",
        r#"<Override PartName="/xl/charts/style1.xml" ContentType="application/vnd.ms-office.chartstyle+xml"/><Override PartName="/xl/charts/colors1.xml" ContentType="application/vnd.ms-office.chartcolorstyle+xml"/></Types>"#,
    );
    let shared = r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.microsoft.com/office/2011/relationships/chartStyle" Target="style1.xml"/></Relationships>"#;
    let first = shared.replace(
        "</Relationships>",
        &format!(r#"<Relationship Id="rId2" Type="http://schemas.microsoft.com/office/2011/relationships/chartColorStyle" Target="{color_target}"/></Relationships>"#),
    );
    let mut zip = ZipArchive::new(Cursor::new(doc.bytes()))?;
    let mut out = ZipWriter::new(Cursor::new(Vec::new()));
    for i in 0..zip.len() {
        let file = zip.by_index_raw(i)?;
        if file.name()? != "[Content_Types].xml" {
            out.raw_copy_file(file)?;
        }
    }
    for (name, value) in [
        ("[Content_Types].xml", types.as_str()),
        (CHART_RELS, first.as_str()),
        (SECOND_RELS, shared),
        (
            STYLE,
            r#"<cs:chartStyle xmlns:cs="http://schemas.microsoft.com/office/drawing/2012/chartStyle" id="201"/>"#,
        ),
        (
            COLORS,
            r#"<cs:colorStyle xmlns:cs="http://schemas.microsoft.com/office/drawing/2012/chartStyle" id="10" meth="cycle"/>"#,
        ),
    ] {
        out.start_file(name, SimpleFileOptions::default())?;
        out.write_all(value.as_bytes())?;
    }
    Session::from_bytes(out.finish()?.into_inner())
}

#[test]
fn excel_style_parts_survive_replacement_and_shared_ownership() -> Result<()> {
    let mut doc = styled_book("colors1.xml")?;
    let original = doc.snapshot();
    let style = part(&doc, STYLE)?;
    let color = part(&doc, COLORS)?;
    let first = part(&doc, CHART_RELS)?;
    let second = part(&doc, SECOND_RELS)?;
    apply(
        &mut doc,
        json!({"action":"replace","index":0,"kind":"pie","range":"A1:B3"}),
    )?;
    assert_eq!(part(&doc, STYLE)?, style);
    assert_eq!(part(&doc, COLORS)?, color);
    assert_eq!(part(&doc, CHART_RELS)?, first);
    apply(&mut doc, json!({"action":"delete","index":0}))?;
    assert!(part(&doc, COLORS).is_err());
    assert!(part(&doc, CHART_RELS).is_err());
    assert_eq!(part(&doc, STYLE)?, style);
    assert_eq!(part(&doc, SECOND_RELS)?, second);
    let types = part(&doc, "[Content_Types].xml")?;
    assert!(types.contains(STYLE) && !types.contains(COLORS));
    apply(&mut doc, json!({"action":"delete","index":0}))?;
    assert!(part(&doc, STYLE).is_err());
    assert!(part(&doc, SECOND_RELS).is_err());
    doc.undo()?;
    doc.undo()?;
    doc.undo()?;
    assert_eq!(doc.bytes(), original.as_ref());
    Ok(())
}

#[test]
fn chart_style_cannot_redirect_deletion_to_a_worksheet() -> Result<()> {
    let mut doc = styled_book("../worksheets/sheet2.xml")?;
    let original = doc.snapshot();
    assert!(apply(&mut doc, json!({"action":"delete","index":0})).is_err());
    assert_eq!(doc.bytes(), original.as_ref());
    Ok(())
}

#[test]
fn structural_edits_keep_chart_anchors_refs_and_sparse_caches_together() -> Result<()> {
    use rusty_office::excel::structure::Axis;
    let mut doc = workbook(false, false)?;
    apply(&mut doc, create("column"))?;
    let old = doc.snapshot();
    let rels = part(&doc, "xl/drawings/_rels/drawing1.xml.rels")?;
    doc.shift_cells(SHEET, Axis::Row, 3, 2, false)?;
    let original = part(&doc, CHART)?;
    let xml = Document::parse(&original)?;
    let mut sources = xml
        .descendants()
        .filter(|n| n.has_tag_name("f"))
        .filter_map(|n| n.text());
    assert_eq!(sources.next(), Some("'O''Brien & Co'!$B$1"));
    assert_eq!(sources.next(), Some("'O''Brien & Co'!$A$2:$A$5"));
    assert_eq!(sources.next(), Some("'O''Brien & Co'!$B$2:$B$5"));
    for cache in xml.descendants().filter(|n| n.has_tag_name("numCache")) {
        assert!(
            cache
                .children()
                .any(|n| n.has_tag_name("ptCount") && n.attribute("val") == Some("4"))
        );
        let idx: Vec<_> = cache
            .children()
            .filter_map(|n| n.attribute("idx"))
            .collect();
        assert_eq!(idx, ["0", "3"]);
    }
    assert!(original.contains(r#"<c:pt idx="3"><c:v>Feb</c:v>"#));
    assert!(original.contains(r#"<c:pt idx="3"><c:v>30</c:v>"#));
    assert!(part(&doc, DRAWING)?.contains("<xdr:row>5</xdr:row>"));
    doc.undo()?;
    assert_eq!(doc.bytes(), &*old);
    doc.redo()?;
    doc.shift_cells(SHEET, Axis::Column, 1, 1, false)?;
    assert!(part(&doc, DRAWING)?.contains("<xdr:col>5</xdr:col>"));
    assert!(part(&doc, CHART)?.contains("!$D$2:$D$5"));
    doc.shift_cells(SHEET, Axis::Row, 2, 3, true)?;
    let chart = part(&doc, CHART)?;
    assert!(!chart.contains("Jan"));
    assert!(chart.contains(r#"<c:pt idx="0"><c:v>Feb</c:v>"#));
    assert!(chart.contains("!$D$2:$D$2"));
    assert_eq!(part(&doc, "xl/drawings/_rels/drawing1.xml.rels")?, rels);
    let unchanged = doc.snapshot();
    let revision = doc.revision();
    for (axis, at) in [(Axis::Column, 3), (Axis::Row, 2), (Axis::Row, 3)] {
        assert!(doc.shift_cells(SHEET, axis, at, 1, true).is_err());
        assert_eq!(doc.revision(), revision);
        assert_eq!(doc.bytes(), &*unchanged);
    }
    Ok(())
}

#[test]
fn shift_updates_a_series_on_a_different_sheet_in_an_imported_chart() -> Result<()> {
    use rusty_office::excel::structure::Axis;
    let mut wb = Workbook::new();
    wb.add_worksheet()
        .set_name("Source")?
        .write(0, 0, "Data")?
        .write(1, 0, 10)?
        .write(2, 0, 20)?;
    let mut chart = Chart::new(ChartType::Line);
    chart.add_series().set_values(("Source", 1, 0, 2, 0));
    wb.add_worksheet()
        .set_name("Report")?
        .insert_chart(5, 2, &chart)?;
    let mut doc = Session::from_workbook(&mut wb)?;
    let anchor = part(&doc, DRAWING)?;
    doc.shift_cells("Source", Axis::Row, 1, 2, false)?;
    let new = part(&doc, CHART)?;
    assert!(new.contains("!$A$4:$A$5"));
    assert_eq!(part(&doc, DRAWING)?, anchor);
    doc.shift_cells("Report", Axis::Row, 1, 2, false)?;
    assert_eq!(part(&doc, CHART)?, new);
    assert!(part(&doc, DRAWING)?.contains("<xdr:row>7</xdr:row>"));
    Ok(())
}

#[test]
fn edit_keeps_green_chart_caches_live_without_touching_imported_plots() -> Result<()> {
    let mut doc = workbook(false, true)?;
    let imported = part(&doc, CHART)?;
    apply(&mut doc, create("line"))?;
    let new_plot = "xl/charts/chart2.xml";
    let old = doc.snapshot();
    let update = |doc: &mut Session, sheet: &str, at: &str, values: Value| -> Result<()> {
        doc.execute(serde_json::from_value(json!({"op":"excel","edits":[
            {"sheet":sheet,"at":at,"values":values}]}))?)?;
        Ok(())
    };
    update(
        &mut doc,
        SHEET,
        "A1",
        json!([["Month","Orders & tax","Total"],["April <2>",45,{"formula":"=B2*2"}]]),
    )?;
    let chart = part(&doc, new_plot)?;
    assert!(chart.contains("<c:v>Orders &amp; tax</c:v>"));
    assert!(chart.contains("<c:v>April &lt;2&gt;</c:v>"));
    assert!(chart.contains("<c:v>45</c:v>"));
    assert!(chart.contains("<c:v>90</c:v>"));
    assert_eq!(part(&doc, CHART)?, imported);
    doc.undo()?;
    assert_eq!(doc.bytes(), &*old);
    doc.redo()?;
    let mut doc = Session::from_bytes(doc.snapshot())?;
    update(&mut doc, SHEET, "B2", json!([[12]]))?;
    let chart = part(&doc, new_plot)?;
    assert!(chart.contains("<c:v>24</c:v>"));
    assert!(!chart.contains("<c:v>90</c:v>"));
    update(&mut doc, SHEET, "C3", json!([[null]]))?;
    let chart = part(&doc, new_plot)?;
    assert!(!chart.contains("<c:v>30</c:v>"));
    assert!(chart.contains("<c:v>24</c:v>"));
    assert_eq!(part(&doc, CHART)?, imported);
    Ok(())
}

#[test]
fn horizontal_series_preserves_format_when_an_inner_column_is_removed() -> Result<()> {
    use rusty_office::excel::structure::Axis;
    let mut wb = Workbook::new();
    let sheet = wb.add_worksheet();
    sheet
        .write(0, 0, "Jan")?
        .write(0, 1, "Feb")?
        .write(0, 2, "Mar")?
        .write(1, 0, 10)?
        .write(1, 1, 20)?
        .write(1, 2, 30)?;
    let mut chart = Chart::new(ChartType::Line);
    chart.title().set_name("Title B2");
    chart
        .add_series()
        .set_categories(("Sheet1", 0, 0, 0, 2))
        .set_values(("Sheet1", 1, 0, 1, 2));
    sheet.insert_chart(5, 5, &chart)?;
    let mut doc = Session::from_workbook(&mut wb)?;
    doc.shift_cells("Sheet1", Axis::Column, 2, 1, true)?;
    let after = part(&doc, CHART)?;
    assert!(after.contains("Title B2"));
    assert!(after.contains("!$A$2:$B$2"));
    assert!(after.contains(r#"<c:pt idx="1"><c:v>30</c:v>"#));
    assert!(after.contains(r#"<c:pt idx="1"><c:v>Mar</c:v>"#));
    assert!(!after.contains("Feb"));
    Ok(())
}
