#pragma once
#include "navigation.h"
#include <QtWidgets>

inline Obj pivotDialog(QWidget *parent, const QString &sheet, const QRect &range, const QStringList &names,
                       const QStringList &headers) {
    if (!range.isValid() || range.width() < 2 || range.width() > 64 || range.height() < 2 ||
        range.height() > 10001 || qint64(range.height()) * range.width() > 100000 ||
        headers.size() != range.width()) {
        QMessageBox::information(parent, "Сводная таблица",
                                 "Выделите от 2 до 64 столбцов с заголовками и хотя бы одну строку данных. "
                                 "Допустимо до 10 000 строк данных и до 100 000 ячеек в выделении.");
        return {};
    }
    const auto source = address(range.top(), range.left()) + ":" + address(range.bottom(), range.right());
    QDialog dialog(parent);
    dialog.setWindowTitle("Создать сводную таблицу");
    dialog.setMinimumWidth(420);
    auto layout = new QVBoxLayout(&dialog);
    auto form = new QFormLayout;
    layout->addLayout(form);
    auto origin = new QLabel;
    origin->setTextFormat(Qt::PlainText);
    origin->setText(sheet + "!" + source);
    form->addRow("Источник", origin);
    auto field = [&](const QString &title, const QString &name) {
        auto box = new QComboBox;
        box->setObjectName(name);
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(25);
        form->addRow(title, box);
        return box;
    };
    auto row = field("Строки", "pivotRow");
    auto column = field("Столбцы", "pivotColumn");
    auto value = field("Значения", "pivotValue");
    auto function = field("Вычисление", "pivotFunction");
    column->addItem("Нет", 0);
    for (int i = 0; i < headers.size(); ++i) {
        const auto c = range.left() + i;
        for (auto box : {row, column, value})
            box->addItem(columnName(c) + " — " + headers[i], c + 1);
    }
    column->setCurrentIndex(range.width() >= 3 ? 2 : 0);
    value->setCurrentIndex(range.width() - 1);
    function->addItem("Сумма", "sum");
    function->addItem("Количество непустых", "count");
    function->addItem("Среднее", "average");
    auto target = new QLineEdit;
    target->setObjectName("pivotTarget");
    target->setMaxLength(31);
    int number = 1;
    QString suggestion;
    do {
        suggestion = QString("Сводная%1").arg(number++);
    } while (names.contains(suggestion, Qt::CaseInsensitive));
    target->setText(suggestion);
    form->addRow("Новый лист", target);
    auto hint = new QLabel;
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Создать");
    buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
    layout->addWidget(buttons);
    auto validate = [&]() {
        auto name = target->text().trimmed();
        auto r = row->currentData().toInt(), c = column->currentData().toInt(), v = value->currentData().toInt();
        QString error;
        if (name.isEmpty() || name.contains(QRegularExpression(R"([\\/:?*\[\]])")) ||
            name.startsWith(QChar('\'')) || name.endsWith(QChar('\'')))
            error = "Введите допустимое имя листа.";
        else if (names.contains(name, Qt::CaseInsensitive))
            error = "Такой лист уже существует. Выберите другое имя.";
        else if (r == c || r == v || c == v)
            error = "Для строк, столбцов и значений нужны разные поля.";
        buttons->button(QDialogButtonBox::Ok)->setEnabled(error.isEmpty());
        hint->setText(error.isEmpty() ? "Первая строка содержит заголовки. Итоги появятся на новом листе." : error);
    };
    for (auto box : {row, column, value})
        QObject::connect(box, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, validate);
    QObject::connect(target, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    validate();
    if (dialog.exec() != QDialog::Accepted)
        return {};
    Obj result{{"sheet", sheet}, {"range", source}, {"target", target->text().trimmed()},
               {"row", row->currentData().toInt()}, {"value", value->currentData().toInt()},
               {"function", function->currentData().toString()}};
    if (int col = column->currentData().toInt())
        result["column"] = col;
    return result;
}
