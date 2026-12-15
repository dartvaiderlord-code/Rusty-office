//! Run with cargo run --example native -- /path/to/output-directory
use rusty_office::{
    Result, Session,
    excel::{Edit, Value},
    rust_xlsxwriter::{Chart, ChartType, Format, Workbook},
};
use std::path::PathBuf;

fn main() -> Result<()> {
    let dir = PathBuf::from(std::env::args_os().nth(1).unwrap_or_else(|| ".".into()));
    let mut wb = Workbook::new();
    let sheet = wb.add_worksheet().set_name("Заказы")?;
    let header = Format::new()
        .set_bold()
        .set_font_color("FFFFFF")
        .set_background_color("174860");
    sheet
        .set_freeze_panes(1, 0)?
        .set_landscape()
        .set_paper_size(9)
        .set_print_fit_to_pages(1, 1)
        .set_print_area(0, 0, 17, 11)?
        .set_column_width(0, 20)?
        .set_column_width(1, 16)?;
    sheet
        .write_with_format(0, 0, "Месяц", &header)?
        .write_with_format(0, 1, "Заказы", &header)?;
    sheet
        .write(1, 0, "Январь")?
        .write(2, 0, "Февраль")?
        .write(3, 0, "Март")?;
    sheet
        .write(4, 0, "Итого")?
        .write_formula(4, 1, "=SUM(B2:B4)")?;
    let mut chart = Chart::new(ChartType::Column);
    chart.title().set_name("Заказы по месяцам");
    chart
        .add_series()
        .set_name("Заказы")
        .set_categories(("Заказы", 1, 0, 3, 0))
        .set_values(("Заказы", 1, 1, 3, 1));
    sheet.insert_chart(1, 3, &chart)?;
    let mut book = Session::from_workbook(&mut wb)?;
    book.edit_excel(&[Edit {
        sheet: "Заказы".into(),
        at: "B2".into(),
        values: [125., 178., 213.]
            .into_iter()
            .map(|n| vec![Value::Number(n)])
            .collect(),
    }])?;
    let total = book
        .workbook()?
        .get_value("Заказы", 5, 2)
        .expect("computed total");
    book.save(dir.join("orders.xlsx"))?;
    let mut letter = Session::new_word()?;
    letter.edit_word(|d| {
        d.add_paragraph("Сводка за квартал").style("Heading1");
        d.add_paragraph("Всего заказов: ")
            .add_run(&total.to_string())
            .bold(true);
        d.try_set_footer("Отдел продаж")?;
        Ok(())
    })?;
    letter.save(dir.join("report.docx"))?;
    Ok(())
}
