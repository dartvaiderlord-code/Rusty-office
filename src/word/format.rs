use super::*;

#[derive(Clone, Copy, Debug, Deserialize, serde::Serialize, PartialEq)]
#[serde(rename_all = "lowercase")]
pub enum Script {
    Baseline,
    Subscript,
    Superscript,
}

#[derive(Clone, Debug, Default, Deserialize, serde::Serialize)]
#[serde(default, deny_unknown_fields)]
pub struct ParagraphFormat {
    pub align: Option<Align>,
    pub before_pt: Option<f64>,
    pub after_pt: Option<f64>,
    pub left_pt: Option<f64>,
    pub right_pt: Option<f64>,
    pub first_line_pt: Option<f64>,
    pub line_spacing: Option<f64>,
    pub keep_next: Option<bool>,
    pub keep_together: Option<bool>,
    pub widow_control: Option<bool>,
}
impl ParagraphFormat {
    pub(super) fn apply(&self, p: &mut rdocx::Paragraph<'_>) -> Result<()> {
        if [self.before_pt, self.after_pt]
            .into_iter()
            .flatten()
            .any(|v| !(0.0..=1584.).contains(&v))
            || [self.left_pt, self.right_pt, self.first_line_pt]
                .into_iter()
                .flatten()
                .any(|v| !(-1584.0..=1584.).contains(&v))
        {
            return Err(invalid("invalid paragraph spacing or indent"));
        }
        if let Some(a) = &self.align {
            p.set_alignment(a.native());
        }
        if let Some(n) = self.line_spacing {
            if !(0.1..=100.0).contains(&n) {
                return Err(invalid("invalid line spacing"));
            }
            p.set_line_spacing_multiple(n);
        }
        if let Some(n) = self.before_pt {
            p.set_space_before_auto(false);
            p.set_space_before(Length::pt(n));
        }
        if let Some(n) = self.after_pt {
            p.set_space_after_auto(false);
            p.set_space_after(Length::pt(n));
        }
        if let Some(n) = self.left_pt {
            p.set_indent_left(Length::pt(n));
        }
        if let Some(n) = self.right_pt {
            p.set_indent_right(Length::pt(n));
        }
        if let Some(n) = self.first_line_pt {
            p.set_signed_first_line_indent_value(Some(Length::pt(n)));
        }
        if let Some(v) = self.keep_next {
            p.set_keep_with_next(v);
        }
        if let Some(v) = self.keep_together {
            p.set_keep_together(v);
        }
        if let Some(v) = self.widow_control {
            p.set_widow_control(v);
        }
        Ok(())
    }
    pub(super) fn read(p: &rdocx::ParagraphRef<'_>) -> Self {
        Self {
            align: p.alignment().and_then(|a| match a {
                Alignment::Left => Some(Align::Left),
                Alignment::Center => Some(Align::Center),
                Alignment::Right => Some(Align::Right),
                Alignment::Justify => Some(Align::Justify),
                #[allow(unreachable_patterns)]
                _ => None,
            }),
            line_spacing: p.line_spacing_multiple(),
            left_pt: p.indent_left().map(Length::to_pt),
            right_pt: p.indent_right().map(Length::to_pt),
            first_line_pt: p
                .hanging_indent()
                .map(|n| -n.to_pt())
                .or_else(|| p.first_line_indent().map(Length::to_pt)),
            before_pt: p.space_before().map(Length::to_pt),
            after_pt: p.space_after().map(Length::to_pt),
            keep_next: p.keep_with_next_value(),
            keep_together: p.keep_together_value(),
            widow_control: p.widow_control_value(),
        }
    }
}

impl Font {
    pub(super) fn read(r: &rdocx::RunRef<'_>) -> Self {
        Self {
            bold: r.bold_value(),
            italic: r.italic_value(),
            underline: r.underline_code_value().map(|v| v != 0),
            strike: r.strike_value(),
            family: r.font_name().map(str::to_owned),
            points: r.size(),
            color: r
                .color()
                .filter(|s| s.len() == 6 && s.bytes().all(|c| c.is_ascii_hexdigit()))
                .map(str::to_owned),
            highlight: r.highlight_color().map(str::to_owned),
            script: match r.vert_align() {
                Some("superscript") => Some(Script::Superscript),
                Some("subscript") => Some(Script::Subscript),
                Some("baseline") => Some(Script::Baseline),
                _ => None,
            },
            all_caps: r.all_caps_value(),
            small_caps: r.small_caps_value(),
        }
    }
}
