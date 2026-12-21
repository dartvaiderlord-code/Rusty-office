//! Shift A1 operands in their original expression. Keeping the input spans
//! avoids reserializing function prefixes, names and quoted sheet qualifiers.
use crate::{
    Result,
    excel::{Address, COLS, ROWS},
    invalid,
};

#[derive(Clone, Copy)]
struct Reference {
    // An absent axis only occurs in an entire-column or entire-row range.
    column: Option<u32>,
    row: Option<u32>,
    fixed_column: bool,
    fixed_row: bool,
}

impl Reference {
    fn parse(token: &str) -> Option<Self> {
        let unpinned = token.strip_prefix('$').unwrap_or(token);
        let letters = unpinned.bytes().take_while(u8::is_ascii_alphabetic).count();
        if letters > 3 {
            return None;
        }
        let column = if letters == 0 {
            None
        } else {
            let n = unpinned[..letters].bytes().fold(0u32, |n, b| {
                n * 26 + u32::from(b.to_ascii_uppercase() - b'A' + 1)
            });
            if n > COLS {
                return None;
            }
            Some(n)
        };
        let suffix = if letters == 0 {
            token
        } else {
            &unpinned[letters..]
        };
        let row = if suffix.is_empty() && column.is_some() {
            None
        } else {
            let digits = suffix.strip_prefix('$').unwrap_or(suffix);
            if digits.starts_with('0') || !digits.bytes().all(|b| b.is_ascii_digit()) {
                return None;
            }
            let n = digits.parse::<u32>().ok()?;
            if n > ROWS {
                return None;
            }
            Some(n)
        };
        Some(Self {
            row,
            column,
            fixed_column: token.starts_with('$') && column.is_some(),
            fixed_row: suffix.starts_with('$'),
        })
    }

    fn translated(self, from: Address, to: Address) -> String {
        let shift = |n: u32, fixed, src: u32, dst: u32| {
            if fixed {
                n as i32
            } else {
                n as i32 + dst as i32 - src as i32
            }
        };
        let mut out = String::new();
        if let Some(col) = self.column {
            let c = shift(col, self.fixed_column, from.column, to.column);
            if !(1..=COLS as i32).contains(&c) {
                return "#REF!".into();
            }
            if self.fixed_column {
                out.push('$');
            }
            let a1 = Address {
                column: c as u32,
                row: 1,
            }
            .a1();
            out.push_str(&a1[..a1.len() - 1]);
        }
        if let Some(row) = self.row {
            let r = shift(row, self.fixed_row, from.row, to.row);
            if !(1..=ROWS as i32).contains(&r) {
                return "#REF!".into();
            }
            if self.fixed_row {
                out.push('$');
            }
            out.push_str(&r.to_string());
        }
        out
    }
}

fn name_end(bytes: &[u8], mut i: usize) -> usize {
    // Treat names as a unit. A1 in CyrillicА1, _A1, abc.A1 or 1E10
    // must not be interpreted as a free-standing address.
    while let Some(&b) = bytes.get(i) {
        if b.is_ascii() && !b.is_ascii_alphanumeric() && !matches!(b, b'.' | b'_' | b'$' | b'\\') {
            break;
        }
        i += 1;
    }
    i
}

fn skip_space(bytes: &[u8], mut i: usize) -> usize {
    while bytes.get(i).is_some_and(u8::is_ascii_whitespace) {
        i += 1;
    }
    i
}

// Quoted literals/sheets escape the delimiter by doubling it. Structured
// references can nest brackets and escape special characters with apostrophes.
pub(in crate::excel::layout) fn protected_end(bytes: &[u8], start: usize) -> Result<usize> {
    let quote = bytes[start];
    let mut i = start + 1;
    let mut depth = 1;
    while i < bytes.len() {
        let b = bytes[i];
        i += 1;
        if quote == b'[' {
            match b {
                b'\'' => i += 1,
                b'[' => depth += 1,
                b']' => depth -= 1,
                _ => (),
            }
            if depth == 0 {
                return Ok(i);
            }
        } else if b == quote {
            if bytes.get(i) != Some(&quote) {
                return Ok(i);
            }
            i += 1;
        }
    }
    Err(invalid("unclosed formula string or reference"))
}

pub(in crate::excel) fn translate(expr: &str, from: Address, to: Address) -> Result<String> {
    if from == to {
        return Ok(expr.to_owned());
    }
    let bytes = expr.as_bytes();
    let mut output = String::with_capacity(expr.len());
    let mut i = 0;
    let mut unchanged = 0;
    while i < bytes.len() {
        if matches!(bytes[i], b'"' | b'\'' | b'[') {
            i = protected_end(bytes, i)?;
            continue;
        }
        let start = i;
        i = name_end(bytes, start);
        if i == start {
            i += 1;
            continue;
        }
        let after = skip_space(bytes, i);
        // An address-shaped sheet name or function, such as Q1! or LOG10(.
        if matches!(bytes.get(after), Some(b'!' | b'(' | b'[')) {
            continue;
        }
        let Some(reference) = Reference::parse(&expr[start..i]) else {
            continue;
        };
        let entire_axis = reference.row.is_none() || reference.column.is_none();
        if bytes.get(after) == Some(&b':') {
            let next = skip_space(bytes, after + 1);
            let end = name_end(bytes, next);
            // 3-D qualifier Q1:Q4!A1. In Data!A1:Data!C2 the first
            // endpoint already has a sheet and must move as well.
            if bytes.get(skip_space(bytes, end)) == Some(&b'!')
                && !expr[..start].trim_end().ends_with('!')
            {
                i = end;
                continue;
            }
            if entire_axis
                && let Some(other) = Reference::parse(&expr[next..end])
                && other.row.is_none() == reference.row.is_none()
                && other.column.is_none() == reference.column.is_none()
            {
                output.push_str(&expr[unchanged..start]);
                output.push_str(&reference.translated(from, to));
                output.push_str(&expr[i..next]);
                output.push_str(&other.translated(from, to));
                i = end;
                unchanged = end;
                continue;
            }
        }
        if !entire_axis {
            output.push_str(&expr[unchanged..start]);
            output.push_str(&reference.translated(from, to));
            unchanged = i;
        }
    }
    output.push_str(&expr[unchanged..]);
    Ok(output)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn shift(expr: &str) -> Result<String> {
        translate(expr, Address::parse("B2")?, Address::parse("D5")?)
    }

    #[test]
    fn move_a1_operands_only() -> Result<()> {
        assert_eq!(
            shift("=A1+$B3+c$2+$D$5+SUM(A1:C3,$A:C,2:$5)")?,
            "=C4+$B6+E$2+$D$5+SUM(C4:E6,$A:E,5:$5)"
        );
        assert_eq!(
            shift("=Q1!B3+'Q2''s стол'!C4+Q1:Q4!A1+[1]Q1!A2")?,
            "=Q1!D6+'Q2''s стол'!E7+Q1:Q4!C4+[1]Q1!C5"
        );
        assert_eq!(shift("=SUM(Data!B2:Data!C4)")?, "=SUM(Data!D5:Data!E7)");
        assert_eq!(
            shift(r#"=LOG10(A1)+1E10+My_A1+ИмяA1+Name.A1+XFE1+T[[#Data],[A1]]&"A1""A2""#)?,
            r#"=LOG10(C4)+1E10+My_A1+ИмяA1+Name.A1+XFE1+T[[#Data],[A1]]&"A1""A2""#
        );
        assert_eq!(
            shift("=@A1# + SUM(B : D, $2 : 5)")?,
            "=@C4# + SUM(D : F, $2 : 8)"
        );
        Ok(())
    }

    #[test]
    fn outside_grid_is_not_wrapped() -> Result<()> {
        assert_eq!(
            shift("=XFD2+C1048576+$XFD$1048576")?,
            "=#REF!+#REF!+$XFD$1048576"
        );
        assert_eq!(
            translate("=A1+B2+$A$1", Address::parse("B2")?, Address::parse("A1")?)?,
            "=#REF!+A1+$A$1"
        );
        assert!(shift("='Open quote!B2").is_err());
        Ok(())
    }
}
