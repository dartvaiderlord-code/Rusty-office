//! A drag extends an adjacent rectangle without rewriting the source cells.
//! The styles and relative formulas must line up with the source even when
//! the first (topmost or leftmost) tile is only partially present.
use super::{Address, Clip, HashMap, Rect, Result, excel::Value, invalid};
use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Direction {
    Up,
    Down,
    Left,
    Right,
}

#[derive(Default)]
pub(super) struct Pattern {
    vertical: bool,
    offset: i32,
    lines: Vec<Option<(f64, f64)>>,
}

impl Pattern {
    pub(super) fn new(
        clip: &Clip,
        direction: Direction,
        Rect(start, end): Rect,
        Rect(first, last): Rect,
        formulas: &HashMap<(usize, usize), (Address, &str)>,
    ) -> Result<Self> {
        let vertical = matches!(direction, Direction::Up | Direction::Down);
        let aligned = if vertical {
            first.column == start.column && last.column == end.column
        } else {
            first.row == start.row && last.row == end.row
        };
        let adjacent = match direction {
            Direction::Up => last.row + 1 == start.row,
            Direction::Down => end.row + 1 == first.row,
            Direction::Left => last.column + 1 == start.column,
            Direction::Right => end.column + 1 == first.column,
        };
        if !aligned || !adjacent {
            return Err(invalid("fill must extend the source range along one axis"));
        }
        let offset = if vertical {
            first.row as i32 - start.row as i32
        } else {
            first.column as i32 - start.column as i32
        };
        let mut pattern = Self {
            vertical,
            offset,
            lines: Vec::new(),
        };
        if clip.fill.as_ref().is_some_and(|f| f.copy) {
            return Ok(pattern);
        }
        let (height, width) = (clip.values.len(), clip.values[0].len());
        let (len, count) = if vertical {
            (height, width)
        } else {
            (width, height)
        };
        for line in 0..count {
            let at = |i| if vertical { (i, line) } else { (line, i) };
            let numeric = |i| {
                let (r, c) = at(i);
                match clip.values[r][c] {
                    Value::Number(n) if !formulas.contains_key(&(r, c)) => Some(n),
                    _ => None,
                }
            };
            let (r, c) = at(0);
            let date = len == 1
                && clip.formatting.as_ref().is_some_and(|styles| {
                    styles
                        .ids
                        .get(r)
                        .and_then(|row| row.get(c))
                        .and_then(|id| styles.palette.get(&id.to_string()))
                        .is_some_and(|fmt| matches!(fmt.number_format, 14..=17 | 22))
                });
            pattern.lines.push(series(len, numeric, date));
        }
        Ok(pattern)
    }

    pub(super) fn source(
        &self,
        row: usize,
        col: usize,
        height: usize,
        width: usize,
    ) -> (usize, usize) {
        let index = |i: usize, len: usize| (self.offset + i as i32).rem_euclid(len as i32) as usize;
        if self.vertical {
            (index(row, height), col % width)
        } else {
            (row % height, index(col, width))
        }
    }

    pub(super) fn number(&self, row: usize, col: usize) -> Option<f64> {
        let (i, line) = if self.vertical {
            (row, col)
        } else {
            (col, row)
        };
        let (start, step) = (*self.lines.get(line)?)?;
        Some(start + step * (self.offset + i as i32) as f64)
    }
}

// A text value, a formula (even a numeric one), or an irregular difference
// makes the whole line a repeating pattern instead of a numeric series.
fn series(len: usize, value: impl Fn(usize) -> Option<f64>, date: bool) -> Option<(f64, f64)> {
    let first = value(0)?;
    if len == 1 {
        return date.then_some((first, 1.));
    }
    let last = value(len - 1)?;
    let step = (last - first) / (len - 1) as f64;
    let tolerance = 8. * f64::EPSILON * first.abs().max(last.abs());
    for i in 1..len - 1 {
        if (value(i)? - (first + step * i as f64)).abs() > tolerance {
            return None;
        }
    }
    Some((first, step))
}
