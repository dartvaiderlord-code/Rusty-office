//! Render OMML that the round-trip LaTeX subset retains as opaque XML.
//! This is a read-only projection. Never serialize it back over the source.
use crate::namespaces::{MATH, WORD};
use rdocx_oxml::math::CT_OMath;
use roxmltree::Node;
use std::fmt::Write as _;

const MAX_NODES: usize = 4096;
const MAX_INPUT: usize = 512 << 10;
const MAX_OUTPUT: usize = 128 << 10;

#[derive(Default)]
pub(super) struct Projection {
    pub mathml: String,
    pub latex: String,
    pub supplemented: bool,
}

pub(super) fn project(eq: &CT_OMath) -> Option<Projection> {
    let xml = eq.to_xml().ok()?;
    if xml.len() > MAX_INPUT {
        return None;
    }
    // A standalone CT_OMath can still carry Word run properties that
    // inherited their namespace from the original document root.
    let xml = format!(
        r#"<root xmlns:w="{}" xmlns:m="{}" xmlns:r="{}" xmlns:w14="http://schemas.microsoft.com/office/word/2010/wordml" xmlns:mc="http://schemas.openxmlformats.org/markup-compatibility/2006">{}</root>"#,
        WORD.1,
        MATH.1,
        crate::namespaces::R_NORMAL,
        std::str::from_utf8(&xml).ok()?
    );
    let doc = roxmltree::Document::parse(&xml).ok()?;
    let root = doc.root_element().first_element_child()?;
    if root.descendants().take(MAX_NODES + 1).count() > MAX_NODES {
        return None;
    }
    let mut p = Projection::default();
    p.mathml
        .push_str(r#"<math xmlns="http://www.w3.org/1998/Math/MathML">"#);
    p.visit(root, 0)?;
    p.mathml.push_str("</math>");
    if p.mathml.len() > MAX_OUTPUT || p.latex.trim().is_empty() {
        return None;
    }
    Some(p)
}

fn child<'a>(n: Node<'a, 'a>, key: &str) -> Option<Node<'a, 'a>> {
    n.children().find(|c| c.has_tag_name((MATH.1, key)))
}

fn property<'a>(n: Node<'a, 'a>, parent: &str, key: &str) -> Option<&'a str> {
    let p = child(child(n, parent)?, key)?;
    Some(p.attribute((MATH.1, "val")).unwrap_or("1"))
}

fn enabled(val: Option<&str>) -> bool {
    matches!(val, Some("1" | "true" | "on"))
}

fn escaped(value: &str) -> std::borrow::Cow<'_, str> {
    quick_xml::escape::escape(value)
}

impl Projection {
    fn push(&mut self, math: &str, tex: &str) {
        self.mathml.push_str(math);
        self.latex.push_str(tex);
    }

    fn argument(&mut self, n: Node<'_, '_>, key: &str, depth: usize) -> Option<()> {
        self.push("<mrow>", "{");
        if let Some(c) = child(n, key) {
            self.visit(c, depth + 1)?;
        }
        self.push("</mrow>", "}");
        Some(())
    }

    fn run(&mut self, n: Node<'_, '_>) {
        let sty = property(n, "rPr", "sty");
        let text = enabled(property(n, "rPr", "nor")) || n.has_tag_name((WORD.1, "r"));
        let word = n.children().find(|c| c.has_tag_name((WORD.1, "rPr")));
        let flag = |name: &str| {
            word.and_then(|w| w.children().find(|c| c.has_tag_name((WORD.1, name))))
                .is_some_and(|p| {
                    !matches!(p.attribute((WORD.1, "val")), Some("0" | "off" | "false"))
                })
        };
        let bold = matches!(sty, Some("b" | "bi")) || flag("b");
        let italic = matches!(sty, Some("i" | "bi")) || flag("i");
        let variant = match (bold, italic, property(n, "rPr", "scr")) {
            (_, _, Some("double-struck")) => "double-struck",
            (_, _, Some("script")) => "script",
            (_, _, Some("fraktur")) => "fraktur",
            (true, true, _) => "bold-italic",
            (true, false, _) => "bold",
            (false, true, _) => "italic",
            _ if text || sty == Some("p") => "normal",
            _ => "",
        };
        let symbol_font = word
            .and_then(|w| w.children().find(|c| c.has_tag_name((WORD.1, "rFonts"))))
            .is_some_and(|fonts| {
                ["ascii", "hAnsi"].iter().any(|id| {
                    fonts
                        .attribute((WORD.1, *id))
                        .is_some_and(|name| name.eq_ignore_ascii_case("Symbol"))
                })
            });
        for t in n.children().filter(Node::is_element) {
            let raw = t.text().unwrap_or_default();
            let mapped: String;
            let value = if t.has_tag_name((WORD.1, "sym")) {
                let Some(ch) = t
                    .attribute((WORD.1, "char"))
                    .and_then(|v| u32::from_str_radix(v, 16).ok())
                    .and_then(char::from_u32)
                    .filter(|c| !c.is_control() && !matches!(c, '\u{fffe}' | '\u{ffff}'))
                else {
                    continue;
                };
                let symbol = t
                    .attribute((WORD.1, "font"))
                    .is_some_and(|f| f.eq_ignore_ascii_case("Symbol"));
                mapped = if symbol {
                    super::symbols::legacy(ch)
                } else {
                    ch
                }
                .to_string();
                self.supplemented = true;
                &mapped
            } else if t.has_tag_name((MATH.1, "t")) || t.has_tag_name((WORD.1, "t")) {
                if symbol_font {
                    self.supplemented = true;
                    mapped = raw.chars().map(super::symbols::legacy).collect();
                    &mapped
                } else {
                    raw
                }
            } else {
                continue;
            };
            if value.is_empty() {
                continue;
            }
            let tag = if text { "mtext" } else { "mi" };
            let _ = write!(self.mathml, "<{tag}");
            if !variant.is_empty() {
                let _ = write!(self.mathml, r#" mathvariant="{variant}""#);
            }
            let _ = write!(self.mathml, ">{}</{tag}>", escaped(value));
            if text {
                self.latex.push_str(r"\text{");
            }
            for c in value.chars() {
                if matches!(c, '{' | '}' | '$' | '%' | '#' | '_' | '^' | '&' | '\\') {
                    self.latex.push('\\');
                }
                self.latex.push(c);
            }
            if text {
                self.latex.push('}');
            }
        }
    }

    fn visit(&mut self, n: Node<'_, '_>, depth: usize) -> Option<()> {
        if depth > 40 || self.mathml.len() > MAX_OUTPUT {
            return None;
        }
        let key = n.tag_name().name();
        if n.has_tag_name((WORD.1, "r")) {
            self.supplemented = true;
            self.run(n);
            return Some(());
        }
        if n.tag_name().namespace() != Some(MATH.1) {
            return Some(());
        }
        match key {
            "r" => self.run(n),
            "oMath" | "e" | "num" | "den" | "sub" | "sup" | "deg" | "lim" | "fName" => {
                for c in n.children().filter(Node::is_element) {
                    self.visit(c, depth + 1)?;
                }
            }
            "f" => {
                let kind = property(n, "fPr", "type");
                let tag = match kind {
                    Some("noBar") => r#"<mfrac linethickness="0">"#,
                    Some("skw" | "lin") => r#"<mfrac bevelled="true">"#,
                    _ => "<mfrac>",
                };
                self.push(tag, r"\frac");
                self.argument(n, "num", depth)?;
                self.argument(n, "den", depth)?;
                self.push("</mfrac>", "");
            }
            "rad" => {
                let root = !enabled(property(n, "radPr", "degHide"))
                    && child(n, "deg").is_some_and(|d| d.first_element_child().is_some());
                self.push(if root { "<mroot>" } else { "<msqrt>" }, r"\sqrt");
                let pos = self.latex.len();
                self.argument(n, "e", depth)?;
                if root {
                    let body = self.latex.split_off(pos);
                    self.push("<mrow>", "[");
                    self.visit(child(n, "deg")?, depth + 1)?;
                    self.push("</mrow>", "]");
                    self.latex.push_str(&body);
                }
                self.push(if root { "</mroot>" } else { "</msqrt>" }, "");
            }
            "sSup" | "sSub" | "sSubSup" | "sPre" => {
                let tag = match key {
                    "sSup" => "msup",
                    "sSub" => "msub",
                    "sPre" => "mmultiscripts",
                    _ => "msubsup",
                };
                let _ = write!(self.mathml, "<{tag}>");
                self.argument(n, "e", depth)?;
                if key == "sPre" {
                    self.mathml.push_str("<mprescripts/>");
                }
                if key != "sSup" {
                    self.latex.push('_');
                    self.argument(n, "sub", depth)?;
                }
                if key != "sSub" {
                    self.latex.push('^');
                    self.argument(n, "sup", depth)?;
                }
                let _ = write!(self.mathml, "</{tag}>");
            }
            "limLow" | "limUpp" | "acc" | "bar" | "groupChr" => {
                let under = match key {
                    "limLow" => true,
                    "limUpp" | "acc" => false,
                    "groupChr" => property(n, "groupChrPr", "pos") != Some("top"),
                    _ => property(n, "barPr", "pos") != Some("top"),
                };
                let limit = matches!(key, "limLow" | "limUpp");
                let tag = if under { "munder" } else { "mover" };
                let _ = write!(self.mathml, "<{tag}");
                if !limit {
                    self.mathml.push_str(if under {
                        r#" accentunder="true""#
                    } else {
                        r#" accent="true""#
                    });
                }
                self.mathml.push('>');
                let base_start = self.latex.len();
                self.argument(n, "e", depth)?;
                if limit {
                    self.latex.push(if under { '_' } else { '^' });
                    self.argument(n, "lim", depth)?;
                } else {
                    let symbol = match key {
                        "acc" => property(n, "accPr", "chr").unwrap_or("̂"),
                        "groupChr" => property(n, "groupChrPr", "chr").unwrap_or(if under {
                            "⏟"
                        } else {
                            "⏞"
                        }),
                        _ => "¯",
                    };
                    let _ = write!(
                        self.mathml,
                        r#"<mo stretchy="true">{}</mo>"#,
                        escaped(symbol)
                    );
                    if key != "acc" {
                        self.supplemented = true;
                    }
                    let command = match (symbol, under) {
                        ("¯" | "̅", false) => r"\overline".to_owned(),
                        ("̂", false) => r"\hat".to_owned(),
                        ("⃗" | "→", false) => r"\vec".to_owned(),
                        ("̇", false) => r"\dot".to_owned(),
                        ("̈", false) => r"\ddot".to_owned(),
                        ("̃", false) => r"\tilde".to_owned(),
                        (_, true) => format!(r"\underset{{{symbol}}}"),
                        _ => format!(r"\overset{{{symbol}}}"),
                    };
                    self.latex.insert_str(base_start, &command);
                }
                let _ = write!(self.mathml, "</{tag}>");
            }
            "func" => {
                self.supplemented = true;
                self.push(r#"<mrow><mstyle mathvariant="normal">"#, "");
                let start = self.latex.len();
                self.argument(n, "fName", depth)?;
                let label = &self.latex[start + 1..self.latex.len() - 1];
                if !label.is_empty() && label.chars().all(char::is_alphabetic) {
                    self.latex.insert_str(start, r"\operatorname");
                }
                self.push("</mstyle><mo>⁡</mo>", "");
                self.argument(n, "e", depth)?;
                self.push("</mrow>", "");
            }
            "nary" => {
                let ch = property(n, "naryPr", "chr").unwrap_or("∫");
                let side = property(n, "naryPr", "limLoc") == Some("subSup");
                let sub = !enabled(property(n, "naryPr", "subHide"))
                    && child(n, "sub").is_some_and(|s| s.first_element_child().is_some());
                let sup = !enabled(property(n, "naryPr", "supHide"))
                    && child(n, "sup").is_some_and(|s| s.first_element_child().is_some());
                let tag = match (side, sub, sup) {
                    (true, true, true) => "msubsup",
                    (false, true, true) => "munderover",
                    (true, true, false) => "msub",
                    (true, false, true) => "msup",
                    (false, true, false) => "munder",
                    (false, false, true) => "mover",
                    _ => "mrow",
                };
                let _ = write!(
                    self.mathml,
                    r#"<mrow><{tag}><mo largeop="true">{}</mo>"#,
                    escaped(ch)
                );
                self.latex.push_str(ch);
                if sub {
                    self.latex.push('_');
                    self.argument(n, "sub", depth)?;
                }
                if sup {
                    self.latex.push('^');
                    self.argument(n, "sup", depth)?;
                }
                let _ = write!(self.mathml, "</{tag}>");
                self.argument(n, "e", depth)?;
                self.mathml.push_str("</mrow>");
            }
            "d" => {
                let left = property(n, "dPr", "begChr").unwrap_or("(");
                let right = property(n, "dPr", "endChr").unwrap_or(")");
                let separator = property(n, "dPr", "sepChr").unwrap_or("|");
                if left.len() > 16 || right.len() > 16 || separator.len() > 16 {
                    return None;
                }
                let _ = write!(
                    self.mathml,
                    r#"<mrow><mo fence="true">{}</mo>"#,
                    escaped(left)
                );
                self.latex.push_str(r"\left");
                self.latex.push_str(match left {
                    "" => ".",
                    "{" => r"\lbrace{}",
                    "}" => r"\rbrace{}",
                    _ => left,
                });
                for (i, c) in n
                    .children()
                    .filter(|c| c.has_tag_name((MATH.1, "e")))
                    .enumerate()
                {
                    if i > 0 {
                        let _ = write!(
                            self.mathml,
                            r#"<mo fence="true">{}</mo>"#,
                            escaped(separator)
                        );
                        self.latex.push_str(separator);
                    }
                    self.visit(c, depth + 1)?;
                }
                let _ = write!(
                    self.mathml,
                    r#"<mo fence="true">{}</mo></mrow>"#,
                    escaped(right)
                );
                self.latex.push_str(r"\right");
                self.latex.push_str(match right {
                    "" => ".",
                    "{" => r"\lbrace{}",
                    "}" => r"\rbrace{}",
                    _ => right,
                });
            }
            "m" | "eqArr" => {
                let array = key == "eqArr";
                self.supplemented |= array;
                self.push(
                    if array {
                        r#"<mtable columnalign="left">"#
                    } else {
                        "<mtable>"
                    },
                    r"\begin{matrix}",
                );
                for (i, row) in n
                    .children()
                    .filter(|c| c.has_tag_name((MATH.1, if array { "e" } else { "mr" })))
                    .enumerate()
                {
                    self.push("<mtr>", if i == 0 { "" } else { r"\\" });
                    if array {
                        self.mathml.push_str("<mtd>");
                        self.visit(row, depth + 1)?;
                        self.mathml.push_str("</mtd>");
                    } else {
                        for (j, cell) in row
                            .children()
                            .filter(|c| c.has_tag_name((MATH.1, "e")))
                            .enumerate()
                        {
                            self.push("<mtd>", if j == 0 { "" } else { "&" });
                            self.visit(cell, depth + 1)?;
                            self.mathml.push_str("</mtd>");
                        }
                    }
                    self.mathml.push_str("</mtr>");
                }
                self.push("</mtable>", r"\end{matrix}");
            }
            "box" | "borderBox" | "phant" => {
                self.supplemented = true;
                let tag = match key {
                    "borderBox" => "menclose",
                    "phant" if !enabled(property(n, "phantPr", "show")) => "mphantom",
                    _ => "mrow",
                };
                let _ = write!(self.mathml, "<{tag}>");
                self.argument(n, "e", depth)?;
                let _ = write!(self.mathml, "</{tag}>");
            }
            _ if key.ends_with("Pr") => (),
            _ => {
                // Preserve visible operands of unrecognized math wrappers.
                self.supplemented = true;
                for child in n.children().filter(Node::is_element) {
                    self.visit(child, depth + 1)?;
                }
            }
        }
        Some(())
    }
}
