//! Apply cell formats without rewriting unrelated cells or materializing an
//! entire worksheet. Insert only missing rows/cells inside the target rectangle.
use super::*;
use std::fmt::Write;

fn insert_children(node: Node<'_, '_>, name: &str, items: &str) -> Result<(Range<usize>, String)> {
    let xml = source(node);
    if let Some(head) = xml.strip_suffix("/>") {
        let tag = head[1..].split_whitespace().next().unwrap_or(name);
        return Ok((node.range(), format!("{head}>{items}</{tag}>")));
    }
    let at = child(node, "extLst")
        .map(|n| n.range().start)
        .or_else(|| xml.rfind("</").map(|i| node.range().start + i))
        .ok_or_else(|| invalid("missing end tag"))?;
    Ok((at..at, items.to_owned()))
}

pub(super) fn set(
    xml: &str,
    root: Node<'_, '_>,
    rect: Rect,
    style: impl Fn(Address) -> usize,
) -> Result<String> {
    let rows = rect.1.row - rect.0.row + 1;
    let cols = rect.1.column - rect.0.column + 1;
    if u64::from(rows) * u64::from(cols) > 100_000 {
        return Err(invalid("formatting exceeds 100000 cells"));
    }
    let data = require(root, "sheetData")?;
    let mut edits = Vec::new();
    let blanks = |row, from, to| {
        let mut s = String::new();
        for column in from..to {
            let a = Address { row, column };
            write!(s, "<c r=\"{}\" s=\"{}\"/>", a.a1(), style(a)).unwrap();
        }
        s
    };
    let new_rows = |from, to| {
        let mut s = String::new();
        for row in from..to {
            let content = blanks(row, rect.0.column, rect.1.column + 1);
            write!(s, "<row r=\"{row}\">{content}</row>").unwrap();
        }
        s
    };
    let mut next = rect.0.row;
    let mut prev = 0;
    for row in data.children().filter(|n| n.has_tag_name("row")) {
        let r = row
            .attribute("r")
            .and_then(|v| v.parse::<u32>().ok())
            .ok_or_else(|| invalid("expected explicit row numbers"))?;
        if r <= prev {
            return Err(invalid("unordered worksheet rows"));
        }
        prev = r;
        if r < next {
            continue;
        }
        if next < r {
            let at = row.range().start;
            edits.push((at..at, new_rows(next, r.min(rect.1.row + 1))));
        }
        next = r + 1;
        if r > rect.1.row {
            break;
        }
        let mut col = rect.0.column;
        let mut last = 0;
        for cell in row.children().filter(|n| n.has_tag_name("c")) {
            let a = address(cell)?;
            if a.row != r || a.column <= last {
                return Err(invalid("unordered cells or inconsistent row numbers"));
            }
            last = a.column;
            if a.column < col {
                continue;
            }
            if col < a.column {
                let at = cell.range().start;
                edits.push((at..at, blanks(r, col, a.column.min(rect.1.column + 1))));
            }
            col = a.column + 1;
            if a.column > rect.1.column {
                break;
            }
            edits.push((
                cell.range(),
                attributes(cell, &[("s", style(a).to_string())])?,
            ));
        }
        if col <= rect.1.column {
            edits.push(insert_children(
                row,
                "row",
                &blanks(r, col, rect.1.column + 1),
            )?);
        }
        if let Some(attr) = row.attribute_node("spans")
            && !source(row).ends_with("/>")
        {
            edits.push((attr.range(), String::new()));
        }
    }
    if next <= rect.1.row {
        edits.push(insert_children(
            data,
            "sheetData",
            &new_rows(next, rect.1.row + 1),
        )?);
    }
    if let Some(d) = child(root, "dimension") {
        let old = Rect::parse(d.attribute("ref").unwrap_or(""))?;
        let from = Address {
            row: old.0.row.min(rect.0.row),
            column: old.0.column.min(rect.0.column),
        };
        let to = Address {
            row: old.1.row.max(rect.1.row),
            column: old.1.column.max(rect.1.column),
        };
        if (from, to) != (old.0, old.1) {
            edits.push((
                d.range(),
                attributes(d, &[("ref", format!("{}:{}", from.a1(), to.a1()))])?,
            ));
        }
    }
    let out = splice(xml, edits)?;
    Document::parse(&out)?;
    Ok(out)
}

// Reuse an identical definition to avoid exhausting Excel's font/style limits
// when the user repeatedly applies a toolbar action.
fn register(
    group: Node<'_, '_>,
    tag: &str,
    limit: usize,
    edits: &mut Vec<(Range<usize>, String)>,
) -> Result<usize> {
    let mut count = 0;
    for n in group.children().filter(Node::is_element) {
        if source(n) == tag {
            return Ok(count);
        }
        count += 1;
    }
    if count >= limit {
        return Err(invalid("Excel style limit exceeded"));
    }
    edits.push((group.range(), append(group, tag, Some(count + 1))?));
    Ok(count)
}

// A custom format ID is meaningful only in its original workbook. Import the
// code itself, reusing an existing definition when possible. Never renumber
// imported formats or rewrite cells that happen to reference them.
pub(super) fn custom_number_format(
    root: Node<'_, '_>,
    code: &str,
    edits: &mut Vec<(Range<usize>, String)>,
) -> Result<u32> {
    let group = child(root, "numFmts");
    let mut count = 0;
    let mut id = 164;
    if let Some(group) = group {
        for item in group.children().filter(|n| n.has_tag_name("numFmt")) {
            let existing = item
                .attribute("numFmtId")
                .and_then(|v| v.parse::<u32>().ok())
                .ok_or_else(|| invalid("invalid custom number format ID"))?;
            if item.attribute("formatCode") == Some(code) {
                return Ok(existing);
            }
            id = id.max(existing.saturating_add(1));
            count += 1;
        }
    }
    if id > 65535
        || count >= 200
        || code.is_empty()
        || code.encode_utf16().count() >= 255
        || code.chars().any(char::is_control)
    {
        return Err(invalid("invalid or excessive custom number formats"));
    }
    let tag = format!(
        "<numFmt numFmtId=\"{id}\" formatCode=\"{}\"/>",
        quick_xml::escape::escape(code)
    );
    if let Some(group) = group {
        let updated = if source(group).ends_with("/>") {
            let old = attributes(group, &[("count", "1".into())])?;
            format!("{}>{tag}</numFmts>", &old[..old.len() - 2])
        } else {
            append(group, &tag, Some(count + 1))?
        };
        edits.push((group.range(), updated));
    } else {
        let at = require(root, "fonts")?.range().start;
        edits.push((at..at, format!("<numFmts count=\"1\">{tag}</numFmts>")));
    }
    Ok(id)
}

pub(super) fn define(styles: &str, f: &CellFormat) -> Result<(String, usize)> {
    let doc = Document::parse(styles)?;
    let root = root(&doc)?;
    let mut edits = Vec::new();
    let size = f.points.unwrap_or(11.);
    let family = f.family.as_deref().unwrap_or("Calibri");
    if !(1.0..=409.).contains(&size)
        || f.number_format >= 164
        || family.is_empty()
        || family.chars().count() > 128
        || family.chars().any(char::is_control)
    {
        return Err(invalid("invalid font or number format"));
    }
    let number = match &f.number_format_code {
        Some(code) => custom_number_format(root, code, &mut edits)?,
        None => u32::from(f.number_format),
    };
    let mut font = String::from("<font>");
    for (enabled, tag) in [
        (f.bold, "b"),
        (f.italic, "i"),
        (f.strike, "strike"),
        (f.underline, "u"),
    ] {
        if enabled {
            write!(font, "<{tag}/>").unwrap();
        }
    }
    write!(font, "<sz val=\"{size}\"/>").unwrap();
    if let Some(color) = &f.color {
        write!(font, "<color rgb=\"{}\"/>", rgb(color)?).unwrap();
    }
    write!(
        font,
        "<name val=\"{}\"/></font>",
        quick_xml::escape::escape(family)
    )
    .unwrap();
    let font_id = register(require(root, "fonts")?, &font, 512, &mut edits)?;
    let fill_id = if let Some(fill) = &f.fill {
        let tag = format!(
            "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"{}\"/><bgColor indexed=\"64\"/></patternFill></fill>",
            rgb(fill)?
        );
        register(require(root, "fills")?, &tag, 65490, &mut edits)?
    } else {
        0
    };
    let border_id = if !f.edges.is_empty() {
        let border = table_style::borders::portable(&f.edges)?;
        register(require(root, "borders")?, &border, 65490, &mut edits)?
    } else if let Some(color) = &f.border {
        let color = rgb(color)?;
        let mut border = String::from("<border>");
        for side in ["left", "right", "top", "bottom"] {
            write!(
                border,
                "<{side} style=\"thin\"><color rgb=\"{color}\"/></{side}>"
            )
            .unwrap();
        }
        border += "<diagonal/></border>";
        register(require(root, "borders")?, &border, 65490, &mut edits)?
    } else {
        0
    };
    let mut align = format!("wrapText=\"{}\"", u8::from(f.wrap));
    if let Some(h) = f.horizontal.as_deref() {
        if !matches!(
            h,
            "general"
                | "left"
                | "right"
                | "center"
                | "justify"
                | "fill"
                | "centerContinuous"
                | "distributed"
        ) {
            return Err(invalid("invalid horizontal alignment"));
        }
        write!(align, " horizontal=\"{h}\"").unwrap();
    }
    if let Some(v) = f.vertical.as_deref() {
        if !matches!(v, "top" | "bottom" | "center" | "justify" | "distributed") {
            return Err(invalid("invalid vertical alignment"));
        }
        write!(align, " vertical=\"{v}\"").unwrap();
    }
    if let Some(r) = f.rotation {
        if !(-90..=90).contains(&r) {
            return Err(invalid("rotation must be between -90 and 90 degrees"));
        }
        let rotation = if r < 0 { 90 - r } else { r };
        write!(align, " textRotation=\"{rotation}\"").unwrap();
    }
    let xf = format!(
        "<xf numFmtId=\"{number}\" fontId=\"{font_id}\" fillId=\"{fill_id}\" borderId=\"{border_id}\" xfId=\"0\" applyFont=\"1\" applyFill=\"1\" applyBorder=\"1\" applyNumberFormat=\"1\" applyAlignment=\"1\"><alignment {align}/></xf>"
    );
    let id = register(require(root, "cellXfs")?, &xf, 65490, &mut edits)?;
    Ok((splice(styles, edits)?, id))
}
