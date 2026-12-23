//! Portable text selections. Only typed text and formatting cross the clipboard
//! boundary. Relationship IDs, fields and raw XML stay in their source document.
use super::*;
use rdocx_oxml::text::{BreakType, CT_P, CT_R, CT_Text, RunContent};
use serde::Serialize;

const LIMIT: usize = 4096;
const MAX_TEXT: usize = 4 * 1024 * 1024;

#[derive(Clone, Copy, Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Selection {
    pub paragraph: usize,
    pub start: usize,
    pub end_paragraph: Option<usize>,
    pub end: usize,
}

#[derive(Debug, Clone, Copy, Deserialize, PartialEq)]
#[serde(rename_all = "snake_case")]
pub enum Mode {
    Source,
    Plain,
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Span {
    pub text: String,
    #[serde(default)]
    pub font: Font,
}
#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Block {
    pub runs: Vec<Span>,
    pub format: Option<ParagraphFormat>,
}
#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Clip {
    pub paragraphs: Vec<Block>,
}

#[derive(Debug, Deserialize)]
#[serde(untagged)]
pub enum Content {
    Text(String),
    Rich(Clip),
}

struct Line {
    p: CT_P,
    before: Vec<CT_R>,
    after: Vec<CT_R>,
    len: usize,
}
struct Selected {
    slot: usize,
    lines: Vec<Line>,
}

pub(super) fn text_run(text: &str) -> CT_R {
    let mut r = CT_R::new("");
    r.content.clear();
    let mut start = 0;
    for (i, c) in text.match_indices(['\t', '\n']) {
        if start < i {
            r.content
                .push(RunContent::Text(CT_Text::new(&text[start..i])));
        }
        r.content.push(if c == "\t" {
            RunContent::Tab
        } else {
            RunContent::Break(BreakType::Line)
        });
        start = i + 1;
    }
    if start < text.len() {
        r.content
            .push(RunContent::Text(CT_Text::new(&text[start..])));
    }
    r
}

// Split once per boundary using Unicode scalar positions, retaining all run
// properties on both halves. Never split fields, drawings or revision markers.
fn split(runs: &mut Vec<CT_R>, at: usize) -> Result<Vec<CT_R>> {
    let mut rem = at;
    for i in 0..runs.len() {
        if rem == 0 {
            return Ok(runs.split_off(i));
        }
        let text = runs[i].text();
        if let Some((pos, _)) = text.char_indices().nth(rem) {
            let mut tail = runs.split_off(i);
            let mut left = tail[0].clone();
            left.content = text_run(&text[..pos]).content;
            tail[0].content = text_run(&text[pos..]).content;
            runs.push(left);
            return Ok(tail);
        }
        rem -= text.chars().count();
    }
    if rem != 0 {
        return Err(invalid("offset outside paragraph"));
    }
    Ok(Vec::new())
}

fn selected(doc: &Document, range: Selection) -> Result<Selected> {
    let end = range.end_paragraph.unwrap_or(range.paragraph);
    if end < range.paragraph
        || end - range.paragraph >= LIMIT
        || (end == range.paragraph && range.start > range.end)
    {
        return Err(invalid("invalid or oversized selection"));
    }
    let slot = direct(doc, range.paragraph)?;
    if direct(doc, end)? - slot != end - range.paragraph {
        return Err(invalid("selection crosses a non-paragraph block"));
    }
    let mut lines = Vec::new();
    let mut size = 0;
    for index in range.paragraph..=end {
        let xml = doc
            .direct_body_paragraph_xml(slot + (index - range.paragraph))?
            .ok_or_else(|| invalid("expected direct paragraph"))?;
        size += xml.len();
        if size > 16 << 20 {
            return Err(invalid("selection exceeds 16 MiB of XML"));
        }
        let mut p = CT_P::from_xml_fragment(&xml).map_err(|e| invalid(e.to_string()))?;
        if !p.hyperlinks.is_empty()
            || !p.comment_ranges.is_empty()
            || !p.bookmark_markers.is_empty()
            || !p.content_controls.is_empty()
            || !p.revisions.is_empty()
            || !p.equations.is_empty()
            || !p.rubies.is_empty()
            || p.properties.as_ref().is_some_and(|p| p.sect_pr.is_some())
            || p.extra_xml
                .iter()
                .any(|(i, x)| !CT_P::raw_is_root_attributes(*i, x))
            || p.runs.iter().any(|r| {
                !r.alt_drawings.is_empty()
                    || r.extra_xml_positions
                        .iter()
                        .any(|i| !CT_R::raw_child_is_root_attributes(*i))
                    || r.content.iter().any(|i| {
                        !matches!(
                            i,
                            RunContent::Text(_)
                                | RunContent::Tab
                                | RunContent::Break(BreakType::Line)
                        )
                    })
            })
        {
            return Err(invalid(
                "selection requires ordinary paragraphs without fields, ranges or objects",
            ));
        }
        let len = p.runs.iter().map(|r| r.text().chars().count()).sum();
        let after = if index == end {
            split(&mut p.runs, range.end)?
        } else {
            vec![]
        };
        let before = if index == range.paragraph {
            let part = split(&mut p.runs, range.start)?;
            std::mem::replace(&mut p.runs, part)
        } else {
            vec![]
        };
        lines.push(Line {
            p,
            before,
            after,
            len,
        });
    }
    Ok(Selected { slot, lines })
}

pub fn copy(doc: &Document, range: Selection) -> Result<Clip> {
    let mut paragraphs = Vec::new();
    for (i, mut line) in selected(doc, range)?.lines.into_iter().enumerate() {
        let format = doc
            .paragraph(range.paragraph + i)
            .map(|p| ParagraphFormat::read(&p));
        let p = rdocx::Paragraph::detached(&mut line.p);
        let runs = p
            .runs()
            .map(|r| Span {
                text: r.text(),
                font: Font::read(&r),
            })
            .collect();
        paragraphs.push(Block { runs, format });
    }
    Ok(Clip { paragraphs })
}

// Replace the contiguous body span once, regardless of the number of pasted
// paragraphs. Reopen before returning to the enclosing Session transaction.
fn replace(doc: &mut Document, slot: usize, count: usize, blocks: Vec<CT_P>) -> Result<()> {
    use std::{collections::HashMap, io::Cursor};
    const PART: &str = "word/document.xml";
    let bytes = doc.to_bytes()?;
    let mut zip = zip::ZipArchive::new(Cursor::new(&bytes[..]))?;
    let mut xml = package::xml(&mut zip, PART, 32 << 20)?;
    let dom = roxmltree::Document::parse(&xml)?;
    let w = namespaces::WORD.1;
    let body = dom
        .root_element()
        .children()
        .find(|n| n.has_tag_name((w, "body")) && n.lookup_namespace_uri(Some("w")) == Some(w))
        .ok_or_else(|| invalid("unsupported Word body"))?;
    let targets: Vec<_> = body
        .children()
        .filter(|n| n.is_element())
        .skip(slot)
        .take(count)
        .collect();
    if targets.len() != count || targets.iter().any(|p| !p.has_tag_name((w, "p"))) {
        return Err(invalid("paragraph locations changed during serialization"));
    }
    let mut writer = quick_xml::Writer::new(Vec::new());
    for block in blocks {
        block
            .to_xml(&mut writer)
            .map_err(|e| invalid(e.to_string()))?;
        if writer.get_ref().len() > 32 << 20 {
            return Err(invalid("clipboard produces too much XML"));
        }
    }
    let replacement =
        String::from_utf8(writer.into_inner()).map_err(|_| invalid("invalid text"))?;
    let span = targets[0].range().start..targets[count - 1].range().end;
    xml.replace_range(span, &replacement);
    roxmltree::Document::parse(&xml)?;
    let data = package::patch(&bytes, HashMap::from([(PART.into(), xml)]))?;
    *doc = Document::from_bytes(&data)?;
    Ok(())
}

pub(super) fn format(doc: &mut Document, range: Selection, font: Option<&Font>) -> Result<()> {
    let selected = selected(doc, range)?;
    let count = selected.lines.len();
    let mut blocks = Vec::new();
    let mut changed = false;
    for mut line in selected.lines {
        for r in &mut line.p.runs {
            changed = true;
            if let Some(font) = font {
                apply_font(r, font)?;
            } else {
                r.properties = None;
            }
        }
        line.before.append(&mut line.p.runs);
        line.before.append(&mut line.after);
        line.p.runs = line.before;
        blocks.push(line.p);
    }
    if !changed {
        return Err(invalid("select some text to format"));
    }
    replace(doc, selected.slot, count, blocks)
}

fn apply_font(r: &mut CT_R, font: &Font) -> Result<()> {
    let mut item = CT_P::new();
    item.runs.push(std::mem::replace(r, CT_R::new("")));
    let mut p = rdocx::Paragraph::detached(&mut item);
    font.apply(&mut p.run_mut(0).ok_or_else(|| invalid("missing text run"))?)?;
    *r = item.runs.remove(0);
    Ok(())
}

pub(super) fn paste(
    doc: &mut Document,
    range: Selection,
    content: &Content,
    mode: Option<Mode>,
) -> Result<Value> {
    let plain;
    let (clip, default) = match content {
        Content::Rich(clip) => (clip, Mode::Source),
        Content::Text(s) => {
            if s.len() > MAX_TEXT {
                return Err(invalid("paste exceeds 4 MiB"));
            }
            let normalized = s.replace("\r\n", "\n").replace('\r', "\n");
            let paragraphs = normalized
                .split('\n')
                .take(LIMIT + 1)
                .map(|s| Block {
                    runs: vec![Span {
                        text: s.to_owned(),
                        font: Font::default(),
                    }],
                    format: None,
                })
                .collect();
            plain = Clip { paragraphs };
            (&plain, Mode::Plain)
        }
    };
    let source = mode.unwrap_or(default) == Mode::Source;
    let n = clip.paragraphs.len();
    if n == 0 || n > LIMIT || clip.paragraphs.iter().map(|p| p.runs.len()).sum::<usize>() > 65536 {
        return Err(invalid("invalid clipboard dimensions"));
    }
    if doc.paragraph_count() == 0
        && doc.body_content().next().is_none()
        && range.paragraph == 0
        && range.start == 0
        && range.end == 0
        && range.end_paragraph.unwrap_or(0) == 0
    {
        doc.try_add_paragraph("")?;
    }
    let mut selected = selected(doc, range)?;
    let count = selected.lines.len();
    let mut first = selected.lines.remove(0);
    let mut last = selected.lines.pop();
    let suffix = last.as_mut().map_or_else(
        || std::mem::take(&mut first.after),
        |l| std::mem::take(&mut l.after),
    );
    let end_len = last.as_ref().map_or(first.len, |l| l.len);
    let full = range.start == 0 && range.end == end_len;
    let inherited = first
        .p
        .runs
        .first()
        .or_else(|| first.before.last())
        .or_else(|| suffix.first())
        .and_then(|r| r.properties.clone());
    // Bound replication of a destination with unusually large properties
    // before allocating thousands of copies of its original formatting.
    if n > 1 || !source {
        let mut sample = CT_P::new();
        sample.properties = first.p.properties.clone();
        let mut writer = quick_xml::Writer::new(Vec::new());
        sample
            .to_xml(&mut writer)
            .map_err(|e| invalid(e.to_string()))?;
        let paragraph_size = writer.get_ref().len();
        let mut projected = paragraph_size.saturating_mul(n);
        if !source {
            sample.add_run("x").properties = inherited.clone();
            let mut writer = quick_xml::Writer::new(Vec::new());
            sample
                .to_xml(&mut writer)
                .map_err(|e| invalid(e.to_string()))?;
            let run_size = writer.get_ref().len().saturating_sub(paragraph_size);
            projected = projected.saturating_add(
                run_size.saturating_mul(clip.paragraphs.iter().map(|b| b.runs.len()).sum()),
            );
        }
        if projected > 32 << 20 {
            return Err(invalid("inherited clipboard formatting exceeds 32 MiB"));
        }
    }
    first.p.runs = first.before;
    let mut blocks = Vec::with_capacity(n);
    let mut offset = range.start;
    let mut bytes = 0;
    for (i, block) in clip.paragraphs.iter().enumerate() {
        let mut p = if i == 0 {
            std::mem::replace(&mut first.p, CT_P::new())
        } else if i == n - 1
            && let Some(l) = last.take()
        {
            CT_P {
                runs: vec![],
                ..l.p
            }
        } else {
            CT_P::new()
        };
        if i > 0 {
            offset = 0;
            if p.properties.is_none()
                && (!source || block.format.is_none() || i == n - 1 && !suffix.is_empty())
            {
                let origin: &CT_P = &blocks[0];
                p.properties = origin.properties.clone();
                if let Some(pr) = p.properties.as_mut() {
                    pr.page_break_before = None;
                }
            }
        }
        if source
            && (full || i > 0 && (i + 1 < n || suffix.is_empty()))
            && let Some(format) = &block.format
        {
            format.apply(&mut rdocx::Paragraph::detached(&mut p))?;
        }
        for span in &block.runs {
            bytes += span.text.len();
            if bytes > MAX_TEXT
                || span.text.chars().any(|c| {
                    matches!(c, '\u{fffe}' | '\u{ffff}') || c < ' ' && !matches!(c, '\t' | '\n')
                })
            {
                return Err(invalid("invalid or oversized clipboard text"));
            }
            if span.text.is_empty() {
                continue;
            }
            offset += span.text.chars().count();
            let mut run = text_run(&span.text);
            if source {
                apply_font(&mut run, &span.font)?;
            } else {
                run.properties = inherited.clone();
            }
            p.runs.push(run);
        }
        blocks.push(p);
    }
    blocks[n - 1].runs.extend(suffix);
    replace(doc, selected.slot, count, blocks)?;
    Ok(json!({"paragraph":range.paragraph+n-1,"offset":offset}))
}
