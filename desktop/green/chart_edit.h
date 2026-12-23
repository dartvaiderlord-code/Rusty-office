#pragma once
#include "charts.h"
#include "sheet.h"

namespace SheetCharts {
inline Obj edit(QWidget *parent, Worker &worker, const QString &sheet, const QString &range) {
    QVector<Chart> charts;
    worker.run([&](Engine &e) { charts = read(e, sheet); });

    QDialog dialog(parent);
    dialog.setWindowTitle("Диаграммы — " + sheet);
    auto layout = new QVBoxLayout(&dialog);
    auto fields = new QFormLayout;
    layout->addLayout(fields);
    auto target = new QComboBox;
    target->addItem("Новая диаграмма");
    for (const auto &chart : charts)
        target->addItem(QString("%1. %2").arg(target->count()).arg(chart.title.left(80)));
    fields->addRow("Диаграмма", target);
    auto kind = new QComboBox;
    kind->addItem("Гистограмма с группировкой", "column");
    kind->addItem("Линейчатая с группировкой", "bar");
    kind->addItem("График", "line");
    kind->addItem("Круговая", "pie");
    fields->addRow("Тип", kind);
    auto title = new QLineEdit;
    title->setMaxLength(255);
    title->setPlaceholderText("Без заголовка");
    fields->addRow("Заголовок", title);
    auto source = new QLineEdit(range);
    source->setPlaceholderText("A1:C12");
    fields->addRow("Данные на этом листе", source);
    auto last = position(range.section(':', -1));
    auto first = position(range.section(':', 0, 0));
    auto anchor = new QLineEdit(first.x() >= 0 && last.x() >= 0 && last.x() + 2 < Columns
                                    ? address(first.y(), last.x() + 2)
                                    : "D2");
    fields->addRow("Верхний левый угол", anchor);
    auto hint = new QLabel("Первая строка содержит имена рядов, первый столбец — подписи категорий. "
                           "В остальных столбцах укажите числа. Для круговой диаграммы нужен один ряд.");
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto note = new QLabel;
    note->setWordWrap(true);
    note->setTextFormat(Qt::PlainText);
    layout->addWidget(note);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto save = buttons->button(QDialogButtonBox::Ok);
    auto remove = buttons->addButton("Удалить", QDialogButtonBox::DestructiveRole);
    layout->addWidget(buttons);
    dialog.setMinimumWidth(485);

    auto select = [&](int n) {
        const bool insert = n == 0;
        const bool scatter = !insert && charts[n - 1].type == Chart::Scatter;
        const bool supported = insert || (!scatter && charts[n - 1].problem.isEmpty());
        kind->setEnabled(supported);
        title->setEnabled(supported);
        source->setEnabled(supported);
        anchor->setEnabled(insert);
        remove->setVisible(!insert);
        remove->setEnabled(supported);
        save->setEnabled(supported && (!insert || charts.size() < 32));
        save->setText(insert ? "Вставить" : "Заменить");
        title->setText(insert ? QString() : charts[n - 1].title);
        kind->setCurrentIndex(insert ? 0 : qMax(0, int(charts[n - 1].type) - 1));
        source->setText(range);
        if (scatter)
            note->setText("Точечная диаграмма доступна для просмотра через «Вид → Диаграммы».");
        else if (!supported)
            note->setText(charts[n - 1].problem);
        else if (insert)
            note->setText(charts.size() >= 32 ? "На листе уже 32 диаграммы." : "");
        else
            note->setText("При замене источником станет указанный диапазон. "
                          "Размер и положение сохранятся, оформление будет сброшено.");
    };
    QObject::connect(target, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, select);
    select(0);
    Obj spec;
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] {
        int index = target->currentIndex() - 1;
        if (index >= 0 && QMessageBox::question(&dialog, "Удалить диаграмму?",
                    "Данные на листе сохранятся.", QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No) == QMessageBox::Yes) {
            spec = {{"action", "delete"}, {"index", index}};
            dialog.accept();
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        int index = target->currentIndex() - 1;
        auto parts = source->text().split(':');
        auto from = position(parts.first()), to = position(parts.last());
        const int rows = to.y() - from.y() + 1, cols = to.x() - from.x() + 1;
        if (parts.size() != 2 || from.x() < 0 || rows < 2 || rows > 8193 ||
            cols < 2 || cols > 25 || rows * cols > 100000 ||
            (kind->currentData().toString() == "pie" && cols != 2)) {
            QMessageBox::warning(&dialog, "Проверьте диапазон",
                "Укажите от 2 до 8193 строк и от 2 до 25 столбцов, например A1:B8. "
                "До 100 000 ячеек. Для круговой диаграммы укажите два столбца.");
            source->setFocus();
            return;
        }
        auto corner = position(anchor->text());
        if (index < 0 && corner.x() < 0) {
            QMessageBox::warning(&dialog, "Проверьте положение", "Укажите одну ячейку, например D2.");
            anchor->setFocus();
            return;
        }
        spec = {{"action", index < 0 ? "create" : "replace"}, {"title", title->text().trimmed()},
                {"kind", kind->currentData().toString()},
                {"range", address(from.y(), from.x()) + ":" + address(to.y(), to.x())}};
        if (index < 0)
            spec.insert("anchor", address(corner.y(), corner.x()));
        else
            spec.insert("index", index);
        dialog.accept();
    });
    if (dialog.exec() != QDialog::Accepted || spec.isEmpty())
        return {};
    return {{"op", "edit_chart"}, {"sheet", sheet}, {"chart", spec}};
}
} // namespace SheetCharts

#ifdef OFFICE_TEST
inline void checkChartEditing() {
    Engine book;
    book.file({{"op", "new_excel"}, {"sheets", Array{"Orders"}}});
    Obj edit{{"sheet", "Orders"}, {"at", "A1"},
             {"values", Array{Array{"Name", "Units"}, Array{"A", 5}, Array{"B", 7}}}};
    book.request({{"op", "excel"}, {"edits", Array{edit}}});
    auto change = [&](Obj action) {
        book.request({{"op", "edit_chart"}, {"sheet", "Orders"}, {"chart", action}});
        return SheetCharts::read(book, "Orders");
    };
    auto charts = change({{"action", "create"}, {"kind", "column"}, {"title", "A & B"},
                          {"range", "A1:B3"}, {"anchor", "D2"}});
    if (charts.size() != 1 || charts[0].title != "A & B" || charts[0].count() != 2 ||
        charts[0].type != SheetCharts::Chart::Column || charts[0].series[0].values[1] != 7)
        qFatal("Chart insertion failed");
    charts = change({{"action", "replace"}, {"index", 0}, {"kind", "pie"}, {"range", "A1:B2"}});
    if (charts.size() != 1 || charts[0].type != SheetCharts::Chart::Pie || charts[0].count() != 1)
        qFatal("Chart replacement failed");
    if (!change({{"action", "delete"}, {"index", 0}}).isEmpty())
        qFatal("Chart deletion failed");
}
#endif
