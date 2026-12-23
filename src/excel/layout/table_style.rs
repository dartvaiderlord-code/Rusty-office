//! Format a rectangular range by deriving styles from existing cell XFs.
//! No values, formula caches or named ListObjects need to be rewritten.
use super::*;
pub mod borders;
pub(super) mod patch;

struct Definitions<'a> {
    group: Node<'a, 'a>,
    original: Vec<Node<'a, 'a>>,
    known: HashMap<String, usize>,
    additions: String,
    limit: usize,
    next: usize,
}

impl<'a> Definitions<'a> {
    fn new(root: Node<'a, 'a>, name: &str, limit: usize) -> Result<Self> {
        let group = require(root, name)?;
        let original: Vec<_> = group.children().filter(Node::is_element).collect();
        let known = original
            .iter()
            .enumerate()
            .map(|(i, n)| (source(*n).to_owned(), i))
            .collect();
        Ok(Self {
            group,
            next: original.len(),
            original,
            known,
            additions: String::new(),
            limit,
        })
    }

    fn get(&self, index: usize) -> Result<Node<'a, 'a>> {
        self.original
            .get(index)
            .copied()
            .ok_or_else(|| invalid("invalid inherited style"))
    }

    fn intern(&mut self, tag: String) -> Result<usize> {
        if let Some(id) = self.known.get(&tag) {
            return Ok(*id);
        }
        let next = self.next;
        if next >= self.limit || self.additions.len() + tag.len() > 8 << 20 {
            return Err(invalid("table style limit exceeded"));
        }
        self.next += 1;
        self.additions.push_str(&tag);
        self.known.insert(tag, next);
        Ok(next)
    }

    fn write(self, edits: &mut Vec<(Range<usize>, String)>) -> Result<()> {
        if !self.additions.is_empty() {
            let count = self.next;
            edits.push((
                self.group.range(),
                append(self.group, &self.additions, Some(count))?,
            ));
        }
        Ok(())
    }
}

fn property(node: Node<'_, '_>, name: &str, default: usize) -> Result<usize> {
    match node.attribute(name) {
        None => Ok(default),
        Some(s) => s
            .parse()
            .map_err(|_| invalid("invalid worksheet style index")),
    }
}

fn table_font(font: Node<'_, '_>, header: bool) -> Result<String> {
    let xml = source(font);
    let at = opening_end(xml)?;
    let bold = if header { "<b/>" } else { "" };
    let rgb = if header { "FFFFFFFF" } else { "FF233348" };
    let color = format!(r#"<color rgb="{rgb}"/>"#);
    if xml[..at].ends_with('/') {
        let name = xml[1..at - 1]
            .split_whitespace()
            .next()
            .ok_or_else(|| invalid("missing font name"))?;
        return Ok(format!("{}>{bold}{color}</{name}>", &xml[..at - 1]));
    }
    // Excel expects the text effects and size before color, then the
    // font name, family, charset and scheme. Keep producer extensions.
    let mut effects = String::new();
    let mut properties = String::new();
    for n in font.children() {
        let tag = source(n);
        if n.is_element() && n.tag_name().namespace() == font.tag_name().namespace() {
            match n.tag_name().name() {
                "b" | "color" => continue,
                "i" | "strike" | "outline" | "shadow" | "condense" | "extend" | "u"
                | "vertAlign" | "sz" => {
                    effects.push_str(tag);
                    continue;
                }
                _ => {}
            }
        }
        properties.push_str(tag);
    }
    let end = xml
        .rfind("</")
        .ok_or_else(|| invalid("missing font closing tag"))?;
    Ok(format!(
        "{}{bold}{effects}{color}{properties}{}",
        &xml[..=at],
        &xml[end..]
    ))
}

fn fill(fills: &mut Definitions<'_>, color: &str) -> Result<usize> {
    fills.intern(format!(
        r#"<fill><patternFill patternType="solid"><fgColor rgb="{}"/><bgColor indexed="64"/></patternFill></fill>"#,
        rgb(color)?
    ))
}

pub(super) fn apply(
    xml: &str,
    sheet: Node<'_, '_>,
    style_xml: &str,
    change: &Change,
) -> Result<(String, String)> {
    let Change::TableStyle {
        range,
        header,
        bands,
        accent,
        stripe,
    } = change
    else {
        return Err(invalid("expected a table style"));
    };
    let area = Rect::parse(range)?;
    let cols = area.1.column - area.0.column + 1;
    let offset = |a: Address| ((a.row - area.0.row) * cols + a.column - area.0.column) as usize;
    let mut ids = inherited(sheet, area)?;
    let doc = Document::parse(style_xml)?;
    let root = root(&doc)?;
    let mut fonts = Definitions::new(root, "fonts", 512)?;
    let mut fills = Definitions::new(root, "fills", 65490)?;
    let mut xfs = Definitions::new(root, "cellXfs", 65490)?;
    let top = if *header {
        fill(&mut fills, accent)?
    } else {
        0
    };
    let band = if *bands { fill(&mut fills, stripe)? } else { 0 };
    let mut styles = HashMap::new();
    let mut header_fonts = HashMap::new();
    for (i, id) in ids.iter_mut().enumerate() {
        let row = i / cols as usize;
        let head = *header && row == 0;
        let fill = if head {
            top
        } else if (row - usize::from(*header)).is_multiple_of(2) {
            band
        } else {
            0
        };
        let key = (*id, head, fill);
        if let Some(known) = styles.get(&key) {
            *id = *known;
            continue;
        }
        let xf = xfs.get(*id)?;
        let mut attrs = vec![("fillId", fill.to_string()), ("applyFill", "1".into())];
        let original = property(xf, "fontId", 0)?;
        let base_font = fonts.get(original)?;
        // A former heading on a light stripe would otherwise remain white.
        let was_heading = child(base_font, "color")
            .and_then(|n| n.attribute("rgb"))
            .is_some_and(|s| s.eq_ignore_ascii_case("FFFFFFFF"))
            && child(base_font, "b").is_some();
        if head || was_heading {
            let font = if let Some(v) = header_fonts.get(&(original, head)) {
                *v
            } else {
                let v = fonts.intern(table_font(base_font, head)?)?;
                header_fonts.insert((original, head), v);
                v
            };
            attrs.extend([("fontId", font.to_string()), ("applyFont", "1".into())]);
        }
        *id = xfs.intern(attributes(xf, &attrs)?)?;
        styles.insert(key, *id);
    }
    let mut edits = Vec::new();
    fonts.write(&mut edits)?;
    fills.write(&mut edits)?;
    xfs.write(&mut edits)?;
    let updated = splice(style_xml, edits)?;
    if updated.len() > 16 << 20 {
        return Err(invalid("styles exceed worksheet limit"));
    }
    Document::parse(&updated)?;
    let sheet = styles::set(xml, sheet, area, |a| ids[offset(a)])?;
    Ok((sheet, updated))
}

fn inherited(sheet: Node<'_, '_>, area: Rect) -> Result<Vec<usize>> {
    let rows = area.1.row - area.0.row + 1;
    let cols = area.1.column - area.0.column + 1;
    if u64::from(rows) * u64::from(cols) > 100_000 {
        return Err(invalid("table formatting exceeds 100000 cells"));
    }
    let offset = |a: Address| ((a.row - area.0.row) * cols + a.column - area.0.column) as usize;
    let mut base = vec![0; cols as usize];
    if let Some(group) = child(sheet, "cols") {
        for col in group
            .children()
            .filter(|n| n.has_tag_name("col") && n.has_attribute("style"))
        {
            let first = property(col, "min", 0)?.max(area.0.column as usize);
            let last = property(col, "max", 0)?.min(area.1.column as usize);
            if first <= last {
                base[first - area.0.column as usize..=last - area.0.column as usize]
                    .fill(property(col, "style", 0)?);
            }
        }
    }
    let mut ids = base.repeat(rows as usize);
    for row in require(sheet, "sheetData")?
        .children()
        .filter(|n| n.has_tag_name("row"))
    {
        let r = autofilter::row_id(row)?;
        if !(area.0.row..=area.1.row).contains(&r) {
            continue;
        }
        if row.has_attribute("s") && !matches!(row.attribute("customFormat"), Some("false" | "0")) {
            let start = ((r - area.0.row) * cols) as usize;
            ids[start..start + cols as usize].fill(property(row, "s", 0)?);
        }
        for cell in row
            .children()
            .filter(|n| n.has_tag_name("c") && n.has_attribute("s"))
        {
            let a = address(cell)?;
            if area.contains(a) {
                ids[offset(a)] = property(cell, "s", 0)?;
            }
        }
    }
    Ok(ids)
}
