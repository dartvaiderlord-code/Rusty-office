//! Constrain the editor to the round-trippable LaTeX subset. Equations are
//! real OfficeMath objects in the document, not pictures or field codes.
mod omml;
mod symbols;
use crate::{Result, invalid};
use rdocx::{
    HyperlinkItemRef, ParagraphItemRef, ParagraphRef, equation_from_latex, equation_to_latex,
    equation_to_mathml,
};
use rdocx_oxml::math::{CT_OMath, MathArgument, MathJustification, OfficeMath};
use serde_json::{Value, json};

const LIMIT: usize = 8192;

pub(super) fn parse(latex: &str) -> Result<MathArgument> {
    if latex.trim().is_empty()
        || latex.len() > LIMIT
        || latex.chars().any(|c| c.is_control() && !c.is_whitespace())
    {
        return Err(invalid(
            "expected a non-empty equation up to 8192 UTF-8 bytes",
        ));
    }
    let parsed = equation_from_latex(&symbols::expand(latex))?;
    if let Some(first) = parsed.diagnostics.first() {
        return Err(invalid(format!("{} at {}", first.message, first.path)));
    }
    if parsed.value.expressions.is_empty() {
        return Err(invalid("empty equation"));
    }
    Ok(parsed.value)
}

pub(super) fn write(p: &mut rdocx::Paragraph<'_>, latex: &str, index: Option<usize>) -> Result<()> {
    let arg = parse(latex)?;
    if let Some(i) = index {
        let target = p
            .equation_mut(i)
            .ok_or_else(|| invalid("unknown equation"))?;
        match target {
            OfficeMath::Inline(eq) => *eq = CT_OMath::new(arg.expressions),
            OfficeMath::Display(display) if display.equations.len() == 1 => {
                display.equations[0] = CT_OMath::new(arg.expressions);
            }
            _ => return Err(invalid("cannot replace multiple display equations at once")),
        }
    } else {
        p.add_equation(OfficeMath::inline(arg.expressions))?;
    }
    Ok(())
}

pub fn preview(latex: &str) -> Result<Value> {
    let arg = parse(latex)?;
    let result = equation_to_mathml(&arg);
    if !result.diagnostics.is_empty() || result.value.is_empty() {
        return Err(invalid("cannot preview this equation"));
    }
    Ok(json!({"mathml":result.value,"latex":latex}))
}

fn describe(eq: &CT_OMath, before_run: usize, offset_utf16: usize, display: bool) -> Value {
    let arg = MathArgument::new(eq.expressions.clone());
    let tex = equation_to_latex(&arg);
    let math = equation_to_mathml(&arg);
    let limited = !tex.diagnostics.is_empty()
        || !math.diagnostics.is_empty()
        || eq.has_unsupported_content()
        || tex.value.len() > LIMIT;
    let mut latex = tex.value;
    let mut mathml = math.value;
    if limited && let Some(view) = omml::project(eq) {
        mathml = view.mathml;
        if view.supplemented || latex.is_empty() {
            latex = view.latex;
        }
    }
    json!({"before_run":before_run,"offset_utf16":offset_utf16,"display":display,"latex":latex,"mathml":mathml,"limited":limited})
}

pub(super) fn read(p: &ParagraphRef<'_>) -> Vec<Value> {
    let mut equations = Vec::new();
    if p.equations().next().is_none() {
        return equations;
    }
    let mut runs = 0;
    let mut offset = 0;
    for item in p.items() {
        match item {
            ParagraphItemRef::Run(run) => {
                runs += 1;
                offset += run.text().encode_utf16().count();
            }
            ParagraphItemRef::Hyperlink(link) => {
                for part in link.items() {
                    if let HyperlinkItemRef::Run(run) = part {
                        runs += 1;
                        offset += run.text().encode_utf16().count();
                    }
                }
            }
            ParagraphItemRef::ContentControl(control) => {
                offset += control.text().encode_utf16().count()
            }
            ParagraphItemRef::Equation(OfficeMath::Inline(eq)) => {
                equations.push(describe(eq, runs, offset, false))
            }
            ParagraphItemRef::Equation(OfficeMath::Display(group)) => {
                let alignment = match group.properties.justification {
                    Some(MathJustification::Left) => "left",
                    Some(MathJustification::Right) => "right",
                    Some(MathJustification::Center | MathJustification::CenterGroup) | None => {
                        "center"
                    }
                };
                for eq in &group.equations {
                    let mut view = describe(eq, runs, offset, true);
                    view["display_alignment"] = json!(alignment);
                    equations.push(view);
                }
            }
            _ => {}
        }
    }
    equations
}
