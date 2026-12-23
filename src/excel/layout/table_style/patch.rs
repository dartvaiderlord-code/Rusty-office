//! Change only named properties. Reusing the first cell's format for an entire
//! selection would turn dates into numbers, remove borders and lose formatting.
use super::*;

fn replace_font(old: Node<'_, '_>, changed: &HashMap<&str, String>) -> Result<String> {
    // Re-emit the known children in SpreadsheetML order, preserving the
    // unedited element XML (theme, script, double underline, etc.).
    let tags = [
        "b",
        "i",
        "strike",
        "condense",
        "extend",
        "outline",
        "shadow",
        "u",
        "vertAlign",
        "sz",
        "color",
        "name",
        "family",
        "charset",
        "scheme",
    ];
    let mut body = String::new();
    for tag in tags {
        if let Some(text) = changed.get(tag) {
            body.push_str(text);
        } else if let Some(n) = child(old, tag) {
            body.push_str(source(n));
        }
    }
    for n in old.children().filter(Node::is_element) {
        if !tags.contains(&n.tag_name().name())
            || n.tag_name().namespace() != old.tag_name().namespace()
        {
            body.push_str(source(n));
        }
    }
    let raw = source(old);
    let at = opening_end(raw)?;
    let start = raw[..at].trim_end_matches('/');
    let name = start[1..]
        .split_whitespace()
        .next()
        .ok_or_else(|| invalid("invalid font"))?;
    Ok(format!("{start}>{body}</{name}>"))
}
fn align(xf: &str, updates: &[(&str, String)]) -> Result<String> {
    let doc = Document::parse(xf)?;
    let root = doc.root_element();
    if let Some(node) = child(root, "alignment") {
        return splice(xf, vec![(node.range(), attributes(node, updates)?)]);
    }
    let blank = Document::parse("<alignment/>")?;
    let tag = attributes(blank.root_element(), updates)?;
    if let Some(node) = root.children().find(Node::is_element) {
        let start = node.range().start;
        splice(xf, vec![(start..start, tag)])
    } else {
        append(root, &tag, None)
    }
}

pub(in crate::excel::layout) fn apply(
    xml: &str,
    sheet: Node<'_, '_>,
    style_xml: &str,
    area: Rect,
    format: &Value,
) -> Result<(String, String)> {
    let keys = format
        .as_object()
        .ok_or_else(|| invalid("expected style properties"))?;
    if keys.is_empty()
        || keys.contains_key("border")
        || keys.contains_key("edges")
        || keys.values().any(Value::is_null)
    {
        return Err(invalid(
            "provide style properties or use borders separately",
        ));
    }
    let f: CellFormat = serde_json::from_value(format.clone())?;
    let mut ids = inherited(sheet, area)?;
    let doc = Document::parse(style_xml)?;
    let root = root(&doc)?;
    let mut fonts = Definitions::new(root, "fonts", 512)?;
    let mut fills = Definitions::new(root, "fills", 65490)?;
    let mut xfs = Definitions::new(root, "cellXfs", 65490)?;
    let mut edits = Vec::new();
    let mut props = HashMap::new();
    for (key, tag, value) in [
        ("bold", "b", f.bold),
        ("italic", "i", f.italic),
        ("underline", "u", f.underline),
        ("strike", "strike", f.strike),
    ] {
        if keys.contains_key(key) {
            props.insert(
                tag,
                if value {
                    format!("<{tag}/>")
                } else {
                    String::new()
                },
            );
        }
    }
    if let Some(family) = &f.family {
        if family.trim().is_empty()
            || family.chars().count() > 128
            || family.chars().any(char::is_control)
        {
            return Err(invalid("invalid font family"));
        }
        props.insert(
            "name",
            format!(r#"<name val="{}"/>"#, quick_xml::escape::escape(family)),
        );
        props.insert("scheme", String::new());
    }
    if let Some(points) = f.points {
        if !(1.0..=409.).contains(&points) {
            return Err(invalid("invalid font size"));
        }
        props.insert("sz", format!(r#"<sz val="{points}"/>"#));
    }
    if let Some(color) = &f.color {
        props.insert(
            "color",
            if color == "auto" {
                String::new()
            } else {
                format!(r#"<color rgb="{}"/>"#, rgb(color)?)
            },
        );
    }
    let mut attrs = Vec::new();
    if let Some(c) = &f.fill {
        let id = if c == "none" { 0 } else { fill(&mut fills, c)? };
        attrs.extend([("fillId", id.to_string()), ("applyFill", "1".into())]);
    }
    if keys.contains_key("number_format") || f.number_format_code.is_some() {
        if f.number_format >= 164
            || keys.contains_key("number_format") && f.number_format_code.is_some()
        {
            return Err(invalid("invalid number format"));
        }
        let id = match &f.number_format_code {
            Some(code) => styles::custom_number_format(root, code, &mut edits)?,
            None => u32::from(f.number_format),
        };
        attrs.extend([
            ("numFmtId", id.to_string()),
            ("applyNumberFormat", "1".into()),
        ]);
    }
    let mut alignment = Vec::new();
    if let Some(key) = f.horizontal {
        if !matches!(
            key.as_str(),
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
        alignment.push(("horizontal", key));
    }
    if let Some(key) = f.vertical {
        if !matches!(
            key.as_str(),
            "top" | "bottom" | "center" | "justify" | "distributed"
        ) {
            return Err(invalid("invalid vertical alignment"));
        }
        alignment.push(("vertical", key));
    }
    if keys.contains_key("wrap") {
        alignment.push(("wrapText", u8::from(f.wrap).to_string()));
    }
    if let Some(deg) = f.rotation {
        if !(-90..=90).contains(&deg) {
            return Err(invalid("invalid rotation"));
        }
        alignment.push((
            "textRotation",
            (if deg < 0 { 90 - deg } else { deg }).to_string(),
        ));
    }
    if !alignment.is_empty() {
        attrs.push(("applyAlignment", "1".into()));
    }
    let mut styles = HashMap::new();
    let mut known = HashMap::new();
    for id in &mut ids {
        if let Some(known) = styles.get(id) {
            *id = *known;
            continue;
        }
        let xf = xfs.get(*id)?;
        let mut attrs = attrs.clone();
        if !props.is_empty() {
            let index = property(xf, "fontId", 0)?;
            let target = if let Some(v) = known.get(&index) {
                *v
            } else {
                let target = fonts.intern(replace_font(fonts.get(index)?, &props)?)?;
                known.insert(index, target);
                target
            };
            attrs.extend([("fontId", target.to_string()), ("applyFont", "1".into())]);
        }
        let mut tag = attributes(xf, &attrs)?;
        if !alignment.is_empty() {
            tag = align(&tag, &alignment)?;
        }
        let next = xfs.intern(tag)?;
        styles.insert(*id, next);
        *id = next;
    }
    fonts.write(&mut edits)?;
    fills.write(&mut edits)?;
    xfs.write(&mut edits)?;
    let result = splice(style_xml, edits)?;
    if result.len() > 16 << 20 {
        return Err(invalid("style limit exceeded"));
    }
    Document::parse(&result)?;
    let cols = area.1.column - area.0.column + 1;
    let out = styles::set(xml, sheet, area, |p| {
        ids[((p.row - area.0.row) * cols + p.column - area.0.column) as usize]
    })?;
    Ok((out, result))
}
