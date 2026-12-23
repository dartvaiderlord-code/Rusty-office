//! Word editing commands. Paragraph, table and run indices start at zero.
pub mod clipboard;
pub mod equations;
mod format;
pub mod pages;
pub mod pictures;
mod preserve;
use crate::{Result, invalid, namespaces, package};
pub use format::{ParagraphFormat, Script};
pub use preserve::{CellProperties, TableBorder, TableProperties, TableSide, TableStyle};
pub(crate) use preserve::{is_patch, patch_text, table_properties, table_styles, word_stories};
use rdocx::{Alignment, Document, Length, Run};
use serde::Deserialize;
use serde_json::{Value, json};

pub(crate) fn open(bytes: &[u8], strict: bool) -> Result<Document> {
    use std::{collections::HashMap, io::Cursor};
    if !strict {
        return Ok(Document::from_bytes(bytes)?);
    }
    // The projected package is only for reading. Never serialize this model
    // over a Strict document. Supported edits go into the original package.
    let mut zip = zip::ZipArchive::new(Cursor::new(bytes))?;
    let mut updates = HashMap::new();
    for index in 0..zip.len() {
        let name = zip.by_index_raw(index)?.name()?.into_owned();
        let rels = name.ends_with(".rels");
        if !(rels || name.starts_with("word/") && name.ends_with(".xml")) {
            continue;
        }
        let xml = package::xml(&mut zip, &name, 128 << 20)?;
        if let Some(new) = namespaces::map(&xml, rels, false, namespaces::WORD)? {
            updates.insert(name, new);
        }
    }
    if !updates.contains_key("word/document.xml") {
        return Err(invalid("unsupported Strict Word main part"));
    }
    Ok(Document::from_bytes(&package::patch(bytes, updates)?)?)
}

#[derive(Default, Debug, Clone, Deserialize, serde::Serialize, PartialEq)]
#[serde(default, deny_unknown_fields)]
pub struct Font {
    pub bold: Option<bool>,
    pub italic: Option<bool>,
    pub underline: Option<bool>,
    pub strike: Option<bool>,
    pub family: Option<String>,
    pub points: Option<f64>,
    pub color: Option<String>,
    pub highlight: Option<String>,
    pub script: Option<Script>,
    pub all_caps: Option<bool>,
    pub small_caps: Option<bool>,
}
impl Font {
    fn apply(&self, run: &mut Run<'_>) -> Result<()> {
        if let Some(b) = self.bold {
            run.set_bold(b);
        }
        if let Some(b) = self.italic {
            run.set_italic(b);
        }
        if let Some(b) = self.underline {
            run.set_underline(b);
        }
        if let Some(b) = self.strike {
            run.set_strike(b);
        }
        if let Some(ref s) = self.family {
            if s.is_empty() || s.chars().count() > 128 || s.chars().any(char::is_control) {
                return Err(invalid("invalid font name"));
            }
            run.set_font(s);
        }
        if let Some(n) = self.points {
            if !(1.0..=1638.0).contains(&n) {
                return Err(invalid("invalid font size"));
            }
            run.set_size(n);
        }
        if let Some(ref s) = self.color {
            if s.len() != 6 || !s.bytes().all(|c| c.is_ascii_hexdigit()) {
                return Err(invalid("expected RRGGBB"));
            }
            run.set_color(s);
        }
        if let Some(color) = self.highlight.as_deref()
            && !run.set_highlight_value(Some(color))
        {
            return Err(invalid("invalid Word highlight color"));
        }
        if let Some(script) = self.script {
            match script {
                Script::Superscript => run.set_superscript(),
                Script::Subscript => run.set_subscript(),
                Script::Baseline => run.set_subscript_value(None),
            }
        }
        if let Some(b) = self.all_caps {
            run.set_all_caps(b);
        }
        if let Some(b) = self.small_caps {
            run.set_small_caps(b);
        }
        Ok(())
    }
}

#[derive(Debug, Clone, Deserialize, serde::Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Align {
    Left,
    Center,
    Right,
    Justify,
}
impl Align {
    fn native(&self) -> Alignment {
        match self {
            Self::Left => Alignment::Left,
            Self::Center => Alignment::Center,
            Self::Right => Alignment::Right,
            Self::Justify => Alignment::Justify,
        }
    }
}

/// A non-empty half-open range of Unicode scalar offsets in a Word paragraph.
/// Only the supplied font properties are overwritten.
#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct FormatSpan {
    pub start: usize,
    pub end: usize,
    pub font: Font,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ParagraphLayout {
    pub line: Option<LineHeight>,
    pub tabs: Option<Vec<TabStop>>,
    pub mark: Option<Font>,
}
#[derive(Debug, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum LineHeight {
    ExactPt(f64),
    MinimumPt(f64),
    Multiple(f64),
}
#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct TabStop {
    pub position_pt: f64,
    pub align: String,
}

#[derive(Debug, Deserialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
pub enum Edit {
    /// Direct paragraph metrics. Does not rewrite runs, drawings or equations.
    PatchParagraphLayout {
        paragraph: usize,
        layout: ParagraphLayout,
    },
    /// Change margins, paper or orientation in a single-section package.
    PatchPageSetup {
        setup: pages::Setup,
    },
    /// One literal text node from word_stories, inside an existing part.
    PatchStory {
        part: String,
        index: usize,
        from: String,
        text: String,
    },
    /// Add, edit or remove a classic Word comment over a guarded range.
    PatchComment {
        paragraph: usize,
        from: String,
        start: usize,
        end: usize,
        id: Option<i32>,
        author: Option<String>,
        expected_text: Option<String>,
        #[serde(deserialize_with = "Option::deserialize")]
        text: Option<String>,
    },
    /// Insert, retarget or remove a hyperlink after text and formatting.
    PatchLink {
        paragraph: usize,
        from: String,
        start: usize,
        end: usize,
        url: Option<String>,
        expected_url: Option<String>,
    },
    /// Apply direct formatting to the original XML after guarded text edits.
    PatchFormat {
        paragraph: usize,
        from: String,
        #[serde(default)]
        spans: Vec<FormatSpan>,
        format: Option<ParagraphFormat>,
        style: Option<String>,
        page_break: Option<bool>,
    },
    /// Replace one equation at its original index, guarded by its projected MathML.
    PatchEquation {
        paragraph: usize,
        index: usize,
        from_mathml: String,
        latex: String,
    },
    /// Move an embedded inline picture to a Unicode offset in the edited text.
    PatchPictureMove {
        paragraph: usize,
        offset: usize,
        from_width_px: f64,
        from_height_px: f64,
        to_paragraph: usize,
        to_offset: usize,
    },
    /// Resize one existing inline image. Offset and dimensions refer to the original paragraph.
    PatchPictureSize {
        paragraph: usize,
        offset: usize,
        from_width_px: f64,
        from_height_px: f64,
        width_px: f64,
        height_px: f64,
    },
    /// Apply direct table formatting to the original package, including Strict.
    PatchTableStyle {
        table: usize,
        style: TableStyle,
    },
    /// Patch selected table, row and cell properties without rebuilding the table.
    PatchTableProperties {
        table: usize,
        properties: Box<TableProperties>,
    },
    PatchCellFormat {
        table: usize,
        row: usize,
        column: usize,
        from: String,
        #[serde(default)]
        spans: Vec<FormatSpan>,
        format: Option<ParagraphFormat>,
        style: Option<String>,
        page_break: Option<bool>,
    },
    /// Guarded replacement in the original XML, indexed like the paragraphs query.
    PatchText {
        paragraph: usize,
        from: String,
        text: String,
        /// Optional before/after pairs for independently formatted text spans.
        fragments: Option<Vec<(String, String)>>,
    },
    /// Guarded replacement in a single-paragraph table cell.
    PatchCell {
        table: usize,
        row: usize,
        column: usize,
        from: String,
        text: String,
    },
    Paragraph {
        text: String,
        style: Option<String>,
        align: Option<Align>,
        #[serde(default)]
        font: Font,
        #[serde(default)]
        new_page: bool,
    },
    Insert {
        before: usize,
        text: String,
    },
    Delete {
        paragraph: usize,
    },
    ParagraphStyle {
        paragraph: usize,
        style: Option<String>,
        align: Option<Align>,
        line_spacing: Option<f64>,
    },
    Equation {
        paragraph: usize,
        latex: String,
        replace: Option<usize>,
    },
    AppendRun {
        paragraph: usize,
        text: String,
        #[serde(default)]
        font: Font,
    },
    /// Half-open range of Unicode scalar offsets in a direct, text-only run.
    Splice {
        paragraph: usize,
        run: usize,
        start: usize,
        end: usize,
        text: String,
    },
    /// Replacement with an optional match-count guard, scoped to one paragraph.
    ReplaceIn {
        paragraph: usize,
        find: String,
        with: String,
        expected: Option<usize>,
    },
    FormatRun {
        paragraph: usize,
        run: usize,
        font: Font,
    },
    SplitRun {
        paragraph: usize,
        run: usize,
        offset: usize,
    },
    Replace {
        find: String,
        with: String,
    },
    ListItem {
        text: String,
        #[serde(default)]
        numbered: bool,
        #[serde(default)]
        level: u32,
    },
    Table {
        rows: Vec<Vec<String>>,
        style: Option<String>,
    },
    SetCell {
        table: usize,
        row: usize,
        column: usize,
        text: String,
    },
    Merge {
        table: usize,
        from: (usize, usize),
        to: (usize, usize),
    },
    Header {
        text: String,
    },
    Footer {
        text: String,
    },
    Comment {
        anchor: String,
        author: String,
        text: String,
        #[serde(default)]
        occurrence: usize,
    },
    Resolve {
        id: i32,
        resolved: bool,
    },
    Revisions {
        accept: bool,
    },
    Paste {
        range: clipboard::Selection,
        content: clipboard::Content,
        mode: Option<clipboard::Mode>,
    },
    FormatRange {
        range: clipboard::Selection,
        font: Font,
    },
    ClearFormat {
        range: clipboard::Selection,
    },
    PageSetup {
        setup: pages::Setup,
    },
    PageBreak {
        paragraph: usize,
        enabled: bool,
    },
    NewPage {
        #[serde(default)]
        text: String,
    },
    PageNumbers {
        section: Option<usize>,
        align: Option<Align>,
        #[serde(default)]
        prefix: String,
        #[serde(default)]
        total: bool,
    },
    SectionBreak {
        paragraph: usize,
        #[serde(default)]
        continuous: bool,
    },
    ParagraphFormat {
        paragraph: usize,
        format: ParagraphFormat,
    },
    Page {
        width_mm: f64,
        height_mm: f64,
        margin_mm: f64,
    },
}

fn paragraph(doc: &mut Document, index: usize) -> Result<rdocx::Paragraph<'_>> {
    doc.paragraph_mut(index)
        .ok_or_else(|| invalid("unknown paragraph"))
}
fn direct(doc: &Document, index: usize) -> Result<usize> {
    doc.content_index_of_paragraph(index)
        .ok_or_else(|| invalid("expected direct body paragraph"))
}

fn decorate(
    p: &mut rdocx::Paragraph<'_>,
    style: &Option<String>,
    align: &Option<Align>,
    font: &Font,
    new_page: bool,
) -> Result<()> {
    if let Some(style) = style {
        p.set_style(style);
    }
    if let Some(a) = align {
        p.set_alignment(a.native());
    }
    if new_page {
        p.set_page_break_before(true);
    }
    if let Some(mut run) = p.run_mut(0) {
        font.apply(&mut run)?;
    }
    Ok(())
}

pub fn apply(doc: &mut Document, edits: &[Edit]) -> Result<Vec<Value>> {
    if edits.iter().any(is_patch) {
        return Err(invalid("Word patches require a package session"));
    }
    let mut results = Vec::with_capacity(edits.len());
    for edit in edits {
        let mut result = Value::Null;
        match edit {
            Edit::PatchPageSetup { .. }
            | Edit::PatchParagraphLayout { .. }
            | Edit::PatchStory { .. }
            | Edit::PatchText { .. }
            | Edit::PatchCell { .. }
            | Edit::PatchFormat { .. }
            | Edit::PatchCellFormat { .. }
            | Edit::PatchTableStyle { .. }
            | Edit::PatchTableProperties { .. }
            | Edit::PatchPictureSize { .. }
            | Edit::PatchPictureMove { .. }
            | Edit::PatchEquation { .. }
            | Edit::PatchLink { .. }
            | Edit::PatchComment { .. } => unreachable!(),
            Edit::Paragraph {
                text,
                style,
                align,
                font,
                new_page,
            } => {
                let mut p = doc.try_add_paragraph(text)?;
                decorate(&mut p, style, align, font, *new_page)?;
            }
            Edit::Insert { before, text } => {
                doc.try_insert_paragraph(direct(doc, *before)?, text)?;
            }
            Edit::Delete { paragraph } => {
                let slot = direct(doc, *paragraph)?;
                if !doc.remove_content(slot) {
                    return Err(invalid("cannot remove paragraph"));
                }
            }
            Edit::ParagraphStyle {
                paragraph: index,
                style,
                align,
                line_spacing,
            } => {
                let mut p = paragraph(doc, *index)?;
                if let Some(s) = style {
                    p.set_style(s);
                }
                if let Some(a) = align {
                    p.set_alignment(a.native());
                }
                if let Some(n) = line_spacing {
                    if !(0.1..=100.0).contains(n) {
                        return Err(invalid("invalid line spacing"));
                    }
                    p.set_line_spacing_multiple(*n);
                }
            }
            Edit::Equation {
                paragraph: index,
                latex,
                replace,
            } => equations::write(&mut paragraph(doc, *index)?, latex, *replace)?,
            Edit::AppendRun {
                paragraph: index,
                text,
                font,
            } => font.apply(&mut paragraph(doc, *index)?.add_run(text))?,
            Edit::Splice {
                paragraph: index,
                run,
                start,
                end,
                text,
            } => {
                if start > end || text.contains(['\n', '\r', '\t']) {
                    return Err(invalid("expected ordered offsets and inline text"));
                }
                let mut p = paragraph(doc, *index)?;
                let original = p.run(*run).ok_or_else(|| invalid("unknown run"))?;
                if !original
                    .items()
                    .all(|item| matches!(item, rdocx::RunItemRef::Text(_)))
                {
                    return Err(invalid("selection includes a non-text item"));
                }
                let mut current = original.text();
                let boundary = |index: usize| {
                    current
                        .char_indices()
                        .map(|(i, _)| i)
                        .chain(std::iter::once(current.len()))
                        .nth(index)
                        .ok_or_else(|| invalid("offset is outside the run"))
                };
                let range = boundary(*start)?..boundary(*end)?;
                current.replace_range(range, text);
                p.run_mut(*run)
                    .ok_or_else(|| invalid("expected direct paragraph run"))?
                    .set_text(&current);
                result = json!(start + text.chars().count());
            }
            Edit::ReplaceIn {
                paragraph,
                find,
                with,
                expected,
            } => {
                if find.is_empty() {
                    return Err(invalid("empty search text"));
                }
                let location = doc
                    .paragraph_story_location(*paragraph)?
                    .ok_or_else(|| invalid("unknown paragraph"))?;
                let count = doc
                    .try_replace_text_at(&location, find, with, *expected)?
                    .map_err(|_| crate::Error::Conflict)?;
                result = json!(count);
            }
            Edit::FormatRun {
                paragraph: index,
                run,
                font,
            } => {
                let mut p = paragraph(doc, *index)?;
                let mut run = p
                    .run_mut(*run)
                    .ok_or_else(|| invalid("expected direct paragraph run"))?;
                font.apply(&mut run)?;
            }
            Edit::SplitRun {
                paragraph: index,
                run,
                offset,
            } => {
                result = json!(paragraph(doc, *index)?.split_run(*run, *offset)?);
            }
            Edit::Replace { find, with } => {
                if find.is_empty() {
                    return Err(invalid("empty search text"));
                }
                result = json!(doc.try_replace_text(find, with)?);
            }
            Edit::ListItem {
                text,
                numbered,
                level,
            } => {
                if *numbered {
                    doc.try_add_numbered_list_item(text, *level)?;
                } else {
                    doc.try_add_bullet_list_item(text, *level)?;
                }
            }
            Edit::Table { rows, style } => {
                let n = rows.first().map_or(0, Vec::len);
                if n == 0
                    || n > 63
                    || rows.len().saturating_mul(n) > 100_000
                    || rows.iter().any(|r| r.len() != n)
                {
                    return Err(invalid("invalid Word table dimensions"));
                }
                let mut table = doc.try_add_table(rows.len(), n)?;
                if let Some(style) = style {
                    table.set_style(style);
                }
                for (i, row) in rows.iter().enumerate() {
                    for (j, text) in row.iter().enumerate() {
                        table
                            .cell(i, j)
                            .ok_or_else(|| invalid("missing table cell"))?
                            .try_set_text(text)?;
                    }
                }
            }
            Edit::SetCell {
                table,
                row,
                column,
                text,
            } => doc.try_set_cell_text(*table, *row, *column, text)?,
            Edit::Merge { table, from, to } => {
                doc.table_mut(*table)
                    .ok_or_else(|| invalid("unknown table"))?
                    .merge_cells(*from, *to)?;
            }
            Edit::Header { text } => doc.try_set_header(text)?,
            Edit::Footer { text } => doc.try_set_footer(text)?,
            Edit::Comment {
                anchor,
                author,
                text,
                occurrence,
            } => {
                result = json!(doc.add_comment_on_text(
                    anchor,
                    *occurrence,
                    author,
                    None,
                    text,
                    None
                )?);
            }
            Edit::Resolve { id, resolved } => {
                result = json!(doc.resolve_comment(*id, *resolved)?);
            }
            Edit::Revisions { accept } => {
                result = json!(if *accept {
                    doc.accept_all()?
                } else {
                    doc.reject_all()?
                });
            }
            Edit::Paste {
                range,
                content,
                mode,
            } => result = clipboard::paste(doc, *range, content, *mode)?,
            Edit::FormatRange { range, font } => clipboard::format(doc, *range, Some(font))?,
            Edit::ClearFormat { range } => clipboard::format(doc, *range, None)?,
            Edit::PageSetup { setup } => setup.apply(doc)?,
            Edit::PageBreak {
                paragraph: index,
                enabled,
            } => paragraph(doc, *index)?.set_page_break_before(*enabled),
            Edit::NewPage { text } => doc.try_add_paragraph(text)?.set_page_break_before(true),
            Edit::SectionBreak {
                paragraph: index,
                continuous,
            } => paragraph(doc, *index)?.set_section_break(if *continuous {
                rdocx::SectionBreak::Continuous
            } else {
                rdocx::SectionBreak::NextPage
            }),
            Edit::PageNumbers {
                section,
                align,
                prefix,
                total,
            } => pages::numbers(doc, *section, align, prefix, *total)?,
            Edit::ParagraphFormat {
                paragraph: index,
                format,
            } => format.apply(&mut paragraph(doc, *index)?)?,
            Edit::Page {
                width_mm,
                height_mm,
                margin_mm,
            } => {
                if ![width_mm, height_mm]
                    .iter()
                    .all(|&&n| (10.0..=558.8).contains(&n))
                    || !(0.0..width_mm.min(*height_mm) / 2.).contains(margin_mm)
                {
                    return Err(invalid("invalid paper size or margins"));
                }
                let mm = |v: f64| Length::inches(v / 25.4);
                doc.set_page_size(mm(*width_mm), mm(*height_mm));
                let m = mm(*margin_mm);
                doc.set_margins(m, m, m, m);
            }
        }
        results.push(result);
    }
    Ok(results)
}

// The model writer can emit literal tabs and line feeds inside w:t.
// Word advances to a tab stop only for w:tab. Limit normalization to text
// supplied in this batch, leaving unrelated runs and field codes unchanged.
pub(crate) fn controls(data: &[u8], edits: &[Edit]) -> Result<Option<Vec<u8>>> {
    use std::{
        collections::{HashMap, HashSet},
        io::Cursor,
    };
    let mut changed = HashSet::new();
    let mut include = |text: &String| {
        if text.contains(['\t', '\n']) {
            changed.insert(text.clone());
        }
    };
    for edit in edits {
        match edit {
            Edit::Paragraph { text, .. }
            | Edit::ListItem { text, .. }
            | Edit::AppendRun { text, .. }
            | Edit::SetCell { text, .. }
            | Edit::Insert { text, .. }
            | Edit::NewPage { text } => include(text),
            Edit::Table { rows, .. } => rows.iter().flatten().for_each(&mut include),
            _ => (),
        }
    }
    if changed.is_empty() {
        return Ok(None);
    }
    const PART: &str = "word/document.xml";
    let mut zip = zip::ZipArchive::new(Cursor::new(data))?;
    let xml = package::xml(&mut zip, PART, 32 << 20)?;
    let dom = roxmltree::Document::parse(&xml)?;
    let ns = namespaces::WORD.1;
    let mut pos = 0;
    let mut result = String::new();
    for node in dom.descendants().filter(|n| n.has_tag_name((ns, "t"))) {
        let text = node.text().unwrap_or_default();
        if !changed.contains(text)
            || node.children().count() != 1
            || node.attributes().any(|a| a.name() != "space")
            || !node.parent().is_some_and(|p| {
                p.has_tag_name((ns, "r")) && p.lookup_namespace_uri(Some("w")) == Some(ns)
            })
        {
            continue;
        }
        result.push_str(&xml[pos..node.range().start]);
        let mut start = 0;
        for (i, c) in text
            .match_indices(['\t', '\n'])
            .chain(std::iter::once((text.len(), "")))
        {
            if i > start {
                result.push_str(r#"<w:t xml:space="preserve">"#);
                result.push_str(&quick_xml::escape::escape(&text[start..i]));
                result.push_str("</w:t>");
            }
            result.push_str(match c {
                "\t" => "<w:tab/>",
                "\n" => "<w:br/>",
                _ => "",
            });
            if result.len() > 32 << 20 {
                return Err(invalid("Word text expansion exceeds the XML limit"));
            }
            start = i + c.len();
        }
        pos = node.range().end;
    }
    if pos == 0 {
        return Ok(None);
    }
    result.push_str(&xml[pos..]);
    if result.len() > 32 << 20 {
        return Err(invalid("Word text expansion exceeds the XML limit"));
    }
    package::patch(data, HashMap::from([(PART.into(), result)])).map(Some)
}

pub fn paragraphs(doc: &Document, start: usize, count: usize) -> Result<Value> {
    if count > 10_000 {
        return Err(invalid("paragraph window too large"));
    }
    let mut items = Vec::new();
    for (i, p) in doc
        .paragraphs()
        .into_iter()
        .enumerate()
        .skip(start)
        .take(count)
    {
        let runs:Vec<_>=p.runs().map(|r|json!({
            "text":r.text(),"bold":r.is_bold(),"italic":r.is_italic(),"underline":r.is_underline(),
            "strike":r.is_strike(),"family":r.font_name(),"points":r.size(),"color":r.color(),"highlight":r.highlight_color(),"script":r.vert_align(),"all_caps":r.all_caps_value(),"small_caps":r.small_caps_value()
        })).collect();
        items.push(
            json!({"index":i,"text":p.text(),"style":p.style_id(),"runs":runs,"equations":equations::read(&p),"format":ParagraphFormat::read(&p),"page_break_before":p.is_page_break_before(),
            "alignment":p.alignment().map(|a|format!("{a:?}").to_lowercase())}),
        );
    }
    Ok(Value::Array(items))
}

pub fn table(doc: &Document, index: usize) -> Result<Value> {
    let t = doc.table(index).ok_or_else(|| invalid("unknown table"))?;
    if t.row_count().saturating_mul(t.column_count()) > 100_000 {
        return Err(invalid("table too large"));
    }
    let rows: Vec<_> = (0..t.row_count())
        .map(|r| {
            (0..t.column_count())
                .map(|c| t.cell(r, c).map(|cell| cell.text()))
                .collect::<Vec<_>>()
        })
        .collect();
    Ok(json!(rows))
}

/// Appending standalone paragraphs can preserve even older producer namespaces
/// that the high-level model is unable to serialize. Keep the final sectPr
/// last, and never remap any prefix of the surrounding document.
pub(crate) fn append(bytes: &[u8], strict: bool, edits: &[Edit]) -> Result<Option<Vec<u8>>> {
    use std::{collections::HashMap, io::Cursor};
    const PART: &str = "word/document.xml";
    let ns = if strict {
        namespaces::WORD.0
    } else {
        namespaces::WORD.1
    };
    let mut zip = zip::ZipArchive::new(Cursor::new(bytes))?;
    if zip.index_for_name(PART).is_none() || zip.by_name(PART)?.size() > 16 << 20 {
        return Ok(None);
    }
    let mut xml = crate::package::xml(&mut zip, PART, 16 << 20)?;
    let dom = roxmltree::Document::parse(&xml)?;
    let Some(body) = dom
        .root_element()
        .children()
        .find(|n| n.has_tag_name((ns, "body")))
    else {
        return Ok(None);
    };
    let Some(at) = body
        .children()
        .find(|n| n.has_tag_name((ns, "sectPr")))
        .map(|section| section.range().start)
        .or_else(|| {
            xml[body.range()]
                .rfind("</")
                .map(|offset| body.range().start + offset)
        })
    else {
        return Ok(None);
    };
    if body.lookup_namespace_uri(Some("w")) != Some(ns) {
        return Ok(None);
    }
    let mut writer = quick_xml::Writer::new(Vec::new());
    for edit in edits {
        let Edit::Paragraph {
            text,
            style,
            align,
            font,
            new_page,
        } = edit
        else {
            return Ok(None);
        };
        if strict
            && (style.is_some()
                || align.is_some()
                || *new_page
                || *font != Font::default()
                || text.contains(['\n', '\t', '\r']))
        {
            return Err(invalid("Strict Word append requires plain paragraphs"));
        }
        let mut item = Document::detached_text_paragraph(text);
        if text.contains(['\t', '\n']) {
            item.runs = vec![clipboard::text_run(text)];
        }
        decorate(
            &mut rdocx::Paragraph::detached(&mut item),
            style,
            align,
            font,
            *new_page,
        )?;
        item.to_xml(&mut writer)
            .map_err(|e| invalid(e.to_string()))?;
    }
    let added =
        String::from_utf8(writer.into_inner()).map_err(|_| invalid("invalid paragraph text"))?;
    xml.insert_str(at, &added);
    roxmltree::Document::parse(&xml)?;
    Ok(Some(crate::package::patch(
        bytes,
        HashMap::from([(PART.into(), xml)]),
    )?))
}
