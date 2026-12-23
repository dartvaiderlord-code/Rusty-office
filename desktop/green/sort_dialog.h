#pragma once
#include "navigation.h"
#include <QtWidgets>

class SortDialog final : public QDialog {
    const SheetIndex &index;
    QLineEdit *range = new QLineEdit;
    QCheckBox *header = new QCheckBox("Первая строка содержит заголовки");
    QCheckBox *matchCase = new QCheckBox("Учитывать регистр");
    QCheckBox *partial = new QCheckBox("Сортировать только указанные столбцы");
    QPushButton *expand = new QPushButton, *add = new QPushButton("Добавить уровень");
    QTableWidget *levels = new QTableWidget(0, 3);
    QStandardItemModel *columns = new QStandardItemModel(this);
    QLabel *description = new QLabel, *warning = new QLabel;
    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QRect extended;
    bool valid = false, refreshing = false;

    QComboBox *selector(int row, int field) const {
        return static_cast<QComboBox *>(levels->cellWidget(row, field));
    }
    int unusedColumn() const {
        QSet<int> used;
        for (int r = 0; r < levels->rowCount(); ++r)
            used.insert(selector(r, 0)->currentIndex());
        for (int c = 0; c < columns->rowCount(); ++c)
            if (!used.contains(c))
                return c;
        return -1;
    }
    void enableSort() {
        if (refreshing)
            return;
        QSet<int> seen;
        QString error;
        for (int r = 0; r < levels->rowCount(); ++r) {
            const int c = selector(r, 0)->currentIndex();
            if (c < 0)
                error = "Выберите столбец для каждого уровня.";
            else if (seen.contains(c))
                error = "Выберите разные столбцы для всех уровней.";
            seen.insert(c);
        }
        warning->setText(error);
        warning->setVisible(valid && !error.isEmpty());
        add->setEnabled(valid && levels->rowCount() < 64 && unusedColumn() >= 0);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(
            valid && error.isEmpty() && (partial->isHidden() || partial->isChecked()));
    }
    void updateLevels() {
        const int count = levels->rowCount();
        for (int r = 0; r < count; ++r) {
            const QString suffix = r == 0 ? QString() : QString::number(r + 1);
            selector(r, 0)->setObjectName("sortColumn" + suffix);
            selector(r, 1)->setObjectName("sortOrder" + suffix);
            auto controls = levels->cellWidget(r, 2);
            controls->findChild<QToolButton *>("sortUp")->setEnabled(r > 0);
            controls->findChild<QToolButton *>("sortDown")->setEnabled(r + 1 < count);
            controls->findChild<QToolButton *>("sortRemove")->setEnabled(count > 1);
        }
        levels->setFixedHeight(levels->horizontalHeader()->sizeHint().height()
                               + levels->verticalHeader()->defaultSectionSize() * qMin(count, 5)
                               + 2 * levels->frameWidth());
        enableSort();
    }
    void addLevel(int column, bool reverse) {
        const int row = levels->rowCount();
        levels->insertRow(row);
        auto key = new QComboBox;
        key->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        key->setMinimumContentsLength(12);
        // Share one model, including on sheets that extend all the way to XFD.
        key->setModel(columns);
        key->setProperty("preferred", column);
        key->setCurrentIndex(key->findData(column));
        levels->setCellWidget(row, 0, key);
        auto order = new QComboBox;
        order->addItems({"По возрастанию", "По убыванию"});
        order->setCurrentIndex(int(reverse));
        levels->setCellWidget(row, 1, order);
        auto controls = new QWidget;
        auto group = new QHBoxLayout(controls);
        group->setContentsMargins(2, 0, 2, 0);
        group->setSpacing(2);
        levels->setCellWidget(row, 2, controls);
        auto action = [=](const QString &name, const QString &title, const QString &tip, int step) {
            auto button = new QToolButton;
            button->setObjectName(name);
            button->setText(title);
            button->setToolTip(tip);
            button->setAccessibleName(tip);
            group->addWidget(button);
            connect(button, &QToolButton::clicked, this, [this, controls, step] {
                for (int r = 0; r < levels->rowCount(); ++r) {
                    if (levels->cellWidget(r, 2) != controls)
                        continue;
                    if (step == 0) {
                        levels->removeRow(r);
                        updateLevels();
                    } else {
                        const int target = r + step;
                        for (int field = 0; field < 2; ++field) {
                            auto a = selector(r, field), b = selector(target, field);
                            auto old = a->currentIndex();
                            auto preferred = a->property("preferred");
                            a->setCurrentIndex(b->currentIndex());
                            a->setProperty("preferred", b->property("preferred"));
                            b->setCurrentIndex(old);
                            b->setProperty("preferred", preferred);
                        }
                        levels->setCurrentCell(target, 0);
                    }
                    break;
                }
            });
        };
        action("sortUp", "↑", "Повысить приоритет", -1);
        action("sortDown", "↓", "Понизить приоритет", 1);
        action("sortRemove", "×", "Удалить уровень", 0);
        connect(key, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, key](int i) {
            if (refreshing || i < 0)
                return;
            key->setProperty("preferred", key->currentData());
            enableSort();
        });
        levels->setColumnWidth(1, order->sizeHint().width() + 10);
        levels->setColumnWidth(2, controls->sizeHint().width() + 8);
        levels->verticalHeader()->setDefaultSectionSize(qMax(key->sizeHint().height(), controls->sizeHint().height()) + 6);
        updateLevels();
        levels->setCurrentCell(row, 0);
        levels->scrollToBottom();
    }
    void refresh() {
        const auto bounds = area();
        const int rows = bounds.height() - int(header->isChecked());
        valid = false;
        refreshing = true;
        partial->setChecked(false);
        partial->hide();
        expand->hide();
        columns->clear();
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
                auto item = new QStandardItem(title);
                item->setData(c, Qt::UserRole);
                columns->appendRow(item);
            }
            for (int r = 0; r < levels->rowCount(); ++r) {
                auto key = selector(r, 0);
                int c = key->property("preferred").toInt();
                if (levels->rowCount() == 1)
                    c = qBound(bounds.left(), c, bounds.right());
                key->setCurrentIndex(c >= bounds.left() && c <= bounds.right() ? c - bounds.left() : -1);
            }
            extended = index.expandColumns(bounds);
            if (extended != bounds) {
                description->setText("Рядом есть данные. Если отсортировать лишь часть столбцов, "
                                     "значения в одной строке могут оказаться из разных записей.");
                expand->setText("Расширить до " + reference(extended));
                expand->show();
                partial->show();
            } else {
                description->setText(QString("Строк для сортировки — %1. При совпадении значений "
                                             "применяется следующий уровень. Пустые ячейки остаются в конце.").arg(rows));
            }
            valid = true;
        }
        refreshing = false;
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
    int column() const { return selector(0, 0)->currentData().toInt(); }
    bool hasHeader() const { return header->isChecked(); }
    bool descending() const { return selector(0, 1)->currentIndex() == 1; }
    bool caseSensitive() const { return matchCase->isChecked(); }
    Array thenBy() const {
        Array result;
        for (int r = 1; r < levels->rowCount(); ++r)
            result.append(Obj{{"column", selector(r, 0)->currentData().toInt() + 1},
                              {"descending", selector(r, 1)->currentIndex() == 1}});
        return result;
    }

    SortDialog(QWidget *parent, const SheetIndex &source, QRect bounds, int column, bool reverse)
        : QDialog(parent), index(source) {
        setWindowTitle("Сортировка диапазона");
        setMinimumWidth(550);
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
        matchCase->setObjectName("sortCase");
        auto flags = new QHBoxLayout;
        flags->addWidget(header);
        flags->addWidget(matchCase);
        box->addLayout(flags);
        levels->setObjectName("sortLevels");
        levels->setHorizontalHeaderLabels({"Столбец", "Порядок", "Уровень"});
        levels->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        levels->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        levels->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        levels->setSelectionMode(QAbstractItemView::NoSelection);
        levels->setShowGrid(false);
        box->addWidget(levels);
        add->setObjectName("sortAdd");
        add->setAutoDefault(false);
        box->addWidget(add, 0, Qt::AlignLeft);
        warning->setWordWrap(true);
        box->addWidget(warning);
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
        connect(add, &QPushButton::clicked, this, [this] {
            auto c = unusedColumn();
            if (c >= 0)
                addLevel(columns->index(c, 0).data(Qt::UserRole).toInt(), false);
        });
        connect(expand, &QPushButton::clicked, this, [this] { range->setText(reference(extended)); });
        connect(partial, &QCheckBox::toggled, this, [this] { enableSort(); });
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        addLevel(column, reverse);
        refresh();
    }
};
