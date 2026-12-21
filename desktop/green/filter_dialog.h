#pragma once
#include "navigation.h"
#include <QtWidgets>

// Keep worksheet strings separate from display labels. In particular a date
// is compared using its serial number and a blank is not the text "(Пустые)".
class FilterDialog final : public QDialog {
    QLineEdit *search = new QLineEdit;
    QCheckBox *all = new QCheckBox("Выбрать всё");
    QListWidget *list = new QListWidget;
    QLabel *counter = new QLabel;
    QPushButton *only = new QPushButton("Только найденные");
    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    int checked = 0;
    void updateSelection() {
        checked = 0;
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->checkState() == Qt::Checked)
                ++checked;
        all->setCheckState(!checked ? Qt::Unchecked : checked == list->count() ? Qt::Checked : Qt::PartiallyChecked);
        counter->setText(QString("Выбрано %1 из %2").arg(checked).arg(list->count()));
        buttons->button(QDialogButtonBox::Ok)->setEnabled(checked > 0);
    }
    void select(bool state, bool visibleOnly = false) {
        QSignalBlocker guard(list);
        for (int i = 0; i < list->count(); ++i) {
            auto item = list->item(i);
            item->setCheckState(state && (!visibleOnly || !item->isHidden()) ? Qt::Checked : Qt::Unchecked);
        }
        updateSelection();
    }

public:
    FilterDialog(QWidget *parent, QString title, QVector<SheetIndex::Choice> choices, const Obj &active)
        : QDialog(parent) {
        setWindowTitle("Фильтр — " + title);
        resize(385, 435);
        auto box = new QVBoxLayout(this);
        search->setPlaceholderText("Поиск по значениям");
        search->setClearButtonEnabled(true);
        box->addWidget(search);
        auto options = new QHBoxLayout;
        options->addWidget(all);
        options->addStretch();
        options->addWidget(only);
        box->addLayout(options);
        only->setEnabled(false);
        only->setAutoDefault(false);
        list->setUniformItemSizes(true);
        list->setSelectionMode(QAbstractItemView::SingleSelection);
        QSet<QString> selected;
        QSet<double> numbers;
        for (auto v : active["values"].toArray()) {
            const auto value = v.toString();
            selected.insert(value.toLower());
            bool ok;
            const auto n = value.toDouble(&ok);
            if (ok)
                numbers.insert(n);
        }
        if (active["blank"].toBool())
            selected.insert(QString());
        QSet<QString> present;
        for (const auto &choice : choices)
            present.insert(choice.raw.toLower());
        // Retain criteria imported from an older revision of the sheet.
        for (auto v : active["values"].toArray())
            if (!present.contains(v.toString().toLower()))
                choices.append(SheetIndex::Choice{v.toString(), v.toString() + " (нет на листе)"});
        if (active["blank"].toBool() && !present.contains(QString()))
            choices.append(SheetIndex::Choice{{}, "(Пустые)"});
        for (const auto &choice : choices) {
            auto item = new QListWidgetItem(choice.label, list);
            item->setData(Qt::UserRole, choice.raw);
            if (choice.label != choice.raw)
                item->setToolTip(Qt::convertFromPlainText(choice.raw));
            bool numeric;
            auto n = choice.raw.toDouble(&numeric);
            bool on = active.isEmpty() || selected.contains(choice.raw.toLower()) ||
                      (choice.number && numeric && numbers.contains(n));
            item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
        }
        box->addWidget(list, 1);
        box->addWidget(counter);
        box->addWidget(buttons);
        buttons->button(QDialogButtonBox::Ok)->setText("Применить");
        buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
        connect(search, &QLineEdit::textChanged, this, [this](const QString &term) {
            int found = 0;
            list->setUpdatesEnabled(false);
            for (int i = 0; i < list->count(); ++i) {
                auto item = list->item(i);
                bool hit = item->text().contains(term, Qt::CaseInsensitive) ||
                           item->data(Qt::UserRole).toString().contains(term, Qt::CaseInsensitive);
                item->setHidden(!hit);
                found += hit;
            }
            list->setUpdatesEnabled(true);
            only->setEnabled(found && !term.isEmpty());
            buttons->button(QDialogButtonBox::Ok)->setDefault(term.isEmpty());
            only->setDefault(only->isEnabled());
        });
        connect(only, &QPushButton::clicked, this, [this] {
            select(true, true);
            search->clear();
        });
        connect(all, &QCheckBox::clicked, this, [this] { select(checked < list->count()); });
        connect(list, &QListWidget::itemChanged, this, [this] { updateSelection(); });
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        updateSelection();
        search->setFocus();
    }

    Obj criterion(int column) const {
        if (checked == list->count())
            return {};
        bool blank = false;
        Array values;
        for (int i = 0; i < list->count(); ++i) {
            auto item = list->item(i);
            if (item->checkState() == Qt::Checked) {
                const auto raw = item->data(Qt::UserRole).toString();
                if (raw.isEmpty())
                    blank = true;
                else
                    values.append(raw);
            }
        }
        return {{"column", column + 1}, {"values", values}, {"blank", blank}};
    }
};
