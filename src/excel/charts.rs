//! Transactional edits to embedded DrawingML charts. Preserve the package,
//! the drawing's other anchors and the worksheet's original XML.
pub mod pictures;
use super::{
    Address, Literal, Workbook,
    arrays::{element, splice},
    sheets, structure,
};
use crate::{Model, Result, Session, invalid, namespaces, package};
use quick_xml::escape::escape;
use roxmltree::{Document, Node};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::{BTreeMap, HashMap, HashSet};
use std::io::{Cursor, Write};
use std::sync::Arc;
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

const GENERATED: &str = "<!--RustyOffice.Chart.v1-->";
const REL: &str = "http://schemas.openxmlformats.org/package/2006/relationships";
const TYPES: &str = "http://schemas.openxmlformats.org/package/2006/content-types";
const MANIFEST: &str = "[Content_Types].xml";
const DRAWING: &str = "application/vnd.openxmlformats-officedocument.drawing+xml";
const CHART: &str = "application/vnd.openxmlformats-officedocument.drawingml.chart+xml";

#[derive(Debug, Deserialize, Clone, Copy, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum Kind {
    Column,
    Bar,
    Line,
    Pie,
}

#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case", deny_unknown_fields)]
pub enum ChartEdit {
    Create {
        kind: Kind,
        range: String,
        #[serde(default)]
        title: String,
        anchor: String,
    },
    Replace {
        index: usize,
        kind: Kind,
        range: String,
        #[serde(default)]
        title: String,
    },
    Delete {
        index: usize,
    },
}

struct Names {
    sheet: &'static str,
    r: &'static str,
    xdr: String,
    a: String,
    c: String,
}

impl Names {
    fn new(strict: bool) -> Self {
        let (sheet, r, base) = if strict {
            (
                namespaces::SHEET.0,
                namespaces::R_STRICT,
                "http://purl.oclc.org/ooxml/drawingml",
            )
        } else {
            (
                namespaces::SHEET.1,
                namespaces::R_NORMAL,
                "http://schemas.openxmlformats.org/drawingml/2006",
            )
        };
        Self {
            sheet,
            r,
            xdr: format!("{base}/spreadsheetDrawing"),
            a: format!("{base}/main"),
            c: format!("{base}/chart"),
        }
    }
}

fn cell(row: u32, col: u32) -> String {
    let a1 = Address { row, column: col }.a1();
    let letters = a1.trim_end_matches(|c: char| c.is_ascii_digit());
    format!("${letters}${row}")
}

fn label(book: &Workbook, sheet: &str, row: u32, col: u32) -> Result<String> {
    let text = match book.get_value(sheet, row, col) {
        None | Some(Literal::Empty) => String::new(),
        Some(Literal::Error(_)) => return Err(invalid("invalid chart label")),
        Some(v) => v.to_string(),
    };
    if text.len() > 1024 {
        return Err(invalid("chart label is too long"));
    }
    Ok(escape(text.as_str()).into_owned())
}

fn chart_xml(
    book: &Workbook,
    sheet: &str,
    ns: &Names,
    kind: Kind,
    title: &str,
    range: &str,
) -> Result<String> {
    let (a, b) = range
        .split_once(':')
        .ok_or_else(|| invalid("expected A1:B3 chart range"))?;
    let (a, b) = (Address::parse(a)?, Address::parse(b)?);
    let rows = b.row.saturating_sub(a.row);
    let cols = b.column.saturating_sub(a.column);
    if !(1..=8192).contains(&rows)
        || !(1..=24).contains(&cols)
        || (rows + 1) * (cols + 1) > 100_000
        || (kind == Kind::Pie && cols != 1)
    {
        return Err(invalid("invalid chart size or number of series"));
    }
    if title.chars().count() > 255 || title.chars().any(char::is_control) {
        return Err(invalid("invalid chart title"));
    }
    let tab = escape(sheet.replace('\'', "''")).into_owned();
    let start = a.row + 1;
    let mut labels = String::new();
    for row in start..=b.row {
        let value = label(book, sheet, row, a.column)?;
        if !value.is_empty() {
            labels.push_str(&format!(
                r#"<c:pt idx="{}"><c:v>{value}</c:v></c:pt>"#,
                row - start
            ));
        }
        if labels.len() * cols as usize > 3 << 20 {
            return Err(invalid("chart labels exceed cache limit"));
        }
    }
    let categories = format!(
        r#"<c:cat><c:strRef><c:f>'{tab}'!{}:{}</c:f><c:strCache><c:ptCount val="{rows}"/>{labels}</c:strCache></c:strRef></c:cat>"#,
        cell(start, a.column),
        cell(b.row, a.column)
    );
    let heading = if title.is_empty() {
        r#"<c:autoTitleDeleted val="1"/>"#.to_string()
    } else {
        format!(
            r#"<c:title><c:tx><c:rich><a:bodyPr/><a:lstStyle/><a:p><a:r><a:t>{}</a:t></a:r></a:p></c:rich></c:tx><c:overlay val="0"/></c:title><c:autoTitleDeleted val="0"/>"#,
            escape(title)
        )
    };
    let (tag, options) = match kind {
        Kind::Column => (
            "barChart",
            r#"<c:barDir val="col"/><c:grouping val="clustered"/>"#,
        ),
        Kind::Bar => (
            "barChart",
            r#"<c:barDir val="bar"/><c:grouping val="clustered"/>"#,
        ),
        Kind::Line => ("lineChart", r#"<c:grouping val="standard"/>"#),
        Kind::Pie => ("pieChart", r#"<c:varyColors val="1"/>"#),
    };
    let mut xml = format!(
        r#"<c:chartSpace xmlns:c="{}" xmlns:a="{}" xmlns:r="{}">{GENERATED}<c:chart>{heading}<c:plotArea><c:layout/><c:{tag}>{options}"#,
        ns.c, ns.a, ns.r
    );
    for index in 0..cols {
        let col = a.column + index + 1;
        let name = label(book, sheet, a.row, col)?;
        let mut points = String::new();
        let mut usable = false;
        for row in start..=b.row {
            let number = match book.get_value(sheet, row, col) {
                None | Some(Literal::Empty) => continue,
                Some(Literal::Int(i)) => i as f64,
                Some(Literal::Number(n)) if n.is_finite() => n,
                Some(Literal::Text(s)) if s.is_empty() => continue,
                _ => return Err(invalid(format!("expected a number at {}", cell(row, col)))),
            };
            if kind == Kind::Pie && number < 0.0 {
                return Err(invalid("negative pie value"));
            }
            usable |= kind != Kind::Pie || number > 0.0;
            points.push_str(&format!(
                r#"<c:pt idx="{}"><c:v>{number}</c:v></c:pt>"#,
                row - start
            ));
        }
        if !usable {
            return Err(invalid("empty chart series"));
        }
        xml.push_str(&format!(r#"<c:ser><c:idx val="{index}"/><c:order val="{index}"/><c:tx><c:strRef><c:f>'{tab}'!{}</c:f><c:strCache><c:ptCount val="1"/><c:pt idx="0"><c:v>{name}</c:v></c:pt></c:strCache></c:strRef></c:tx>{categories}<c:val><c:numRef><c:f>'{tab}'!{}:{}</c:f><c:numCache><c:formatCode>General</c:formatCode><c:ptCount val="{rows}"/>{points}</c:numCache></c:numRef></c:val></c:ser>"#,cell(a.row,col),cell(start,col),cell(b.row,col)));
        if xml.len() > (4 << 20) - 2048 {
            return Err(invalid("chart XML exceeds cache limit"));
        }
    }
    if kind == Kind::Pie {
        xml.push_str("</c:pieChart>");
    } else {
        let (category, value) = if kind == Kind::Bar {
            ("l", "b")
        } else {
            ("b", "l")
        };
        xml.push_str(&format!(r#"<c:axId val="1"/><c:axId val="2"/></c:{tag}><c:catAx><c:axId val="1"/><c:scaling><c:orientation val="minMax"/></c:scaling><c:delete val="0"/><c:axPos val="{category}"/><c:crossAx val="2"/><c:crosses val="autoZero"/></c:catAx><c:valAx><c:axId val="2"/><c:scaling><c:orientation val="minMax"/></c:scaling><c:delete val="0"/><c:axPos val="{value}"/><c:majorGridlines/><c:crossAx val="1"/><c:crosses val="autoZero"/><c:crossBetween val="between"/></c:valAx>"#));
    }
    xml.push_str(r#"</c:plotArea><c:legend><c:legendPos val="r"/><c:overlay val="0"/></c:legend><c:plotVisOnly val="1"/><c:dispBlanksAs val="gap"/></c:chart></c:chartSpace>"#);
    Document::parse(&xml)?;
    Ok(xml)
}

fn anchor(ns: &Names, address: &str, id: &str, shape: u32) -> Result<String> {
    let p = Address::parse(address)?;
    Ok(format!(
        r#"<xdr:oneCellAnchor xmlns:xdr="{}" xmlns:a="{}" xmlns:c="{}" xmlns:r="{}"><xdr:from><xdr:col>{}</xdr:col><xdr:colOff>0</xdr:colOff><xdr:row>{}</xdr:row><xdr:rowOff>0</xdr:rowOff></xdr:from><xdr:ext cx="6096000" cy="3429000"/><xdr:graphicFrame macro=""><xdr:nvGraphicFramePr><xdr:cNvPr id="{shape}" name="Chart {shape}"/><xdr:cNvGraphicFramePr/></xdr:nvGraphicFramePr><xdr:xfrm><a:off x="0" y="0"/><a:ext cx="0" cy="0"/></xdr:xfrm><a:graphic><a:graphicData uri="{}"><c:chart r:id="{id}"/></a:graphicData></a:graphic></xdr:graphicFrame><xdr:clientData/></xdr:oneCellAnchor>"#,
        ns.xdr,
        ns.a,
        ns.c,
        ns.r,
        p.column - 1,
        p.row - 1,
        ns.c
    ))
}

fn rel_path(part: &str) -> String {
    let (dir, file) = part.rsplit_once('/').unwrap_or(("", part));
    format!("{dir}/_rels/{file}.rels")
}

fn rel_xml(zip: &mut package::Archive<'_>, path: &str) -> Result<String> {
    if zip.index_for_name(path).is_none() {
        return Ok(format!(r#"<Relationships xmlns="{REL}"></Relationships>"#));
    }
    package::xml(zip, path, 2 << 20)
}

pub(super) fn resolve(dir: &str, target: &str) -> Result<String> {
    if target.contains([':', '\\', '?', '#', '%']) {
        return Err(invalid("unsupported chart target"));
    }
    let mut parts = Vec::new();
    if !target.starts_with('/') {
        parts.extend(dir.split('/'));
    }
    for p in target.split('/') {
        match p {
            "" | "." => (),
            ".." => {
                parts.pop().ok_or_else(|| invalid("invalid chart target"))?;
            }
            _ => parts.push(p),
        }
    }
    Ok(parts.join("/"))
}

fn linked(
    node: Node<'_, '_>,
    links: Node<'_, '_>,
    ns: &Names,
    dir: &str,
    kind: &str,
) -> Result<(String, std::ops::Range<usize>)> {
    let id = node
        .attribute((ns.r, "id"))
        .ok_or_else(|| invalid("missing chart or drawing id"))?;
    let mut found = links
        .children()
        .filter(|n| n.has_tag_name((REL, "Relationship")) && n.attribute("Id") == Some(id));
    let link = found
        .next()
        .ok_or_else(|| invalid("missing relationship"))?;
    let expected = format!("{}/{kind}", ns.r);
    if found.next().is_some()
        || link.attribute("Type") != Some(expected.as_str())
        || link
            .attribute("TargetMode")
            .is_some_and(|m| m != "Internal")
    {
        return Err(invalid("unsupported chart or drawing relationship"));
    }
    let path = resolve(
        dir,
        link.attribute("Target")
            .ok_or_else(|| invalid("missing target"))?,
    )?;
    let prefix = format!("xl/{kind}s/");
    if !path
        .strip_prefix(&prefix)
        .is_some_and(|file| file.ends_with(".xml") && !file.contains('/'))
    {
        return Err(invalid("nonstandard chart or drawing location"));
    }
    Ok((path, link.range()))
}

// Never replace a part that another sheet, shape or chart also references.
pub(super) fn incoming(zip: &mut package::Archive<'_>, part: &str) -> Result<usize> {
    let mut count = 0;
    for i in 0..zip.len() {
        let path = zip.by_index_raw(i)?.name()?.into_owned();
        if !path.ends_with(".rels") {
            continue;
        }
        let dir = path.rsplit_once("/_rels/").map_or("", |(dir, _)| dir);
        let xml = package::xml(zip, &path, 2 << 20)?;
        let doc = Document::parse(&xml)?;
        for n in doc.root_element().children().filter(|n| {
            n.has_tag_name("Relationship") && n.attribute("TargetMode") != Some("External")
        }) {
            if let Some(target) = n.attribute("Target")
                && let Ok(value) = resolve(dir, target)
                && value.eq_ignore_ascii_case(part)
            {
                count += 1;
            }
        }
    }
    Ok(count)
}

fn exclusive(zip: &mut package::Archive<'_>, part: &str) -> Result<()> {
    if incoming(zip, part)? != 1 {
        return Err(invalid("shared drawing or chart"));
    }
    Ok(())
}

fn append(xml: &mut String, item: &str) -> Result<()> {
    let doc = Document::parse(xml)?;
    let root = doc.root_element();
    let span = root.range();
    let text = &xml[span.clone()];
    if text.ends_with("/>") {
        let tag = text[1..]
            .split([' ', '\n', '\r', '\t', '/'])
            .next()
            .ok_or_else(|| invalid("no root tag"))?;
        let tail = format!(">{item}</{tag}>");
        xml.replace_range(span.end - 2..span.end, &tail);
    } else {
        let close = span.start + text.rfind("</").ok_or_else(|| invalid("missing end tag"))?;
        xml.insert_str(close, item);
    }
    Ok(())
}

fn add_rel(xml: &mut String, ns: &Names, kind: &str, target: &str) -> Result<String> {
    let doc = Document::parse(xml)?;
    if !doc.root_element().has_tag_name((REL, "Relationships")) {
        return Err(invalid("invalid relationships"));
    }
    let used: HashSet<_> = doc
        .root_element()
        .children()
        .filter_map(|n| n.attribute("Id"))
        .collect();
    let id = (1..=used.len() + 1)
        .map(|i| format!("rId{i}"))
        .find(|id| !used.contains(id.as_str()))
        .ok_or_else(|| invalid("relationship limit"))?;
    append(
        xml,
        &format!(
            r#"<Relationship xmlns="{REL}" Id="{id}" Type="{}/{kind}" Target="../{target}"/>"#,
            ns.r
        ),
    )?;
    Ok(id)
}

fn allocate(
    zip: &mut package::Archive<'_>,
    manifest: &mut String,
    kind: &str,
    mime: &str,
) -> Result<String> {
    let doc = Document::parse(manifest)?;
    let mut used: HashSet<_> = doc
        .root_element()
        .children()
        .filter_map(|n| n.attribute("PartName"))
        .map(|p| p.trim_start_matches('/').to_ascii_lowercase())
        .collect();
    for i in 0..zip.len() {
        used.insert(zip.by_index_raw(i)?.name()?.to_ascii_lowercase());
    }
    let path = (1..=used.len() + 1)
        .map(|i| format!("xl/{kind}s/{kind}{i}.xml"))
        .find(|p| !used.contains(p) && !used.contains(&rel_path(p)))
        .ok_or_else(|| invalid("package part limit"))?;
    append(
        manifest,
        &format!(r#"<Override xmlns="{TYPES}" PartName="/{path}" ContentType="{mime}"/>"#),
    )?;
    Ok(path)
}

#[derive(Default)]
struct Changes {
    parts: BTreeMap<String, String>,
    binary: BTreeMap<String, Vec<u8>>,
    remove: HashSet<String>,
}

impl Changes {
    fn finish(self, zip: &mut package::Archive<'_>) -> Result<Arc<[u8]>> {
        let mut out = ZipWriter::new(Cursor::new(Vec::new()));
        for i in 0..zip.len() {
            let part = zip.by_index_raw(i)?;
            let name = part.name()?.into_owned();
            if !self.remove.contains(&name)
                && !self.parts.contains_key(&name)
                && !self.binary.contains_key(&name)
            {
                out.raw_copy_file(part)?;
            }
        }
        for (path, bytes) in self.binary {
            out.start_file(
                path.as_str(),
                SimpleFileOptions::default().compression_method(zip::CompressionMethod::Stored),
            )?;
            out.write_all(&bytes)?;
        }
        for (path, xml) in self.parts {
            Document::parse(&xml)?;
            out.start_file(path.as_str(), SimpleFileOptions::default())?;
            out.write_all(xml.as_bytes())?;
        }
        let bytes = out.finish()?.into_inner();
        package::inspect(&bytes)?;
        Ok(bytes.into())
    }
}

fn existing_drawing(
    zip: &mut package::Archive<'_>,
    root: Node<'_, '_>,
    ns: &Names,
    links: &str,
) -> Result<Option<(String, String)>> {
    let mut drawings = root.descendants().filter(|n| n.has_tag_name("drawing"));
    if let Some(n) = drawings.next() {
        if drawings.next().is_some()
            || n.parent() != Some(root)
            || n.tag_name().namespace() != Some(ns.sheet)
        {
            return Err(invalid("ambiguous drawing"));
        }
        let rels_doc = Document::parse(links)?;
        let (part, _) = linked(n, rels_doc.root_element(), ns, "xl/worksheets", "drawing")?;
        exclusive(zip, &part)?;
        let content = package::xml(zip, &part, 8 << 20)?;
        return Ok(Some((part, content)));
    }
    Ok(None)
}

/// Resolve the drawing via its worksheet relationship. A drawing with the
/// same numeric suffix as the sheet can belong to a completely different tab.
pub(super) fn shift_drawing(
    zip: &mut package::Archive<'_>,
    sheet_path: &str,
    root: Node<'_, '_>,
    strict: bool,
) -> Result<Option<(String, String)>> {
    if !root.descendants().any(|n| n.has_tag_name("drawing")) {
        return Ok(None);
    }
    if !sheet_path
        .strip_prefix("xl/worksheets/")
        .is_some_and(|p| !p.contains('/'))
    {
        return Err(invalid("nonstandard drawing owner"));
    }
    let links = rel_xml(zip, &rel_path(sheet_path))?;
    let ns = Names::new(strict);
    let drawing = existing_drawing(zip, root, &ns, &links)?;
    if let Some((part, xml)) = &drawing {
        let doc = Document::parse(xml)?;
        let rels = rel_xml(zip, &rel_path(part))?;
        let relationships = Document::parse(&rels)?;
        let mut seen = HashSet::new();
        for chart in doc.descendants().filter(|n| n.has_tag_name("chart")) {
            if !chart.has_tag_name((ns.c.as_str(), "chart")) || seen.len() >= 32 {
                return Err(invalid("unsupported chart anchor"));
            }
            let (path, _) = linked(
                chart,
                relationships.root_element(),
                &ns,
                "xl/drawings",
                "chart",
            )?;
            if zip.index_for_name(&path).is_none() || !seen.insert(path) {
                return Err(invalid("missing or duplicate chart target"));
            }
        }
    }
    Ok(drawing)
}

fn drawing(
    zip: &mut package::Archive<'_>,
    sheet: &str,
    ns: &Names,
    changes: &mut Changes,
    manifest: &mut String,
) -> Result<(String, String)> {
    let path = sheets(zip)?
        .remove(sheet)
        .ok_or_else(|| invalid("unknown worksheet"))?;
    if !path
        .strip_prefix("xl/worksheets/")
        .is_some_and(|p| !p.contains('/'))
    {
        return Err(invalid("nonstandard worksheet path"));
    }
    let mut xml = package::xml(zip, &path, 128 << 20)?;
    let doc = Document::parse(&xml)?;
    let root = doc.root_element();
    if !root.has_tag_name((ns.sheet, "worksheet"))
        || root
            .descendants()
            .any(|n| n.has_tag_name("sheetProtection"))
    {
        return Err(invalid("protected or unsupported worksheet"));
    }
    let rels = rel_path(&path);
    let mut links = rel_xml(zip, &rels)?;
    if let Some(existing) = existing_drawing(zip, root, ns, &links)? {
        return Ok(existing);
    }
    let part = allocate(zip, manifest, "drawing", DRAWING)?;
    let id = add_rel(&mut links, ns, "drawing", &part[3..])?;
    let item = format!(
        r#"<drawing xmlns="{}" xmlns:r="{}" r:id="{id}"/>"#,
        ns.sheet, ns.r
    );
    let next = root
        .children()
        .find(|n| {
            n.is_element()
                && matches!(
                    n.tag_name().name(),
                    "legacyDrawing"
                        | "legacyDrawingHF"
                        | "picture"
                        | "oleObjects"
                        | "controls"
                        | "webPublishItems"
                        | "tableParts"
                        | "extLst"
                )
        })
        .map(|n| n.range().start);
    if let Some(index) = next {
        xml.insert_str(index, &item);
    } else {
        append(&mut xml, &item)?;
    }
    changes.parts.insert(path, xml);
    changes.parts.insert(rels, links);
    Ok((
        part,
        format!(r#"<xdr:wsDr xmlns:xdr="{}"></xdr:wsDr>"#, ns.xdr),
    ))
}

fn drop_override(manifest: &mut String, path: &str, mime: &str) -> Result<()> {
    let types = Document::parse(manifest)?;
    let name = format!("/{path}");
    let mut entries = types.root_element().children().filter(|n| {
        n.has_tag_name((TYPES, "Override")) && n.attribute("PartName") == Some(name.as_str())
    });
    let entry = entries
        .next()
        .ok_or_else(|| invalid("missing chart content type"))?;
    if entries.next().is_some() || entry.attribute("ContentType") != Some(mime) {
        return Err(invalid("ambiguous chart content type"));
    }
    let span = entry.range();
    manifest.replace_range(span, "");
    Ok(())
}

// Modern Excel associates color and style parts implicitly through the
// chart's own relationships. A replacement keeps those relationships intact.
// A deletion removes only recognized, otherwise unreferenced style parts.
fn chart_dependencies(
    zip: &mut package::Archive<'_>,
    path: &str,
    deleting: bool,
    changes: &mut Changes,
    manifest: &mut String,
) -> Result<()> {
    let rels = rel_path(path);
    if zip.index_for_name(&rels).is_none() {
        return Ok(());
    }
    let xml = package::xml(zip, &rels, 2 << 20)?;
    let doc = Document::parse(&xml)?;
    let root = doc.root_element();
    if !root.has_tag_name((REL, "Relationships")) {
        return Err(invalid("invalid chart relationships"));
    }
    let mut seen = HashSet::new();
    for link in root.children().filter(Node::is_element) {
        let (prefix, mime) = match link.attribute("Type") {
            Some("http://schemas.microsoft.com/office/2011/relationships/chartStyle") => {
                ("style", "application/vnd.ms-office.chartstyle+xml")
            }
            Some("http://schemas.microsoft.com/office/2011/relationships/chartColorStyle") => {
                ("colors", "application/vnd.ms-office.chartcolorstyle+xml")
            }
            _ => return Err(invalid("unsupported chart dependency")),
        };
        if !link.has_tag_name((REL, "Relationship"))
            || !seen.insert(prefix)
            || link
                .attribute("TargetMode")
                .is_some_and(|mode| mode != "Internal")
        {
            return Err(invalid("ambiguous chart style"));
        }
        let target = resolve(
            "xl/charts",
            link.attribute("Target")
                .ok_or_else(|| invalid("missing chart style target"))?,
        )?;
        let number = target
            .strip_prefix("xl/charts/")
            .and_then(|file| file.strip_prefix(prefix))
            .and_then(|stem| stem.strip_suffix(".xml"))
            .ok_or_else(|| invalid("unexpected chart style target"))?;
        if number.is_empty()
            || !number.bytes().all(|b| b.is_ascii_digit())
            || zip.index_for_name(&target).is_none()
            || zip.index_for_name(&rel_path(&target)).is_some()
        {
            return Err(invalid("unsupported chart style target"));
        }
        if deleting && incoming(zip, &target)? == 1 {
            drop_override(manifest, &target, mime)?;
            changes.remove.insert(target);
        }
    }
    if deleting {
        changes.remove.insert(rels);
    }
    Ok(())
}

fn validate_chart(zip: &mut package::Archive<'_>, path: &str, ns: &Names) -> Result<()> {
    exclusive(zip, path)?;
    let xml = package::xml(zip, path, 4 << 20)?;
    let doc = Document::parse(&xml)?;
    let mut plots = doc
        .descendants()
        .filter(|n| n.is_element() && n.tag_name().name().ends_with("Chart"));
    if !doc
        .root_element()
        .has_tag_name((ns.c.as_str(), "chartSpace"))
        || !plots
            .next()
            .is_some_and(|n| matches!(n.tag_name().name(), "barChart" | "lineChart" | "pieChart"))
        || plots.next().is_some()
        || doc.descendants().any(|n| {
            n.has_tag_name("pivotSource")
                || n.has_tag_name("externalData")
                || (n.has_tag_name("grouping")
                    && matches!(n.attribute("val"), Some("stacked" | "percentStacked")))
        })
    {
        return Err(invalid("unsupported or compound chart"));
    }
    Ok(())
}

impl Session {
    pub fn edit_chart(&mut self, sheet: &str, edit: &ChartEdit) -> Result<Value> {
        if self.is_read_only() || self.format().is_word() {
            return Err(invalid("expected editable workbook"));
        }
        if !matches!(edit, ChartEdit::Delete { .. }) && super::requires_excel_recalc(self.bytes())?
        {
            return Err(invalid(
                "recalculate the workbook before caching chart values",
            ));
        }
        let bytes = self.snapshot();
        let mut zip = ZipArchive::new(Cursor::new(bytes.as_ref()))?;
        let ns = Names::new(self.is_strict());
        let mut changes = Changes::default();
        let mut manifest = package::xml(&mut zip, MANIFEST, 4 << 20)?;
        let (part, mut xml) = drawing(&mut zip, sheet, &ns, &mut changes, &mut manifest)?;
        let rels = rel_path(&part);
        let mut links = rel_xml(&mut zip, &rels)?;
        let doc = Document::parse(&xml)?;
        let root = doc.root_element();
        if !root.has_tag_name((ns.xdr.as_str(), "wsDr")) {
            return Err(invalid("invalid drawing"));
        }
        let rels_doc = Document::parse(&links)?;
        let mut refs = Vec::new();
        let mut used = HashSet::new();
        for n in root.descendants().filter(|n| n.has_tag_name("chart")) {
            let (path, rel) = linked(n, rels_doc.root_element(), &ns, "xl/drawings", "chart")?;
            if !n.has_tag_name((ns.c.as_str(), "chart"))
                || !used.insert(path.clone())
                || refs.len() >= 32
            {
                return Err(invalid("unsupported or shared chart"));
            }
            let owner = n
                .ancestors()
                .find(|a| a.parent() == Some(root))
                .ok_or_else(|| invalid("missing chart anchor"))?;
            let plain = matches!(
                owner.tag_name().name(),
                "oneCellAnchor" | "twoCellAnchor" | "absoluteAnchor"
            ) && owner
                .children()
                .any(|n| n.has_tag_name((ns.xdr.as_str(), "graphicFrame")))
                && owner
                    .descendants()
                    .filter(|n| n.has_tag_name("chart"))
                    .count()
                    == 1;
            refs.push((path, rel, owner.range(), plain));
        }
        let index = match edit {
            ChartEdit::Create {
                kind,
                range,
                title,
                anchor: at,
            } => {
                if refs.len() >= 32 {
                    return Err(invalid("chart limit"));
                }
                let index = refs.len();
                let shape = root
                    .descendants()
                    .filter(|n| n.has_tag_name("cNvPr"))
                    .filter_map(|n| n.attribute("id")?.parse::<u32>().ok())
                    .max()
                    .unwrap_or(0)
                    .checked_add(1)
                    .ok_or_else(|| invalid("shape id limit"))?;
                let path = allocate(&mut zip, &mut manifest, "chart", CHART)?;
                let id = add_rel(&mut links, &ns, "chart", &path[3..])?;
                append(&mut xml, &anchor(&ns, at, &id, shape)?)?;
                changes.parts.insert(
                    path,
                    chart_xml(self.workbook()?, sheet, &ns, *kind, title, range)?,
                );
                changes.parts.insert(part, xml);
                changes.parts.insert(rels, links);
                changes.parts.insert(MANIFEST.into(), manifest);
                index
            }
            ChartEdit::Replace { index, .. } | ChartEdit::Delete { index } => {
                let (path, rel, span, plain) = refs
                    .get(*index)
                    .ok_or_else(|| invalid("unknown chart index"))?;
                validate_chart(&mut zip, path, &ns)?;
                if !*plain {
                    return Err(invalid("unsupported chart anchor"));
                }
                chart_dependencies(
                    &mut zip,
                    path,
                    matches!(edit, ChartEdit::Delete { .. }),
                    &mut changes,
                    &mut manifest,
                )?;
                if let ChartEdit::Replace {
                    kind, title, range, ..
                } = edit
                {
                    changes.parts.insert(
                        path.clone(),
                        chart_xml(self.workbook()?, sheet, &ns, *kind, title, range)?,
                    );
                } else {
                    let span = span.clone();
                    drop_override(&mut manifest, path, CHART)?;
                    links.replace_range(rel.clone(), "");
                    xml.replace_range(span, "");
                    changes.remove.insert(path.clone());
                    changes.parts.insert(part, xml);
                    changes.parts.insert(rels, links);
                    changes.parts.insert(MANIFEST.into(), manifest);
                }
                *index
            }
        };
        let data = changes.finish(&mut zip)?;
        let model = Model::load(self.format, self.strict, data.clone())?;
        self.commit(model, data)?;
        Ok(json!({"index":index,"sheet":sheet}))
    }
}

// Ordinary edits must never reserialize imported charts. Mark only newly
// generated plots, and derive all cache values from the calculated workbook,
// including references to cells outside the edit or to another worksheet.
pub(super) fn refresh_generated(bytes: Vec<u8>, book: &Workbook) -> Result<Vec<u8>> {
    let mut zip = ZipArchive::new(Cursor::new(bytes.as_slice()))?;
    let mut names = None;
    let mut updates = HashMap::new();
    for i in 0..zip.len() {
        let path = zip.by_index_raw(i)?.name()?.into_owned();
        if !path.starts_with("xl/charts/chart") || !path.ends_with(".xml") {
            continue;
        }
        let Ok(xml) = package::xml(&mut zip, &path, 4 << 20) else {
            continue;
        };
        if !xml.contains(GENERATED) {
            continue;
        }
        let lookup = names.get_or_insert_with(|| {
            book.sheet_names()
                .into_iter()
                .map(|name| (name.to_lowercase(), name.to_string()))
                .collect()
        });
        let next = rewrite_chart(&xml, lookup, book, None)?;
        if next != xml {
            updates.insert(path, next);
        }
    }
    if updates.is_empty() {
        Ok(bytes)
    } else {
        package::patch(&bytes, updates)
    }
}

/// The chart itself may live on a different sheet. Only typed, qualified
/// references are edited, never title text, style XML or drawing IDs.
pub(super) fn rewrite_chart(
    xml: &str,
    names: &HashMap<String, String>,
    book: &Workbook,
    shift: Option<&structure::Shift>,
) -> Result<String> {
    let doc = Document::parse(xml)?;
    let root = doc.root_element();
    if matches!(root.tag_name().name(), "chartStyle" | "colorStyle") {
        return Ok(xml.to_owned());
    }
    if !root.has_tag_name("chartSpace")
        || !matches!(
            root.tag_name().namespace(),
            Some(
                "http://schemas.openxmlformats.org/drawingml/2006/chart"
                    | "http://purl.oclc.org/ooxml/drawingml/chart"
            )
        )
        || root.descendants().any(|n| {
            matches!(
                n.tag_name().name(),
                "externalData" | "pivotSource" | "multiLvlStrRef" | "AlternateContent"
            ) || (n.has_tag_name("f") && !element(n, "f"))
        })
    {
        return Err(invalid("unsupported chart dependency"));
    }
    let mut edits = Vec::new();
    let mut resized = false;
    let mut sizes = HashMap::new();
    let mut budget = 200_000_u32;
    let mut bytes_remaining = 4usize << 20;
    for f in root.descendants().filter(|&n| element(n, "f")) {
        let reference = f
            .parent()
            .filter(|&n| element(n, "numRef") || element(n, "strRef"))
            .ok_or_else(|| invalid("unexpected chart reference"))?;
        let text = f
            .first_child()
            .filter(|n| n.is_text() && n.next_sibling().is_none())
            .ok_or_else(|| invalid("invalid chart reference"))?;
        let source = text.text().unwrap_or("");
        let (tab, area) = source
            .rsplit_once('!')
            .ok_or_else(|| invalid("unqualified chart range"))?;
        let key = structure::sheet_name(tab);
        let name = names
            .get(&key)
            .ok_or_else(|| invalid("unknown chart source"))?;
        let moved = match shift {
            Some(shift) => shift.chart_reference(&key, area)?,
            None => area.to_owned(),
        };
        let old = Series::parse(area)?;
        let new = Series::parse(&moved)?;
        resized |= old.count != new.count;
        if let Some(parent) = reference
            .parent()
            .filter(|n| element(*n, "cat") || element(*n, "val"))
            && let Some(series) = parent.parent().filter(|n| element(*n, "ser"))
            && let Some(size) = sizes.insert(series.id(), new.count)
            && size != new.count
        {
            return Err(invalid(
                "chart values and categories would have different lengths",
            ));
        }
        if moved != area {
            let value = format!("{tab}!{moved}");
            edits.push((
                text.range(),
                quick_xml::escape::partial_escape(&value).into_owned(),
            ));
        }
        let numeric = element(reference, "numRef");
        let tag = if numeric { "numCache" } else { "strCache" };
        let Some(cache) = reference.children().find(|&n| element(n, tag)) else {
            // Optional in OOXML. A cache-free chart reads the linked cells.
            continue;
        };
        budget = budget
            .checked_sub(new.count)
            .ok_or_else(|| invalid("oversized chart cache"))?;
        // Formulas can change their values even if the referenced cells
        // stay put, e.g. ROW(), SUM(...) or a cross-sheet dependency.
        if shift.is_none()
            || moved != area
            || new
                .positions()
                .any(|p| book.get_formula(name, p.row, p.column).is_some())
        {
            let written = new.cache(cache, book, name, numeric, &mut edits)?;
            bytes_remaining = bytes_remaining
                .checked_sub(written)
                .ok_or_else(|| invalid("oversized chart caches"))?;
        }
    }
    if resized
        && root.descendants().any(|n| {
            matches!(
                n.tag_name().name(),
                "dPt" | "dLbl" | "errBars" | "numLit" | "strLit" | "extLst"
            )
        })
    {
        return Err(invalid(
            "cannot safely resize chart with custom data points",
        ));
    }
    let updated = splice(xml, edits)?;
    if updated.len() > 4 << 20 {
        return Err(invalid("oversized modified chart"));
    }
    Document::parse(&updated)?;
    Ok(updated)
}

/// A single column or row, including a one-cell series title.
struct Series {
    first: Address,
    horizontal: bool,
    count: u32,
}

impl Series {
    fn parse(area: &str) -> Result<Self> {
        let (first, last) = area.split_once(':').unwrap_or((area, area));
        let (first, last) = (Address::parse(first)?, Address::parse(last)?);
        if last.row < first.row
            || last.column < first.column
            || (first.row != last.row && first.column != last.column)
        {
            return Err(invalid("expected a single chart row or column"));
        }
        Ok(Self {
            first,
            horizontal: first.row == last.row,
            count: last.row - first.row + last.column - first.column + 1,
        })
    }

    fn positions(&self) -> impl Iterator<Item = Address> {
        (0..self.count).map(|i| Address {
            row: self.first.row + if self.horizontal { 0 } else { i },
            column: self.first.column + if self.horizontal { i } else { 0 },
        })
    }

    // Replace just the point count and ordinary points. Keep the existing
    // number format, namespace, extensions and formatting on the series.
    fn cache(
        &self,
        cache: Node<'_, '_>,
        book: &Workbook,
        name: &str,
        numeric: bool,
        edits: &mut Vec<(std::ops::Range<usize>, String)>,
    ) -> Result<usize> {
        let count = cache
            .children()
            .find(|&n| element(n, "ptCount"))
            .ok_or_else(|| invalid("missing chart point count"))?;
        let count_value = count
            .attribute_node("val")
            .ok_or_else(|| invalid("missing point count"))?;
        if count_value.value() != self.count.to_string() {
            edits.push((count_value.range_value(), self.count.to_string()));
        }
        let ns = cache
            .tag_name()
            .namespace()
            .ok_or_else(|| invalid("missing chart namespace"))?;
        let prefix = cache
            .lookup_prefix(ns)
            .map_or_else(String::new, |p| format!("{p}:"));
        let mut points = String::new();
        for (i, p) in self.positions().enumerate() {
            let value = match book.get_value(name, p.row, p.column) {
                None | Some(Literal::Empty) => continue,
                Some(Literal::Text(s)) if s.is_empty() => continue,
                Some(Literal::Error(_)) => continue,
                Some(Literal::Text(_) | Literal::Boolean(_)) if numeric => continue,
                Some(v) if numeric => v
                    .as_serial_number_for(book.engine().config.date_system)
                    .filter(|n| n.is_finite())
                    .ok_or_else(|| invalid("non-numeric chart value"))?
                    .to_string(),
                Some(v) => v.to_string(),
            };
            if value.len() > 32_767 || points.len() > 4 << 20 {
                return Err(invalid("oversized chart values"));
            }
            points.push_str(&format!(
                r#"<{prefix}pt idx="{i}"><{prefix}v>{}</{prefix}v></{prefix}pt>"#,
                quick_xml::escape::partial_escape(&value)
            ));
        }
        let end = count.range().end;
        let written = points.len();
        edits.push((end..end, points));
        for point in cache.children().filter(|&n| element(n, "pt")) {
            if point.attributes().any(|a| a.name() != "idx")
                || point
                    .children()
                    .filter(Node::is_element)
                    .any(|n| !element(n, "v"))
            {
                return Err(invalid("cannot replace styled chart points"));
            }
            edits.push((point.range(), String::new()));
        }

        Ok(written)
    }
}
