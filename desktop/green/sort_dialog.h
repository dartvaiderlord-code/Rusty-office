#pragma once
#include "navigation.h"
#include <QtWidgets>

class SortDialog final : public QDialog {
    const SheetIndex &index;
    QLineEdit *range = new QLineEdit;
    QComboBox *key = new QComboBox, *order = new QComboBox;
    QCheckBox *header = new QCheckBox("Первая строка содержит заголовки");
    QCheckBox *partial = new QCheckBox("Сортировать только указанные столбцы");
    QPushButton *expand = new QPushButton;
    QLabel *description = new QLabel;
    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QRect extended;
    int preferred;
    bool valid = false;

    void enableSort() {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(valid && (partial->isHidden() || partial->isChecked()));
    }
    void refresh() {
        const auto bounds = area();
        const int rows = bounds.height() - int(header->isChecked());
        valid = false;
        partial->setChecked(false);
        partial->hide();
        expand->hide();
        QSignalBlocker block(key);
        key->clear();
        if (!bounds.isValid()) {
            description->setText("Укажите один диапазон, например B2:D15.");
        } else if (rows < 2) {
            description->setText("Выберите как минимум две строки данных.");
        } else if (qint64(rows) * bounds.width() > 100000) {
            description->setText("Выберите до 100 000 ячеек данных, без учёта заголовков.");
        } else {
            for (int c = bounds.left(); c <= bounds.right(); ++c) {
                auto title = columnName(c);
                if (header->isChecked()) {
                    auto name = index.heading(bounds.top(), c);
                    if (!name.isEmpty())
                        title += " — " + name;
                }
                key->addItem(title, c);
            }
            key->setCurrentIndex(qBound(bounds.left(), preferred, bounds.right()) - bounds.left());
            extended = index.expandColumns(bounds);
            if (extended != bounds) {
                description->setText("Рядом есть данные. Если отсортировать лишь часть столбцов, "
                                     "значения в одной строке могут оказаться из разных записей.");
                expand->setText("Расширить до " + reference(extended));
                expand->show();
                partial->show();
            } else {
                description->setText(QString("Будет отсортировано строк — %1. Значения каждой строки "
                                             "перемещаются вместе. Пустые ячейки остаются в конце.").arg(rows));
            }
            valid = true;
        }
        enableSort();
    }

public:
    static QString reference(QRect area) {
        return address(area.top(), area.left()) + ":" + address(area.bottom(), area.right());
    }
    QRect area() const {
        const auto parts = range->text().split(':');
        if (parts.size() != 2)
            return {};
        const auto a = position(parts.first()), b = position(parts.last());
        if (a.x() < 0 || b.x() < a.x() || b.y() < a.y())
            return {};
        return QRect(a, b);
    }
    int column() const { return key->currentData().toInt(); }
    bool hasHeader() const { return header->isChecked(); }
    bool descending() const { return order->currentIndex() == 1; }

    SortDialog(QWidget *parent, const SheetIndex &source, QRect bounds, int column, bool reverse)
        : QDialog(parent), index(source), preferred(column) {
        setWindowTitle("Сортировка диапазона");
        setMinimumWidth(440);
        auto box = new QVBoxLayout(this);
        auto form = new QFormLayout;
        box->addLayout(form);
        range->setObjectName("sortRange");
        range->setPlaceholderText("B2:D15");
        range->setMaxLength(40);
        if (bounds.isValid())
            range->setText(reference(bounds));
        form->addRow("Диапазон", range);
        header->setObjectName("sortHeader");
        header->setChecked(true);
        form->addRow(header);
        key->setObjectName("sortColumn");
        key->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        key->setMinimumContentsLength(22);
        form->addRow("Сортировать по", key);
        order->setObjectName("sortOrder");
        order->addItems({"По возрастанию", "По убыванию"});
        order->setCurrentIndex(int(reverse));
        form->addRow("Порядок", order);
        description->setWordWrap(true);
        description->setTextFormat(Qt::PlainText);
        box->addWidget(description);
        expand->setObjectName("sortExpand");
        expand->setAutoDefault(false);
        box->addWidget(expand);
        partial->setObjectName("sortPartial");
        box->addWidget(partial);
        buttons->button(QDialogButtonBox::Ok)->setText("Сортировать");
        buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
        box->addWidget(buttons);
        connect(range, &QLineEdit::textChanged, this, [this] { refresh(); });
        connect(header, &QCheckBox::toggled, this, [this] { refresh(); });
        connect(key, qOverload<int>(&QComboBox::currentIndexChanged), this,
                [this](int) { preferred = this->column(); });
        connect(expand, &QPushButton::clicked, this, [this] { range->setText(reference(extended)); });
        connect(partial, &QCheckBox::toggled, this, [this] { enableSort(); });
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        refresh();
    }
};
