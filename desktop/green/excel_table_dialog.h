#pragma once
#include "sheet.h"
#include <QtWidgets>

class ExcelTableDialog final : public QDialog {
    Cells *cells;
    const ExcelTables::Table source;
    ExcelTables::Table preview;
    QTableWidget *sample = new QTableWidget;
    QLabel *styleName = new QLabel;
    QTabBar *families = new QTabBar;
    QVector<QToolButton *> tiles;
    QMap<QString, QCheckBox *> options;
    QPushButton *apply = nullptr;
    const QStringList prefixes{"TableStyleLight", "TableStyleMedium", "TableStyleDark"};

    QIcon thumbnail(const QString &name) const {
        auto table = preview;
        table.style = cells->sheet.tables.style(name);
        table.area = QRect(0, 0, 4, 5);
        table.hiddenRows.clear();
        QPixmap pixmap(76, 35);
        pixmap.fill(Qt::white);
        QPainter p(&pixmap);
        for (int r = 0; r < 5; ++r)
            for (int c = 0; c < 4; ++c) {
                const auto part = table.appearance(r, c);
                const auto &fmt = part.values;
                QRect box(c * 19, r * 7, 19, 7);
                p.fillRect(box, QColor("#" + fmt["fill"].toString("FFFFFF")));
                QColor text("#" + fmt["color"].toString("273746"));
                text.setAlpha(fmt["bold"].toBool() ? 215 : 115);
                p.fillRect(box.adjusted(3, 3, -4, -3), text);
                const auto &lines = part.lines;
                Borders::draw(p, QLineF(box.topLeft(), box.topRight()), lines[Borders::Top], .5);
                Borders::draw(p, QLineF(box.topLeft(), box.bottomLeft()), lines[Borders::Left], .5);
                Borders::draw(p, QLineF(box.bottomLeft(), box.bottomRight()), lines[Borders::Bottom], .5);
            }
        return QIcon(pixmap);
    }

    void render() {
        for (auto it = options.cbegin(); it != options.cend(); ++it)
            preview.info.insert(it.key(), it.value()->isChecked());
        preview.style = cells->sheet.tables.style(preview.title());
        const int group = families->currentIndex();
        const int counts[] = {21, 28, 11};
        for (int i = 0; i < tiles.size(); ++i) {
            auto tile = tiles[i];
            const bool show = i < counts[group];
            tile->setVisible(show);
            if (!show)
                continue;
            const auto code = prefixes[group] + QString::number(i + 1);
            tile->setProperty("styleId", code);
            tile->setToolTip(code);
            tile->setAccessibleName(code);
            tile->setIcon(thumbnail(code));
            tile->setChecked(preview.title() == code);
        }
        styleName->setText(preview.title().isEmpty() ? "Без стиля" : preview.title());
        apply->setEnabled(source.info != preview.info);
        Sheet copy = cells->sheet;
        copy.tables.objects = {preview};
        for (int r = 0; r < sample->rowCount(); ++r)
            for (int c = 0; c < sample->columnCount(); ++c) {
                int row = source.area.top() + r, col = source.area.left() + c;
                if (r == sample->rowCount() - 1 && source.totals())
                    row = source.area.bottom();
                if (c == sample->columnCount() - 1)
                    col = source.area.right();
                const auto idx = cells->index(row, col);
                const auto fmt = copy.displayedFormat(row, col);
                auto item = new QTableWidgetItem(idx.data().toString().left(160));
                item->setFont(Cells::displayFont(fmt, 100));
                item->setBackground(QColor("#" + fmt["fill"].toString("FFFFFF")));
                item->setForeground(QColor("#" + fmt["color"].toString("233344")));
                item->setTextAlignment(idx.data(Qt::TextAlignmentRole).toInt());
                sample->setItem(r, c, item);
            }
    }

    void reset() {
        preview = source;
        for (auto it = options.cbegin(); it != options.cend(); ++it) {
            const QSignalBlocker guard(it.value());
            it.value()->setChecked(source.info[it.key()].toBool());
        }
        int group = 1;
        for (int i = 0; i < prefixes.size(); ++i)
            if (source.title().startsWith(prefixes[i]))
                group = i;
        families->setCurrentIndex(group);
        render();
    }

public:
    ExcelTableDialog(QWidget *parent, Cells *model, const ExcelTables::Table &table)
        : QDialog(parent), cells(model), source(table), preview(table) {
        setObjectName("excelTableDialog");
        setWindowTitle("Оформление таблицы Excel");
        auto layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 14, 18, 14);
        layout->setSpacing(10);
        auto heading = new QHBoxLayout;
        auto name = new QLabel(QString("%1   ·   %2").arg(source.name(), source.info["range"].toString()));
        name->setTextFormat(Qt::PlainText);
        name->setStyleSheet("font-weight:bold;font-size:17px;color:#0E5E49;");
        name->setMaximumWidth(450);
        heading->addWidget(name, 1);
        auto count = source.area.height() - int(source.header()) - int(source.totals());
        heading->addWidget(new QLabel(QString("Строк данных — %1   ·   Столбцов — %2")
                                          .arg(count).arg(source.area.width())));
        layout->addLayout(heading);
        auto line = new QHBoxLayout;
        families->setObjectName("tableStyleFamilies");
        families->addTab("Светлые");
        families->addTab("Средние");
        families->addTab("Тёмные");
        line->addWidget(families);
        line->addStretch();
        styleName->setTextFormat(Qt::PlainText);
        styleName->setMaximumWidth(300);
        styleName->setStyleSheet("font-weight:bold;color:#40566B;");
        line->addWidget(styleName);
        layout->addLayout(line);
        auto gallery = new QGridLayout;
        gallery->setSpacing(4);
        for (int i = 0; i < 28; ++i) {
            auto tile = new QToolButton;
            tile->setObjectName("excelStyle" + QString::number(i + 1));
            tile->setFixedSize(91, 47);
            tile->setIconSize(QSize(76, 35));
            tile->setCheckable(true);
            tile->setStyleSheet("QToolButton{background:white;border:1px solid #D0DBE3;border-radius:4px;}"
                                "QToolButton:hover{background:#E4F3EB;border-color:#509979;}"
                                "QToolButton:checked{background:#D8EFE6;border:2px solid #107354;}");
            connect(tile, &QToolButton::clicked, this, [this, tile] {
                preview.info.insert("style", tile->property("styleId").toString());
                render();
            });
            tiles.append(tile);
            gallery->addWidget(tile, i / 7, i % 7);
        }
        layout->addLayout(gallery);
        auto flags = new QHBoxLayout;
        auto option = [&](QString key, QString label) {
            auto box = new QCheckBox(label);
            box->setObjectName(key);
            options.insert(key, box);
            flags->addWidget(box);
            connect(box, &QCheckBox::toggled, this, [this] { render(); });
        };
        option("row_stripes", "Полосы строк");
        option("column_stripes", "Полосы столбцов");
        option("first_column", "Первый столбец");
        option("last_column", "Последний столбец");
        layout->addLayout(flags);
        sample->setObjectName("excelTablePreview");
        sample->setRowCount(qMin(6, source.area.height()));
        sample->setColumnCount(qMin(5, source.area.width()));
        sample->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        sample->verticalHeader()->setDefaultSectionSize(26);
        sample->verticalHeader()->hide();
        sample->horizontalHeader()->hide();
        sample->setShowGrid(false);
        sample->setFocusPolicy(Qt::NoFocus);
        sample->setSelectionMode(QAbstractItemView::NoSelection);
        sample->setEditTriggers(QAbstractItemView::NoEditTriggers);
        sample->setStyleSheet("QTableWidget{background:white;border:1px solid #CDD9E1;}"
                              "QTableWidget::item{padding:0 6px;}");
        sample->setFixedHeight(sample->rowCount() * 26 + 2);
        layout->addWidget(sample);
        auto note = new QLabel("Образец учитывает ручное оформление ячеек. Условное форматирование видно на листе. "
                               "Заголовки, итоги, фильтры и формулы сохранятся.");
        note->setWordWrap(true);
        layout->addWidget(note);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
        auto restore = buttons->addButton("Вернуть как было", QDialogButtonBox::ResetRole);
        restore->setAutoDefault(false);
        apply = buttons->addButton("Применить", QDialogButtonBox::AcceptRole);
        apply->setObjectName("applyTableOptions");
        apply->setDefault(true);
        layout->addWidget(buttons);
        connect(restore, &QPushButton::clicked, this, [this] { reset(); });
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(families, &QTabBar::currentChanged, this, [this] { render(); });
        reset();
        resize(722, sizeHint().height());
    }

    Obj command() const {
        Obj result{{"action", "table_options"}, {"name", source.name()}, {"range", source.info["range"]}};
        for (QString key : {"style", "first_column", "last_column", "row_stripes", "column_stripes"})
            if (source.info.value(key) != preview.info.value(key))
                result.insert(key, preview.info.value(key));
        return result;
    }
};
