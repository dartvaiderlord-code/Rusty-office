use super::*;
use crate::paper::{Margins, Orientation, Paper};
use rdocx_oxml::{
    shared::ST_PageOrientation,
    text::{CT_P, Field, RunContent},
};

fn mm(n: f64) -> Length {
    Length::inches(n / 25.4)
}
fn to_mm(n: Length) -> f64 {
    (n.to_pt() * 25.4 / 72. * 100.).round() / 100.
}

/// Physical paper in portrait order. Orientation is applied separately.
#[derive(Clone, Copy, Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct CustomSize {
    pub width: f64,
    pub height: f64,
}

#[derive(Debug, Default, Deserialize)]
#[serde(default, deny_unknown_fields)]
pub struct Setup {
    pub section: Option<usize>,
    pub paper: Option<Paper>,
    pub custom_mm: Option<CustomSize>,
    pub orientation: Option<Orientation>,
    pub margins_mm: Option<Margins>,
    pub start_number: Option<u32>,
    pub different_first_page: Option<bool>,
    pub columns: Option<u32>,
    pub column_gap_mm: Option<f64>,
    pub column_separator: Option<bool>,
}
impl Setup {
    pub(super) fn paper_size(&self) -> Result<Option<CustomSize>> {
        match (self.paper, self.custom_mm) {
            (Some(_), Some(_)) => Err(invalid("choose either paper or custom_mm")),
            (Some(paper), None) => {
                let (width, height, _) = paper.dimensions();
                Ok(Some(CustomSize { width, height }))
            }
            (None, Some(size)) => {
                if !(10.0..=558.8).contains(&size.width)
                    || !(size.width..=558.8).contains(&size.height)
                {
                    return Err(invalid("expected 10 <= width <= height <= 558.8 mm"));
                }
                Ok(Some(size))
            }
            (None, None) => Ok(None),
        }
    }

    pub(super) fn apply(&self, doc: &mut Document) -> Result<()> {
        let paper = self.paper_size()?;
        let index = self
            .section
            .unwrap_or_else(|| doc.section_count().saturating_sub(1));
        let mut section = doc
            .section_mut(index)
            .ok_or_else(|| invalid("unknown section"))?;
        let orientation = match self.orientation {
            Some(Orientation::Portrait) => ST_PageOrientation::Portrait,
            Some(Orientation::Landscape) => ST_PageOrientation::Landscape,
            None => section
                .orientation()
                .unwrap_or(ST_PageOrientation::Portrait),
        };
        if let Some(size) = paper {
            section.set_page_size(mm(size.width), mm(size.height))?;
        }
        if self.orientation.is_some() || paper.is_some() {
            section.set_orientation(orientation);
        }
        let (w, h) = section.page_size().unwrap_or((mm(215.9), mm(279.4)));
        let margins = self
            .margins_mm
            .or_else(|| {
                section.margins().map(|(top, right, bottom, left)| Margins {
                    top: to_mm(top),
                    right: to_mm(right),
                    bottom: to_mm(bottom),
                    left: to_mm(left),
                })
            })
            .unwrap_or(Margins {
                top: 25.4,
                right: 25.4,
                bottom: 25.4,
                left: 25.4,
            });
        margins.validate(to_mm(w), to_mm(h))?;
        if self.margins_mm.is_some() {
            section.set_margins(
                mm(margins.top),
                mm(margins.right),
                mm(margins.bottom),
                mm(margins.left),
            )?;
        }
        if let Some(start) = self.start_number {
            section.set_page_number_start(start)?;
        }
        if let Some(first) = self.different_first_page {
            section.set_different_first_page(first);
        }
        if self.columns.is_some() || self.column_gap_mm.is_some() {
            let (current, gap) = section.columns().unwrap_or((1, mm(12.7)));
            let n = self.columns.unwrap_or(current);
            let gap = self.column_gap_mm.unwrap_or(to_mm(gap));
            if !(1..=45).contains(&n)
                || !(0.0..=558.8).contains(&gap)
                || to_mm(w) - margins.left - margins.right - gap * f64::from(n - 1) < f64::from(n)
            {
                return Err(invalid("invalid number or spacing of columns"));
            }
            section.set_columns(n, mm(gap))?;
        }
        if let Some(separator) = self.column_separator {
            section.set_column_separator(separator);
        }
        Ok(())
    }
}
pub fn inspect(doc: &Document) -> Value {
    Value::Array(doc.sections().enumerate().map(|(index,s)|json!({
        "section":index,"orientation":s.orientation().map(|o|o.to_str()),
        "width_mm":s.page_size().map(|(w,_)|to_mm(w)),"height_mm":s.page_size().map(|(_,h)|to_mm(h)),
        "margins_mm":s.margins().map(|(t,r,b,l)|Margins{top:to_mm(t),right:to_mm(r),bottom:to_mm(b),left:to_mm(l)}),
        "start_number":s.page_number_start(),"different_first_page":s.different_first_page(),
        "columns":s.columns().map(|(n,_)|n),"column_gap_mm":s.columns().map(|(_,g)|to_mm(g)),
        "column_separator":s.column_separator()
    })).collect())
}

// Construct fields from fixed instructions. Clipboard text cannot inject field codes.
pub(super) fn numbers(
    doc: &mut Document,
    index: Option<usize>,
    align: &Option<Align>,
    prefix: &str,
    total: bool,
) -> Result<()> {
    use rdocx::{ContentFragment, HdrFtrType, HeaderFooterKind};
    let index = index.unwrap_or_else(|| doc.section_count().saturating_sub(1));
    let exists = doc
        .section_story(index, HeaderFooterKind::Footer, HdrFtrType::Default)?
        .is_some_and(|s| !s.is_inherited());
    let story = doc.create_section_story(index, HeaderFooterKind::Footer, HdrFtrType::Default)?;
    let mut p = CT_P::new();
    if !prefix.is_empty() {
        p.add_run(prefix);
    }
    let add = |p: &mut CT_P, code: &str| {
        p.add_run("").content = vec![RunContent::Field(Field::new(code, "1"))];
    };
    add(&mut p, "PAGE");
    if total {
        p.add_run(" / ");
        add(&mut p, "NUMPAGES");
    }
    rdocx::Paragraph::detached(&mut p)
        .set_alignment(align.as_ref().map_or(Alignment::Center, Align::native));
    let items = doc.story_items(&story)?;
    let fragment = ContentFragment::paragraph(p)?;
    if !exists && items.len() == 1 {
        let location = items[0].location().clone();
        doc.replace_story_content(&location, fragment)?;
    } else {
        doc.insert_content(&rdocx::ContentLocation::end(story), fragment)?;
    }
    Ok(())
}
