//! Expand a bounded set of common TeX aliases into OfficeMath-compatible
//! Unicode and operator names. Leave unknown commands for the strict parser.
use std::borrow::Cow;

fn symbol(name: &str) -> Option<&'static str> {
    Some(match name {
        "gamma" => "γ",
        "delta" => "δ",
        "epsilon" => "ϵ",
        "zeta" => "ζ",
        "eta" => "η",
        "vartheta" => "ϑ",
        "iota" => "ι",
        "kappa" => "κ",
        "varkappa" => "ϰ",
        "nu" => "ν",
        "xi" => "ξ",
        "omicron" => "ο",
        "varpi" => "ϖ",
        "rho" => "ρ",
        "varrho" => "ϱ",
        "varsigma" => "ς",
        "tau" => "τ",
        "upsilon" => "υ",
        "chi" => "χ",
        "psi" => "ψ",
        "Theta" => "Θ",
        "Lambda" => "Λ",
        "Xi" => "Ξ",
        "Pi" => "Π",
        "Upsilon" => "Υ",
        "Phi" => "Φ",
        "Psi" => "Ψ",
        "aleph" => "ℵ",
        "hbar" => "ℏ",
        "ell" => "ℓ",
        "Re" => "ℜ",
        "Im" => "ℑ",
        "imath" => "ı",
        "jmath" => "ȷ",
        "emptyset" | "varnothing" => "∅",
        "notin" => "∉",
        "ni" | "owns" => "∋",
        "subseteq" => "⊆",
        "supseteq" => "⊇",
        "supset" => "⊃",
        "nsubseteq" => "⊈",
        "nsupseteq" => "⊉",
        "setminus" => "∖",
        "neg" | "lnot" => "¬",
        "lor" | "vee" => "∨",
        "land" | "wedge" => "∧",
        "nexists" => "∄",
        "therefore" => "∴",
        "because" => "∵",
        "oplus" => "⊕",
        "otimes" => "⊗",
        "odot" => "⊙",
        "circ" => "∘",
        "bullet" => "∙",
        "star" => "⋆",
        "ast" => "∗",
        "perp" | "bot" => "⊥",
        "parallel" => "∥",
        "angle" => "∠",
        "triangle" => "△",
        "square" => "□",
        "prime" => "′",
        "ll" => "≪",
        "gg" => "≫",
        "simeq" => "≃",
        "cong" => "≅",
        "asymp" => "≍",
        "geqslant" => "⩾",
        "leqslant" => "⩽",
        "neqslant" => "≠",
        "mapsto" => "↦",
        "longrightarrow" => "⟶",
        "longleftarrow" => "⟵",
        "Leftarrow" => "⇐",
        "Leftrightarrow" | "iff" => "⇔",
        "leftrightarrow" => "↔",
        "implies" => "⇒",
        "uparrow" => "↑",
        "downarrow" => "↓",
        "vdots" => "⋮",
        "ddots" => "⋱",
        "dots" => "…",
        "ldotp" => "․",
        "colon" => ":",
        "lVert" | "rVert" | "Vert" => "‖",
        "lvert" | "rvert" | "vert" => "|",
        "qquad" => r"\quad\quad",
        _ => return None,
    })
}

fn push_symbol(out: &mut String, value: &str) {
    if value.starts_with(char::is_alphabetic)
        && out
            .rsplit_once('\\')
            .is_some_and(|(_, cmd)| !cmd.is_empty() && cmd.chars().all(char::is_alphabetic))
    {
        out.push(' ');
    }
    out.push_str(value);
}

pub(super) fn expand(latex: &str) -> Cow<'_, str> {
    if !latex.contains('\\') {
        return Cow::Borrowed(latex);
    }
    let mut stack = Vec::new();
    let mut rest = latex;
    let mut out = String::new();
    while let Some((before, after)) = rest.split_once('\\') {
        out.push_str(before);
        let len = after.bytes().take_while(u8::is_ascii_alphabetic).count();
        let name = &after[..len];
        rest = &after[len..];
        if matches!(name, "begin" | "end")
            && let Some((environment, tail)) =
                rest.strip_prefix('{').and_then(|v| v.split_once('}'))
            && let Some((left, right)) = match environment {
                "cases" => Some((r"\left\lbrace{}", r"\right.")),
                "vmatrix" => Some((r"\left|", r"\right|")),
                "Vmatrix" => Some((r"\left‖", r"\right‖")),
                "Bmatrix" => Some((r"\left\lbrace{}", r"\right\rbrace{}")),
                _ => None,
            }
        {
            if name == "begin" {
                stack.push(environment);
                out.push_str(left);
                out.push_str(r"\begin{matrix}");
            } else {
                if stack.pop() != Some(environment) {
                    return Cow::Borrowed(latex);
                }
                out.push_str(r"\end{matrix}");
                out.push_str(right);
            }
            rest = tail;
        } else if matches!(name, "left" | "right")
            && (rest.starts_with(r"\{") || rest.starts_with(r"\}"))
        {
            out.push('\\');
            out.push_str(name);
            out.push_str(if rest.starts_with(r"\{") {
                r"\lbrace{}"
            } else {
                r"\rbrace{}"
            });
            rest = &rest[2..];
        } else if let Some(value) = symbol(name) {
            push_symbol(&mut out, value);
        } else if matches!(
            name,
            "cos"
                | "tan"
                | "cot"
                | "sec"
                | "csc"
                | "arcsin"
                | "arccos"
                | "arctan"
                | "sinh"
                | "cosh"
                | "tanh"
                | "coth"
                | "det"
                | "max"
                | "min"
                | "sup"
                | "inf"
                | "gcd"
                | "arg"
                | "ker"
                | "dim"
                | "deg"
                | "lg"
                | "mod"
        ) {
            out.push_str("\\operatorname{");
            out.push_str(name);
            out.push('}');
        } else if name == "mathbb"
            && let Some(v) = rest.strip_prefix('{')
            && let Some((letter, tail)) = v.split_once('}')
            && let Some(value) = match letter {
                "R" => Some("ℝ"),
                "C" => Some("ℂ"),
                "Q" => Some("ℚ"),
                "N" => Some("ℕ"),
                "Z" => Some("ℤ"),
                "P" => Some("ℙ"),
                "H" => Some("ℍ"),
                _ => None,
            }
        {
            push_symbol(&mut out, value);
            rest = tail;
        } else {
            out.push('\\');
            out.push_str(name);
            if name.is_empty()
                && let Some(ch) = rest.chars().next()
            {
                out.push(ch);
                rest = &rest[ch.len_utf8()..];
            } else if matches!(name, "text" | "operatorname" | "mathrm")
                && rest.trim_start().starts_with('{')
            {
                // A literal group is not a second expression. Preserve escapes
                // and let the underlying parser report malformed input.
                let mut escaped = false;
                let mut depth = 0;
                let mut end = rest.len();
                for (i, c) in rest.char_indices() {
                    if escaped {
                        escaped = false;
                        continue;
                    }
                    match c {
                        '\\' => escaped = true,
                        '{' => depth += 1,
                        '}' => {
                            depth -= 1;
                            if depth == 0 {
                                end = i + 1;
                                break;
                            }
                        }
                        _ => (),
                    }
                }
                out.push_str(&rest[..end]);
                rest = &rest[end..];
            }
        }
    }
    if !stack.is_empty() {
        return Cow::Borrowed(latex);
    }
    out.push_str(rest);
    Cow::Owned(out)
}

/// Legacy Symbol glyph indices also occur in the U+F000 private-use block.
/// Only apply this mapping to a run explicitly marked with the Symbol font.
pub(super) fn legacy(c: char) -> char {
    let code = c as u32;
    let code = if (0xf000..=0xf0ff).contains(&code) {
        code - 0xf000
    } else {
        code
    };
    match code {
        0x41..=0x5a => "ΑΒΧΔΕΦΓΗΙϑΚΛΜΝΟΠΘΡΣΤΥςΩΞΨΖ"
            .chars()
            .nth((code - 0x41) as usize)
            .unwrap_or(c),
        0x61..=0x7a => "αβχδεφγηιϕκλμνοπθρστυϖωξψζ"
            .chars()
            .nth((code - 0x61) as usize)
            .unwrap_or(c),
        0x22 => '∀',
        0x24 => '∃',
        0x27 => '∋',
        0x2a => '∗',
        0x2d => '−',
        0x40 => '≅',
        0x5c => '∴',
        0x5e => '⊥',
        0xa3 => '≤',
        0xa5 => '∞',
        0xab => '↔',
        0xac => '←',
        0xad => '↑',
        0xae => '→',
        0xaf => '↓',
        0xb0 => '°',
        0xb1 => '±',
        0xb3 => '≥',
        0xb4 => '×',
        0xb5 => '∝',
        0xb6 => '∂',
        0xb7 => '•',
        0xb8 => '÷',
        0xb9 => '≠',
        0xba => '≡',
        0xbb => '≈',
        0xbc => '…',
        0xc6 => '∅',
        0xc7 => '∩',
        0xc8 => '∪',
        0xc9 => '⊃',
        0xca => '⊇',
        0xcc => '⊂',
        0xcd => '⊆',
        0xce => '∈',
        0xcf => '∉',
        0xd1 => '∇',
        0xd5 => '∏',
        0xd6 => '√',
        0xd7 => '⋅',
        0xd8 => '¬',
        0xd9 => '∧',
        0xda => '∨',
        0xdb => '⇔',
        0xdc => '⇐',
        0xdd => '⇑',
        0xde => '⇒',
        0xdf => '⇓',
        0xe5 => '∑',
        0xf2 => '∫',
        0x20..=0x7e => char::from_u32(code).unwrap_or(c),
        _ => c,
    }
}
