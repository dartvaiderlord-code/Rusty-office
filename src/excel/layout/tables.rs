//! Structured Excel tables live in related parts. Keep the table definition,
//! formulas, query metadata and direct cell styles separate from its appearance.
use super::*;
use crate::namespaces::{R_NORMAL, R_STRICT, SHEET};
use std::collections::HashSet;
const REL: &str = "http://schemas.openxmlformats.org/package/2006/relationships";

struct Table {
    part: String,
    xml: String,
    info: Value,
    area: Rect,
}

fn flag(node: Option<Node<'_, '_>>, key: &str) -> bool {
    matches!(
        node.and_then(|n| n.attribute(key)),
        Some("1" | "true" | "on")
    )
}

fn dxfs(node: Node<'_, '_>) -> Value {
    let mut styles = json!({});
    for (field, key) in [
        ("headerRowDxfId", "headerRow"),
        ("totalsRowDxfId", "totalRow"),
        ("dataDxfId", "data"),
    ] {
        if let Some(id) = node.attribute(field).and_then(|v| v.parse::<u32>().ok()) {
            styles[key] = json!(id);
        }
    }
    styles
}

fn describe(xml: &str, namespace: &str) -> Result<(Rect, Value)> {
    let doc = Document::parse(xml)?;
    let table = doc.root_element();
    if !table.has_tag_name((namespace, "table")) {
        return Err(invalid("unexpected Excel table part"));
    }
    let area = Rect::parse(
        table
            .attribute("ref")
            .ok_or_else(|| invalid("missing table range"))?,
    )?;
    let name = table
        .attribute("displayName")
        .or_else(|| table.attribute("name"))
        .filter(|s| !s.is_empty() && s.len() <= 1024)
        .ok_or_else(|| invalid("invalid Excel table name"))?;
    let header = table.attribute("headerRowCount") != Some("0");
    // totalsRowShown is a preference retained even after deleting the row.
    let totals = table.attribute("totalsRowCount") == Some("1");
    if !matches!(table.attribute("headerRowCount"), None | Some("0" | "1"))
        || !matches!(table.attribute("totalsRowCount"), None | Some("0" | "1"))
        || u32::from(header) + u32::from(totals) > area.1.row - area.0.row + 1
    {
        return Err(invalid("invalid table header or totals count"));
    }
    let style = child(table, "tableStyleInfo");
    let mut columns = json!({});
    for (index, column) in require(table, "tableColumns")?
        .children()
        .filter(|n| n.has_tag_name((namespace, "tableColumn")))
        .enumerate()
    {
        let dxf = dxfs(column);
        if dxf.as_object().is_some_and(|obj| !obj.is_empty()) {
            columns[index.to_string()] = dxf;
        }
    }
    let mut filter = autofilter::inspect(table);
    if !filter.is_null() && table.default_namespace() != Some(namespace) {
        filter["supported"] = json!(false);
    }
    let active = child(table, "autoFilter").is_some_and(|f| child(f, "filterColumn").is_some());
    let info = json!({"name":name, "range": format!("{}:{}", area.0.a1(),area.1.a1()),
        "header":header, "totals":totals, "style":style.and_then(|s|s.attribute("name")),
        "first_column":flag(style,"showFirstColumn"), "last_column":flag(style,"showLastColumn"),
        "row_stripes":flag(style,"showRowStripes"), "column_stripes":flag(style,"showColumnStripes"),
        "formats":dxfs(table), "column_formats":columns, "auto_filter":filter,"filtered":active});
    Ok((area, info))
}

fn read(zip: &mut package::Archive<'_>, path: &str, sheet: Node<'_, '_>) -> Result<Vec<Table>> {
    let Some(parts) = child(sheet, "tableParts") else {
        return Ok(Vec::new());
    };
    let (namespace, rel) = match sheet.tag_name().namespace() {
        Some(ns) if ns == SHEET.0 => (ns, R_STRICT),
        Some(ns) if ns == SHEET.1 => (ns, R_NORMAL),
        _ => return Err(invalid("unsupported Excel table namespace")),
    };
    let (dir, file) = path
        .rsplit_once('/')
        .ok_or_else(|| invalid("unsupported worksheet location"))?;
    let rels = package::xml(zip, &format!("{dir}/_rels/{file}.rels"), 2 << 20)?;
    let doc = Document::parse(&rels)?;
    let mut links = HashMap::new();
    for link in doc
        .root_element()
        .children()
        .filter(|n| n.has_tag_name((REL, "Relationship")))
    {
        if let Some(id) = link.attribute("Id")
            && links.insert(id, link).is_some()
        {
            return Err(invalid("ambiguous table relationship"));
        }
    }
    let mut tables: Vec<Table> = Vec::new();
    let mut used = HashSet::new();
    let mut remaining = 8 << 20;
    let kind = format!("{rel}/table");
    for item in parts
        .children()
        .filter(|n| n.has_tag_name((namespace, "tablePart")))
    {
        let link = item
            .attribute((rel, "id"))
            .and_then(|id| links.get(id))
            .filter(|link| {
                link.attribute("Type") == Some(kind.as_str())
                    && matches!(link.attribute("TargetMode"), None | Some("Internal"))
            })
            .ok_or_else(|| invalid("invalid Excel table relationship"))?;
        let part =
            super::super::charts::resolve(dir, link.attribute("Target").unwrap_or_default())?;
        if tables.len() >= 256
            || !part
                .strip_prefix("xl/tables/")
                .is_some_and(|s| s.ends_with(".xml") && !s.contains('/'))
            || !used.insert(part.clone())
        {
            return Err(invalid("unsupported Excel table part"));
        }
        let xml = package::xml(zip, &part, remaining)?;
        remaining -= xml.len() as u64;
        let (area, info) = describe(&xml, namespace)?;
        if tables
            .iter()
            .any(|t| t.area.intersects(area) || t.info["name"] == info["name"])
        {
            return Err(invalid("ambiguous Excel tables"));
        }
        tables.push(Table {
            part,
            xml,
            info,
            area,
        });
    }
    if tables.len() == 1 {
        let table = &mut tables[0];
        let f = &table.info["auto_filter"];
        if !f.is_null() {
            let mut last = table.area.1;
            last.row -= u32::from(table.info["totals"] == true);
            let safe = table.info["header"] == true
                && last.row > table.area.0.row
                && f["range"] == format!("{}:{}", table.area.0.a1(), last.a1())
                && f["supported"] == true
                && require(sheet, "sheetData")?.default_namespace() == Some(namespace)
                && child(sheet, "autoFilter").is_none()
                && child(sheet, "sortState").is_none()
                && !flag(child(sheet, "sheetFormatPr"), "zeroHeight")
                && !autofilter::has_total(require(sheet, "sheetData")?);
            table.info["auto_filter"]["supported"] = json!(safe);
        }
    } else {
        for table in &mut tables {
            if table.info["auto_filter"].is_object() {
                table.info["auto_filter"]["supported"] = json!(false);
            }
        }
    }
    Ok(tables)
}

pub(in crate::excel) fn inspect(
    zip: &mut package::Archive<'_>,
    path: &str,
    sheet: Node<'_, '_>,
) -> Value {
    // Faults in an optional related part must not prevent opening the data.
    match read(zip, path, sheet) {
        Ok(tables) => Value::Array(tables.into_iter().map(|t| t.info).collect()),
        Err(_) => Value::Null,
    }
}

// Keep the initial set of filtered-out rows across edits to imported data.
// A user may correct a value before clearing or reapplying the filter.
pub(in crate::excel) fn snapshot_import(
    zip: &mut package::Archive<'_>,
    path: &str,
    sheet: Node<'_, '_>,
) -> Option<(String, String)> {
    let table = read(zip, path, sheet).ok()?.into_iter().next()?;
    if table.info["auto_filter"]["supported"] != true
        || !autofilter::needs_mask(&table.xml)
        || super::super::charts::incoming(zip, &table.part).ok()? != 1
    {
        return None;
    }
    let doc = Document::parse(&table.xml).ok()?;
    let filter = child(doc.root_element(), "autoFilter")?;
    child(filter, "filterColumn")?;
    let (_, tag) = autofilter::filtered_rows(sheet, filter, zip).ok()?;
    let xml = splice(&table.xml, vec![(filter.range(), tag)]).ok()?;
    (xml.len() <= 8 << 20).then_some((table.part, xml))
}

pub(super) fn check_range(
    zip: &mut package::Archive<'_>,
    path: &str,
    sheet: Node<'_, '_>,
    area: Rect,
) -> Result<()> {
    if read(zip, path, sheet)?
        .iter()
        .any(|t| t.area.intersects(area))
    {
        return Err(invalid("range overlaps an Excel table"));
    }
    Ok(())
}

fn builtin(value: &str) -> bool {
    [
        ("TableStyleLight", 21),
        ("TableStyleMedium", 28),
        ("TableStyleDark", 11),
    ]
    .iter()
    .any(|(prefix, max)| {
        value
            .strip_prefix(prefix)
            .and_then(|s| s.parse::<u8>().ok())
            .is_some_and(|n| (1..=*max).contains(&n) && value == format!("{prefix}{n}"))
    })
}

fn appearance(doc: &Document<'_>, change: &Change) -> Result<String> {
    let Change::TableOptions {
        style,
        row_stripes,
        column_stripes,
        first_column,
        last_column,
        ..
    } = change
    else {
        unreachable!()
    };
    let table = doc.root_element();
    let mut attrs = Vec::new();
    if let Some(name) = style {
        if !builtin(name) {
            return Err(invalid("choose an Excel built-in table style"));
        }
        attrs.push(("name", name.clone()));
    }
    for (key, value) in [
        ("showRowStripes", row_stripes),
        ("showColumnStripes", column_stripes),
        ("showFirstColumn", first_column),
        ("showLastColumn", last_column),
    ] {
        if let Some(value) = value {
            attrs.push((key, u8::from(*value).to_string()));
        }
    }
    if attrs.is_empty() {
        return Err(invalid("missing Excel table style options"));
    }
    let mut old = table
        .children()
        .filter(|n| n.has_tag_name("tableStyleInfo"));
    if let Some(node) = old.next() {
        if old.next().is_some() || node.tag_name().namespace() != table.tag_name().namespace() {
            return Err(invalid("ambiguous table style"));
        }
        return splice(
            doc.input_text(),
            vec![(node.range(), attributes(node, &attrs)?)],
        );
    }
    let at = require(table, "tableColumns")?.range().end;
    let mut tag = format!(
        r#"<tableStyleInfo xmlns="{}""#,
        table.tag_name().namespace().unwrap_or_default()
    );
    for (key, value) in attrs {
        tag += &format!(r#" {key}="{value}""#);
    }
    tag += "/>";
    splice(doc.input_text(), vec![(at..at, tag)])
}

pub(super) fn apply(
    zip: &mut package::Archive<'_>,
    path: &str,
    sheet_name: &str,
    sheet: Node<'_, '_>,
    change: &Change,
) -> Result<HashMap<String, String>> {
    let (name, range) = match change {
        Change::TableOptions { name, range, .. } | Change::TableFilter { name, range, .. } => {
            (name, range)
        }
        _ => unreachable!(),
    };
    let area = Rect::parse(range)?;
    let table = read(zip, path, sheet)?
        .into_iter()
        .find(|t| t.area == area && t.info["name"] == *name)
        .ok_or_else(|| invalid("unknown or changed Excel table"))?;
    if super::super::charts::incoming(zip, &table.part)? != 1 {
        return Err(invalid("shared Excel table part"));
    }
    let doc = Document::parse(&table.xml)?;
    let mut updates = HashMap::new();
    let xml = if let Change::TableFilter { filters, .. } = change {
        if table.info["auto_filter"]["supported"] != true
            || child(doc.root_element(), "sortState").is_some()
        {
            return Err(invalid("unsupported Excel table filter"));
        }
        let (worksheet, table_xml) =
            autofilter::apply_table(zip, sheet_name, sheet, doc.root_element(), filters)?;
        updates.insert(path.to_owned(), worksheet);
        table_xml
    } else {
        appearance(&doc, change)?
    };
    Document::parse(&xml)?;
    updates.insert(table.part, xml);
    Ok(updates)
}
