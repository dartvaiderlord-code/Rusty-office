//! Reproducible, in-memory smoke benchmark, including serialization on commit.
use rusty_office::{
    Result, Session,
    excel::{self, Edit, Value},
    rust_xlsxwriter::Workbook,
};
use std::hint::black_box;
use std::time::Instant;

fn main() -> Result<()> {
    let n = std::env::args()
        .nth(1)
        .map(|s| s.parse::<u32>().expect("row count"))
        .unwrap_or(10_000);
    assert!((1..=100_000).contains(&n));
    let mut wb = Workbook::new();
    let sheet = wb.add_worksheet();
    for row in 0..n {
        sheet.write_number(row, 0, (row + 1) as f64)?;
        sheet.write_formula(row, 1, format!("=A{}*2", row + 1).as_str())?;
    }
    let bytes = wb.save_to_buffer()?;
    let now = Instant::now();
    let mut doc = Session::from_bytes(bytes)?;
    let opened = now.elapsed();
    let now = Instant::now();
    let edits = vec![Edit {
        sheet: "Sheet1".into(),
        at: "A1".into(),
        values: (0..n)
            .map(|i| vec![Value::Number((i + 2) as f64)])
            .collect(),
    }];
    let report = doc.edit_excel(&edits)?;
    assert_eq!(report.errors, 0);
    assert_eq!(report.formulas, n as usize);
    let edited = now.elapsed();
    let now = Instant::now();
    for _ in 0..100 {
        black_box(excel::range(doc.workbook()?, "Sheet1", "A1", 40, 10)?);
    }
    let queries = now.elapsed();
    let mut reopened = Session::from_bytes(doc.snapshot())?;
    let last = excel::range(reopened.workbook()?, "Sheet1", &format!("B{n}"), 1, 1)?;
    assert_eq!(last[0][0]["value"].as_f64(), Some(2. * (n + 1) as f64));
    let now = Instant::now();
    let mut word = Session::new_word()?;
    let edits: Vec<_> = (0..1000)
        .map(|i| rusty_office::word::Edit::Paragraph {
            text: format!("Пункт {i}. Поставка товаров и услуг."),
            style: None,
            align: None,
            new_page: false,
            font: Default::default(),
        })
        .collect();
    word.edit_paragraphs(&edits)?;
    let writing = now.elapsed();
    let now = Instant::now();
    let mut saved = Session::from_bytes(word.snapshot())?;
    assert_eq!(saved.word()?.paragraph_count(), 1000);
    println!(
        "xlsx rows={n} open+calculate={opened:?} batch+calculate+serialize={edited:?} 100_viewports={queries:?}"
    );
    println!(
        "docx paragraphs=1000 create+serialize={writing:?} reopen={:?}",
        now.elapsed()
    );
    Ok(())
}
