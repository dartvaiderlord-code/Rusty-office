//! Exercise the real paragraph and cell geometry. The sample inputs are
//! independently authored and contain no data from the Microsoft reference.
use super::*;
use rdocx_layout::PositionedElement;
use std::io::{Cursor, Write};

fn sample(body: &str, mode: usize) -> Result<Session> {
    let w = crate::namespaces::WORD.1;
    let r = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
    let parts = "http://schemas.openxmlformats.org/package/2006/relationships";
    let types = r#"<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
    <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
    <Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>
    <Override PartName="/word/settings.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.settings+xml"/>
    <Override PartName="/word/numbering.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml"/>
    </Types>"#;
    let main = format!(
        r#"<w:document xmlns:w="{w}"><w:body>{body}
    <w:sectPr><w:pgSz w:w="12000" w:h="15000"/>
    <w:pgMar w:left="1500" w:right="1500" w:top="1200" w:bottom="1200" w:header="0" w:footer="0" w:gutter="0"/></w:sectPr>
    </w:body></w:document>"#
    );
    let rels = format!(
        r#"<Relationships xmlns="{parts}"><Relationship Id="rId1" Type="{r}/officeDocument" Target="word/document.xml"/></Relationships>"#
    );
    let links = format!(
        r#"<Relationships xmlns="{parts}">
        <Relationship Id="rId1" Type="{r}/settings" Target="settings.xml"/>
        <Relationship Id="rId2" Type="{r}/numbering" Target="numbering.xml"/>
        </Relationships>"#
    );
    let settings = format!(
        r#"<w:settings xmlns:w="{w}"><w:compat><w:compatSetting w:name="compatibilityMode" w:uri="http://schemas.microsoft.com/office/word" w:val="{mode}"/></w:compat></w:settings>"#
    );
    let numbering = format!(
        r#"<w:numbering xmlns:w="{w}">
        <w:abstractNum w:abstractNumId="2"><w:lvl w:ilvl="0"><w:start w:val="1"/>
        <w:numFmt w:val="bullet"/><w:lvlText w:val="§"/>
        <w:rPr><w:rFonts w:ascii="Wingdings" w:hAnsi="Wingdings"/></w:rPr></w:lvl></w:abstractNum>
        <w:num w:numId="3"><w:abstractNumId w:val="2"/></w:num>
        </w:numbering>"#
    );
    let mut pkg = zip::ZipWriter::new(Cursor::new(Vec::new()));
    for (name, data) in [
        ("[Content_Types].xml", types),
        ("_rels/.rels", &rels),
        ("word/document.xml", &main),
        ("word/_rels/document.xml.rels", &links),
        ("word/settings.xml", &settings),
        ("word/numbering.xml", &numbering),
    ] {
        pkg.start_file(name, zip::write::SimpleFileOptions::default())?;
        pkg.write_all(data.as_bytes())?;
    }
    Session::from_bytes(pkg.finish()?.into_inner())
}

#[test]
fn legacy_table_overhang_is_limited_to_cell_margins() -> Result<()> {
    // The text column is 450 pt, the left indent consumes the left cell
    // margin and the right inset leaves room for 6 pt of grid overhang.
    for (mode, width, extra, expected) in [
        (12, 9120, "", 456.0),
        (15, 9120, "", 450.0),
        (12, 9120, r#"<w:tblLayout w:type="fixed"/>"#, 450.0),
        (12, 9300, "", 450.0),
        (12, 8000, "", 400.0),
    ] {
        let xml = format!(
            r#"<w:tbl><w:tblPr><w:tblW w:w="0" w:type="auto"/>
        <w:tblInd w:w="120" w:type="dxa"/>{extra}<w:tblCellMar>
        <w:left w:w="120" w:type="dxa"/><w:right w:w="120" w:type="dxa"/>
        </w:tblCellMar></w:tblPr><w:tblGrid><w:gridCol w:w="{width}"/></w:tblGrid>
        <w:tr><w:tc><w:p><w:r><w:t>Text</w:t></w:r></w:p></w:tc></w:tr></w:tbl>"#
        );
        let mut doc = sample(&xml, mode)?;
        let frame = doc.print_layout()?.body_layout_fragments(0).unwrap()[0];
        assert!(
            (frame.width - expected).abs() < 0.01,
            "{mode}, {width}, {extra}: {frame:?}"
        );
    }
    Ok(())
}

#[test]
fn document_starts_with_authored_space_before() -> Result<()> {
    let mut doc = sample(
        r#"<w:p><w:pPr><w:spacing w:before="240"/></w:pPr><w:r><w:t>First</w:t></w:r></w:p>"#,
        15,
    )?;
    let frame = doc.print_layout()?.body_layout_fragments(0).unwrap()[0];
    assert!((frame.y - 72.0).abs() < 0.01, "{frame:?}");
    Ok(())
}

#[test]
fn wingdings_marker_does_not_change_section_sign_in_text() -> Result<()> {
    let mut doc = sample(
        r#"<w:p><w:pPr><w:numPr><w:ilvl w:val="0"/><w:numId w:val="3"/></w:numPr></w:pPr>
        <w:r><w:t>§ 12</w:t></w:r></w:p>"#,
        12,
    )?;
    fn gather_text(nodes: &[PositionedElement], out: &mut String) {
        for node in nodes {
            match node {
                PositionedElement::Text(g) => out.push_str(&g.text),
                PositionedElement::MultilingualText(g) => out.push_str(&g.logical_text),
                PositionedElement::MarkedContent { children, .. } => gather_text(children, out),
                PositionedElement::Group(group) => gather_text(&group.children, out),
                _ => {}
            }
        }
    }
    let mut rendered = String::new();
    gather_text(&doc.print_layout()?.layout.pages[0].elements, &mut rendered);
    assert!(
        rendered.contains('▪') && rendered.contains("§ 12"),
        "{rendered:?}"
    );
    Ok(())
}

#[test]
fn verdana_substitution_respects_host_aliases_and_preserves_input() -> Result<()> {
    let mut doc = sample(
        r#"<w:p><w:r><w:rPr><w:rFonts w:ascii="Verdana" w:hAnsi="Verdana"/><w:b/></w:rPr><w:t>Hello Привет</w:t></w:r></w:p>"#,
        15,
    )?;
    let original = doc.snapshot();
    let used = |doc: &mut Session| -> Result<bool> {
        Ok(doc
            .print_layout()?
            .layout
            .fonts
            .iter()
            .any(|f| f.family == SUBSTITUTE && f.bold && !f.synthetic_bold))
    };
    assert!(used(&mut doc)?);
    let first = doc.preview(0, 72.)?;
    let mut settings = Settings::default();
    settings
        .aliases
        .insert("Verdana".into(), "Liberation Sans".into());
    doc.configure_rendering(settings)?;
    assert!(!used(&mut doc)?);
    assert_ne!(first, doc.preview(0, 72.)?);
    assert_eq!(doc.bytes(), &*original);
    Ok(())
}
