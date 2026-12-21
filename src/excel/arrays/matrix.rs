//! Numeric, fixed-size CSE formulas with direct local A1 operands only.
//! Reject uncertain cases rather than publishing a speculative value.
use super::{Address, Rect, cells, element, reference};
use roxmltree::Document;
use std::collections::{HashMap, HashSet};

type Matrix = Vec<Vec<f64>>;
type Coord = (u32, u32);
type Numbers = HashMap<Coord, f64>;

const SIDE: usize = 64;
const CELL_BUDGET: usize = 64_000;

#[derive(Clone, Copy, Debug, PartialEq)]
pub(super) enum Cached {
    Number(f64),
    Padding,
}

enum Operator {
    Transpose,
    Inverse,
    Determinant,
    Multiply(Rect),
    Binary(char, Rect),
}
pub(super) struct Job {
    area: Rect,
    input: Rect,
    operation: Operator,
}

fn shape(area: Rect) -> Option<(usize, usize)> {
    let rows = (area.1.row - area.0.row + 1) as usize;
    let cols = (area.1.column - area.0.column + 1) as usize;
    (rows <= SIDE && cols <= SIDE).then_some((rows, cols))
}

fn read(area: Rect, numbers: &Numbers, budget: &mut usize) -> Option<Matrix> {
    let (rows, cols) = shape(area)?;
    *budget = budget.checked_sub(rows * cols)?;
    (area.0.row..=area.1.row)
        .map(|row| {
            (area.0.column..=area.1.column)
                .map(|col| numbers.get(&(row, col)).copied())
                .collect()
        })
        .collect()
}

// Gauss-Jordan with partial pivoting. Singular, ill-conditioned and
// non-finite intermediate results are left for the host to calculate.
fn eliminate(mut a: Matrix, determinant: bool) -> Option<Matrix> {
    let n = a.len();
    if a[0].len() != n || n > 52 {
        return None;
    }
    let scale = a.iter().flatten().map(|x| x.abs()).fold(0., f64::max);
    let mut inv = vec![vec![0.; n]; n];
    for (i, row) in inv.iter_mut().enumerate() {
        row[i] = 1.;
    }
    let mut det = 1.0_f64;
    for i in 0..n {
        let pivot = (i..n).max_by(|&r, &s| a[r][i].abs().total_cmp(&a[s][i].abs()))?;
        if pivot != i {
            a.swap(i, pivot);
            inv.swap(i, pivot);
            det = -det;
        }
        let p = a[i][i];
        if !p.is_finite() || p.abs() <= scale * 1.0e-12 {
            return None;
        }
        det *= p;
        for value in a[i].iter_mut().chain(inv[i].iter_mut()) {
            *value /= p;
        }
        let base = a[i].clone();
        let other = inv[i].clone();
        for (r, (row, result)) in a.iter_mut().zip(&mut inv).enumerate() {
            if r != i {
                let multiplier = row[i];
                for (value, b) in row.iter_mut().zip(&base) {
                    *value -= multiplier * b;
                }
                for (value, b) in result.iter_mut().zip(&other) {
                    *value -= multiplier * b;
                }
            }
        }
    }
    if determinant {
        return det.is_normal().then(|| vec![vec![det]]);
    }
    Some(inv)
}

impl Job {
    pub(super) fn parse(text: &str, area: Rect, array: bool) -> Option<Self> {
        let parse = |v: &str| Rect::parse(v.trim()).ok();
        let text = text.trim();
        let (input, operation) = if let Some((name, args)) = text.split_once('(') {
            let args = args.strip_suffix(')')?;
            match name.trim().to_ascii_uppercase().as_str() {
                "MDETERM" => (parse(args)?, Operator::Determinant),
                "MINVERSE" if array => (parse(args)?, Operator::Inverse),
                "TRANSPOSE" if array => (parse(args)?, Operator::Transpose),
                "MMULT" if array => {
                    let (a, b) = args.split_once(',')?;
                    (parse(a)?, Operator::Multiply(parse(b)?))
                }
                _ => return None,
            }
        } else if array {
            let (at, op) = text.match_indices(['+', '-', '*', '/']).next()?;
            (
                parse(&text[..at])?,
                Operator::Binary(op.chars().next()?, parse(&text[at + 1..])?),
            )
        } else {
            return None;
        };
        Some(Self {
            area,
            input,
            operation,
        })
    }

    fn evaluate(&self, numbers: &Numbers, budget: &mut usize) -> Option<Matrix> {
        let a = read(self.input, numbers, budget)?;
        match self.operation {
            Operator::Determinant => eliminate(a, true),
            Operator::Inverse => eliminate(a, false),
            Operator::Transpose => Some(
                (0..a[0].len())
                    .map(|column| a.iter().map(|r| r[column]).collect())
                    .collect(),
            ),
            Operator::Multiply(right) => {
                let b = read(right, numbers, budget)?;
                if a[0].len() != b.len() {
                    return None;
                }
                Some(
                    a.iter()
                        .map(|row| {
                            (0..b[0].len())
                                .map(|c| {
                                    row.iter()
                                        .zip(&b)
                                        .map(|(entry, other)| entry * other[c])
                                        .sum()
                                })
                                .collect()
                        })
                        .collect(),
                )
            }
            Operator::Binary(op, right) => {
                let b = read(right, numbers, budget)?;
                if a.len() != b.len() || a[0].len() != b[0].len() {
                    return None;
                }
                Some(
                    a.into_iter()
                        .zip(b)
                        .map(|(r, s)| {
                            r.into_iter()
                                .zip(s)
                                .map(|(x, y)| match op {
                                    '+' => x + y,
                                    '-' => x - y,
                                    '*' => x * y,
                                    '/' => x / y,
                                    _ => unreachable!(),
                                })
                                .collect()
                        })
                        .collect(),
                )
            }
        }
    }
}

pub(super) fn calculate(
    xml: &str,
    jobs: &[Job],
    occupied: &HashSet<Coord>,
) -> Option<HashMap<String, Cached>> {
    let mut cache = HashMap::new();
    if jobs.is_empty() {
        return Some(cache);
    }
    let doc = Document::parse(xml).ok()?;
    let mut numbers = Numbers::new();
    for cell in cells(&doc) {
        let addr = Address::parse(reference(cell).ok()?).ok()?;
        let key = (addr.row, addr.column);
        if occupied.contains(&key)
            || !matches!(cell.attribute("t"), None | Some("n"))
            || cell.has_attribute("cm")
            || cell.has_attribute("vm")
        {
            continue;
        }
        if let Some(value) = cell
            .children()
            .find(|&n| element(n, "v"))
            .and_then(|n| n.text())
            .and_then(|s| s.parse::<f64>().ok())
            .filter(|v| v.is_finite())
            && (numbers.len() >= 500_000 || numbers.insert(key, value).is_some())
        {
            return None;
        }
    }
    let mut budget = CELL_BUDGET;
    for job in jobs {
        let values = job.evaluate(&numbers, &mut budget)?;
        let (rows, cols) = shape(job.area)?;
        budget = budget.checked_sub(rows * cols)?;
        for r in 0..rows {
            let row = if values.len() == 1 { 0 } else { r };
            for c in 0..cols {
                let col = if values[0].len() == 1 { 0 } else { c };
                let result = match values.get(row).and_then(|line| line.get(col)) {
                    Some(&n) if n == 0. || n.is_normal() => Cached::Number(n),
                    Some(_) => return None,
                    None => Cached::Padding,
                };
                cache.insert(job.area.0.offset(r, c).ok()?.a1(), result);
            }
        }
    }
    Some(cache)
}
