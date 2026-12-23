#pragma once
#include "excel_table_dialog.h"

// A table appearance for a range, without creating an Excel ListObject.
class TableFormatDialog : public QDialog {
    struct Scheme {
        QString name, accent, stripe;
    };
    const QVector<Scheme> schemes{
        {"Хвоя", "10654E", "DDF1E8"}, {"Океан", "156489", "DEEFF8"},
        {"Индиго", "394888", "E6E9FB"}, {"Ирис", "6F4788", "F0E7F7"},
        {"Вишня", "983B59", "F9E4EC"}, {"Терракота", "A24628", "FBE9DF"},
        {"Олива", "52692A", "E9F0D8"}, {"Графит", "3B4B5E", "E6EBF0"}};
    Cells *cells;
    QButtonGroup *swatches = new QButtonGroup(this);
    QLineEdit *range = new QLineEdit;
    QCheckBox *header = new QCheckBox("Строка заголовков");
    QCheckBox *bands = new QCheckBox("Чередовать строки");
    QTableWidget *sample = new QTableWidget;
    QLabel *status = new QLabel;
    QPushButton *apply = nullptr;

    QColor background(int row, int style) const {
        if (row == 0 && header->isChecked())
            return QColor("#" + schemes[style].accent);
        if (bands->isChecked() && (row - int(header->isChecked())) % 2 == 0)
            return QColor("#" + schemes[style].stripe);
        return Qt::white;
    }
    void render() {
        for (int i = 0; i < schemes.size(); ++i) {
            QPixmap image(98, 48);
            image.fill("#C6D3DD");
            QPainter p(&image);
            for (int row = 0; row < 5; ++row)
                for (int col = 0; col < 3; ++col)
                    p.fillRect(1 + col * 32, 1 + row * 9, 31, 8, background(row, i));
            p.end();
            swatches->button(i)->setIcon(QIcon(image));
        }
        auto area = bounds();
        const qint64 count = qint64(area.width()) * area.height();
        QString error;
        if (!area.isValid())
            error = "Укажите диапазон на текущем листе, например A1:D9.";
        else if (count > 100000)
            error = "Выберите до 100 000 ячеек.";
        else if (!header->isChecked() && !bands->isChecked())
            error = "Включите строку заголовков или чередование строк.";
        for (const auto merge : cells->sheet.layout["merges"].toArray()) {
            const auto pair = merge.toString().split(':');
            if (pair.size() == 2 && area.intersects(QRect(position(pair.first()), position(pair.last()))))
                error = "Перед оформлением разделите объединённые ячейки.";
        }
        for (const auto &table : cells->sheet.tables.objects)
            if (area.intersects(table.area))
                error = "Выделите ячейку внутри таблицы Excel и нажмите Ctrl+T для изменения её стиля.";
        apply->setEnabled(error.isEmpty());
        status->setText(error.isEmpty() ? QString("Образец из диапазона %1  ·  %2 × %3")
                                              .arg(SortDialog::reference(area)).arg(area.height()).arg(area.width())
                                        : error);
        status->setStyleSheet(error.isEmpty() ? "color:#40566b;" : "color:#a63632;");
        sample->clearContents();
        if (!error.isEmpty())
            return;
        sample->setColumnCount(qMin(4, area.width()));
        sample->setRowCount(qMin(5, area.height()));
        for (int r = 0; r < sample->rowCount(); ++r)
            for (int c = 0; c < sample->columnCount(); ++c) {
                const auto idx = cells->index(area.top() + r, area.left() + c);
                auto item = new QTableWidgetItem(idx.data().toString().left(160));
                const bool heading = r == 0 && header->isChecked();
                auto font = item->font();
                font.setBold(heading);
                item->setFont(font);
                item->setBackground(background(r, swatches->checkedId()));
                item->setForeground(heading ? Qt::white : QColor("#243343"));
                item->setTextAlignment(idx.data(Qt::TextAlignmentRole).toInt());
                sample->setItem(r, c, item);
            }
    }

public:
    TableFormatDialog(QWidget *owner, Cells *model, QRect area) : QDialog(owner), cells(model) {
        setObjectName("tableFormatDialog");
        setWindowTitle("Форматировать как таблицу");
        auto layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 16, 18, 16);
        layout->setSpacing(10);
        auto line = new QHBoxLayout;
        range->setObjectName("tableRange");
        range->setAccessibleName("Диапазон");
        range->setPlaceholderText("A1:D9");
        if (area.isValid())
            range->setText(SortDialog::reference(area));
        header->setObjectName("tableHeader");
        header->setChecked(true);
        bands->setObjectName("tableBands");
        bands->setChecked(true);
        line->addWidget(new QLabel("Диапазон"));
        line->addWidget(range, 1);
        line->addWidget(header);
        line->addWidget(bands);
        layout->addLayout(line);
        auto palette = new QGridLayout;
        for (int i = 0; i < schemes.size(); ++i) {
            auto item = new QToolButton;
            item->setObjectName("tableStyle" + QString::number(i));
            item->setText(schemes[i].name);
            item->setCheckable(true);
            item->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            item->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            item->setIconSize(QSize(98, 48));
            item->setStyleSheet("QToolButton {padding:7px;background:white;border:1px solid #dae1e8;}"
                                "QToolButton:hover {border-color:#549578;}"
                                "QToolButton:checked {background:#E4F2ED;border:2px solid #107354;padding:6px;}");
            swatches->addButton(item, i);
            item->setChecked(i == 0);
            connect(item, &QToolButton::clicked, this, [this] { render(); });
            palette->addWidget(item, i / 4, i % 4);
        }
        layout->addLayout(palette);
        layout->addWidget(status);
        sample->setObjectName("tablePreview");
        sample->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        sample->verticalHeader()->setDefaultSectionSize(26);
        sample->verticalHeader()->hide();
        sample->horizontalHeader()->hide();
        sample->setFixedHeight(134);
        sample->setShowGrid(false);
        sample->setEditTriggers(QAbstractItemView::NoEditTriggers);
        sample->setSelectionMode(QAbstractItemView::NoSelection);
        sample->setFocusPolicy(Qt::NoFocus);
        sample->setStyleSheet("QTableWidget {background:white;border:1px solid #d5dde6;}"
                              "QTableWidget::item {padding:0 6px;}");
        layout->addWidget(sample);
        auto note = new QLabel("Изменятся заливка диапазона и шрифт заголовков. Числовые форматы сохранятся. "
                               "Диапазон останется обычным, без автоматического расширения и фильтра.");
        note->setWordWrap(true);
        layout->addWidget(note);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
        apply = buttons->addButton("Применить", QDialogButtonBox::AcceptRole);
        apply->setDefault(true);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(header, &QCheckBox::toggled, this, [this] { render(); });
        connect(bands, &QCheckBox::toggled, this, [this] { render(); });
        connect(range, &QLineEdit::textChanged, this, [this] { render(); });
        resize(620, sizeHint().height());
        render();
    }

    QRect bounds() const {
        const auto parts = range->text().split(':');
        auto a = position(parts.first()), b = position(parts.last());
        if (parts.size() != 2 || a.x() < 0 || b.x() < a.x() || b.y() < a.y())
            return {};
        return QRect(a, b);
    }
    Obj command() const {
        const auto &style = schemes[swatches->checkedId()];
        return {{"action", "table_style"}, {"range", SortDialog::reference(bounds())},
                {"header", header->isChecked()}, {"bands", bands->isChecked()},
                {"accent", style.accent}, {"stripe", style.stripe}};
    }
};

void Green::formatTable() {
    if (cells->locked || !commitPending())
        return;
    if (cells->sheet.layout["tables"].isNull())
        throw QString("Не удалось определить границы таблиц Excel. Проверьте структуру книги.");
    const auto selected = selection();
    if (const auto table = cells->sheet.tables.at(selected.top(), selected.left())) {
        if (!table->contains(selected.bottom(), selected.right()))
            throw QString("Выберите ячейки внутри одной таблицы Excel.");
        ExcelTableDialog dialog(this, cells, *table);
        if (dialog.exec() == QDialog::Accepted)
            layoutCommand(dialog.command());
        grid->setFocus();
        return;
    }
    TableFormatDialog dialog(this, cells, dataArea());
    if (dialog.exec() != QDialog::Accepted)
        return;
    const auto area = dialog.bounds();
    layoutCommand(dialog.command());
    grid->setCurrentIndex(cells->index(area.top(), area.left()));
    grid->selectionModel()->select(QItemSelection(grid->currentIndex(), cells->index(area.bottom(), area.right())),
                                   QItemSelectionModel::ClearAndSelect);
}
