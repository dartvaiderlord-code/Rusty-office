#include "office.h"
#include "sheet.h"

#include "grid.h"

static QString reference(const QItemSelectionRange &range) {
    return address(range.top(), range.left()) + ":" + address(range.bottom(), range.right());
}

class Green : public OfficeWindow {
    Grid *grid = new Grid;
    Cells *cells = new Cells(worker, grid);
    QLineEdit *location = new QLineEdit, *formula = new QLineEdit;
    QTabBar *sheets = new QTabBar;
    QComboBox *family = nullptr;
    QComboBox *points = new QComboBox, *numbers = new QComboBox;
    QToolButton *bold, *italic, *underline;
    QTimer stats;
    Obj info;
    QSet<int> customRows, customColumns;
    bool partial = false;
    bool formulaPending = false;
    QModelIndex formulaIndex;
    QString formulaSheet;
    QItemSelectionRange selection() const {
        auto parts = grid->selectionModel()->selection();
        if (parts.size() > 1)
            throw QString("Для этой команды выберите один прямоугольный диапазон.");
        return parts.isEmpty() ? QItemSelectionRange(grid->currentIndex()) : parts.first();
    }
    void updateInfo(const Obj &value) {
        info = value;
        undoButton->setEnabled(info["can_undo"].toBool());
        redoButton->setEnabled(info["can_redo"].toBool());
        cells->locked = info["read_only"].toBool() || cells->sheet.layout["protected"].toBool();
        formula->setReadOnly(cells->locked && !formulaPending);
        state->setText(cells->locked ? "Только чтение"
                       : partial     ? "Расчёт неполный — проверьте формулы"
                                     : "XLSX");
    }
    void updateTabs() {
        QSignalBlocker guard(sheets);
        while (sheets->count())
            sheets->removeTab(0);
        for (auto sheet : info["sheets"].toArray()) {
            auto name = sheet.toString();
            int idx = sheets->addTab(QString(name).replace("&", "&&"));
            sheets->setTabData(idx, name);
            if (name == cells->sheet.name)
                sheets->setCurrentIndex(idx);
        }
    }
    void refreshDimensions() {
        QSignalBlocker columnGuard(grid->horizontalHeader()), rowGuard(grid->verticalHeader());
        double zoom = cells->zoom / 100.;
        int width = qRound(112 * zoom), height = qRound(27 * zoom);
        grid->horizontalHeader()->setDefaultSectionSize(width);
        grid->verticalHeader()->setDefaultSectionSize(height);
        for (auto c : customColumns) {
            grid->showColumn(c);
            grid->setColumnWidth(c, width);
        }
        for (auto r : customRows) {
            grid->showRow(r);
            grid->setRowHeight(r, height);
        }
        customColumns.clear();
        customRows.clear();
        auto &layout = cells->sheet.layout;
        for (auto item : layout["columns"].toArray()) {
            auto col = item.toObject();
            int first = qMax(0, col["first"].toString().toInt() - 1);
            int last = qMin(Columns, col["last"].toString().toInt());
            double size = col["width"].toString().toDouble();
            for (int c = first; c < last; ++c) {
                customColumns.insert(c);
                if (size > 0)
                    grid->setColumnWidth(c, qRound(qBound(26., size * 8 * zoom + 9, 5000.)));
                if (col["hidden"] == "1" || col["hidden"] == "true")
                    grid->hideColumn(c);
            }
        }
        for (auto item : layout["rows"].toArray()) {
            auto row = item.toObject();
            int r = row["row"].toString().toInt() - 1;
            if (r < 0 || r >= Rows)
                continue;
            customRows.insert(r);
            double size = row["height"].toString().toDouble();
            if (size > 0)
                grid->setRowHeight(r, qRound(qBound(12., size * 1.35 * zoom, 1500.)));
            if (row["hidden"] == "1" || row["hidden"] == "true")
                grid->hideRow(r);
        }
        grid->clearSpans();
        for (auto ref : layout["merges"].toArray()) {
            auto parts = ref.toString().split(':');
            if (parts.size() != 2)
                continue;
            auto a = position(parts.first()), b = position(parts.last());
            if (a.x() >= 0 && b.x() >= a.x() && b.y() >= a.y() && a != b)
                grid->setSpan(a.y(), a.x(), b.y() - a.y() + 1, b.x() - a.x() + 1);
        }
        grid->doItemsLayout();
        grid->viewport()->update();
    }
    void showSheet(Sheet sheet, const Obj &details, bool reset = true) {
        cells->sheet = std::move(sheet);
        if (!formulaPending)
            formulaSheet = cells->sheet.name;
        grid->origin = formulaSheet;
        grid->shown = cells->sheet.name;
        updateInfo(details);
        updateTabs();
        cells->invalidate();
        refreshDimensions();
        if (reset) {
            grid->scrollToTop();
            grid->horizontalScrollBar()->setValue(0);
            grid->setCurrentIndex(cells->index(0, 0));
        }
        sync();
        if (formulaPending) {
            grid->updateFormula(true);
            formula->setFocus();
        } else {
            grid->setFocus();
        }
    }
    void loadDocument(const QString &name) override {
        Sheet sheet;
        Obj details;
        worker.run([&](Engine &e) {
            Engine next;
            details = next.open(name, "xlsx");
            auto list = details["sheets"].toArray();
            if (list.isEmpty())
                throw QString("Нет доступных листов.");
            sheet.read(next, list.first().toString());
            e = std::move(next);
        });
        partial = false;
        formulaPending = false;
        grid->updateFormula(false);
        showSheet(std::move(sheet), details);
    }
    bool commitPending() override {
        grid->finish();
        return submit();
    }
    void storeDocument(const QString &name) override {
        grid->finish();
        if (!submit())
            throw QString("Не удалось применить формулу.");
        worker.run([&](Engine &e) { e.save(name); });
    }
    void switchSheet(int index) {
        auto name = sheets->tabData(index).toString();
        if (name.isEmpty() || name == cells->sheet.name)
            return;
        if (!formula->text().startsWith('=') && !submit()) {
            updateTabs();
            return;
        }
        if (!attempt([&] {
                Sheet sheet;
                worker.run([&](Engine &e) { sheet.read(e, name); }, !formulaPending);
                showSheet(std::move(sheet), info);
            }))
            updateTabs();
    }
    void change(Obj command, QString target = {}) {
        grid->finish();
        Sheet sheet;
        Obj details;
        auto name = target.isEmpty() ? cells->sheet.name : target;
        worker.run([&](Engine &e) {
            e.request(command);
            try {
                details = e.request({{"op", "info"}}).toObject();
                auto names = details["sheets"].toArray();
                if (!names.contains(name))
                    name = names.first().toString();
                sheet.read(e, name);
            } catch (...) {
                e.request({{"op", command["op"] == "undo" ? "redo" : "undo"}});
                throw;
            }
        });
        dirty(true);
        bool reset = sheet.name != cells->sheet.name;
        showSheet(std::move(sheet), details, reset);
    }
    void history(bool redo) override { change({{"op", redo ? "redo" : "undo"}}); }
    void addSheet() {
        bool ok = false;
        auto text = QInputDialog::getText(this, "Новый лист", "Название листа", QLineEdit::Normal,
                                          "Лист" + QString::number(sheets->count() + 1), &ok);
        if (ok && !text.isEmpty())
            change({{"op", "add_sheet"}, {"name", text}}, text);
    }
    void layoutCommand(Obj item) {
        if (cells->locked)
            throw QString("Изменения запрещены на этом листе.");
        change({{"op", "change_layout"}, {"sheet", cells->sheet.name}, {"changes", Array{item}}});
    }
    void formatCells(const Obj &preset, bool merge) {
        if (cells->locked)
            throw QString("Изменения запрещены на этом листе.");
        Array changes;
        auto ranges = grid->selectionModel()->selection();
        if (ranges.isEmpty() && grid->currentIndex().isValid())
            ranges.append(QItemSelectionRange(grid->currentIndex()));
        if (ranges.size() > 256)
            throw QString("Выберите до 256 диапазонов.");
        qint64 count = 0;
        for (const auto &range : ranges) {
            count += qint64(range.width()) * range.height();
            if (count > 100000)
                throw QString("Выберите до 100 000 ячеек.");
            Obj format = merge ? cells->sheet.format(range.top(), range.left()) : Obj{};
            for (auto it = preset.begin(); it != preset.end(); ++it)
                format.insert(it.key(), it.value());
            changes.append(Obj{{"action", "style"}, {"range", reference(range)}, {"format", format}});
        }
        if (!changes.isEmpty())
            change({{"op", "change_layout"}, {"sheet", cells->sheet.name}, {"changes", changes}});
    }
    void style(QString name, QJsonValue value) { formatCells({{name, value}}, true); }
    void color(QString key) {
        auto value =
            QColorDialog::getColor(key == "fill" ? QColor("#d9f3e5") : QColor("#10543d"), this, "Цвет");
        if (value.isValid())
            style(key, value.name().mid(1));
    }
    void scale(int v) override {
        cells->zoom = v;
        refreshDimensions();
        grid->scrollTo(grid->currentIndex());
    }
    bool write(int r, int c, const Array &matrix) {
        if (cells->locked || matrix.isEmpty())
            return false;
        return attempt([&] {
            Obj report, details;
            Obj edit{{"sheet", cells->sheet.name}, {"at", address(r, c)}, {"values", matrix}};
            worker.run([&](Engine &e) {
                report = e.request({{"op", "excel"}, {"edits", Array{edit}}}).toObject();
                details = e.request({{"op", "info"}}).toObject();
            });
            partial = report["coverage"] == "partial";
            if (report["errors"].toInt() > 0)
                message(QString("Ошибок в формулах — %1").arg(report["errors"].toInt()));
            updateInfo(details);
            cells->invalidate();
            dirty(true);
            sync();
        });
    }
    void sync() {
        auto idx = grid->currentIndex();
        if (!idx.isValid())
            return;
        if (formulaPending)
            location->setText(address(formulaIndex.row(), formulaIndex.column()));
        else
            location->setText(address(idx.row(), idx.column()));
        if (!formulaPending)
            formula->setText(idx.data(Qt::EditRole).toString());
        auto fmt = cells->sheet.format(idx.row(), idx.column());
        bold->setChecked(fmt["bold"].toBool());
        italic->setChecked(fmt["italic"].toBool());
        underline->setChecked(fmt["underline"].toBool());
        if (family && !family->hasFocus())
            family->setEditText(fmt["family"].toString("Liberation Sans"));
        points->setEditText(QString::number(fmt["points"].toDouble(11)));
        numbers->setCurrentIndex(qMax(0, numbers->findData(fmt["number_format"].toInt())));
        stats.start(120);
    }
    bool returnToFormula() {
        if (!formulaPending)
            return true;
        if (formulaSheet != cells->sheet.name) {
            if (!attempt([&] {
                    Sheet sheet;
                    worker.run([&](Engine &e) { sheet.read(e, formulaSheet); }, false);
                    showSheet(std::move(sheet), info);
                }))
                return false;
        }
        grid->setCurrentIndex(formulaIndex);
        grid->scrollTo(formulaIndex);
        return true;
    }
    bool submit() {
        if (!formulaPending)
            return true;
        if (!returnToFormula())
            return false;
        const auto text = formula->text();
        auto target = formulaIndex;
        formulaPending = false;
        grid->updateFormula(false);
        bool ok = cells->setData(target, text, Qt::EditRole);
        if (!ok) {
            formulaPending = true;
            formula->setText(text);
            grid->updateFormula(true);
            formula->setFocus();
        } else {
            grid->scrollTo(target);
            sync();
        }
        return ok;
    }
    void summarize() {
        if (worker.busy()) {
            stats.start(200);
            return;
        }
        auto ranges = grid->selectionModel()->selection();
        qint64 count = 0;
        for (const auto &range : ranges)
            count += qint64(range.width()) * range.height();
        if (!formulaPending && count <= 1) {
            detail->setText("Готово");
            return;
        }
        if (formulaPending && formula->text().startsWith('=')) {
            detail->setText("Укажите диапазон мышью    •    Ctrl — добавить    •    F4 — закрепить    •    "
                            "Esc — отменить");
            return;
        }
        if (count > 4096) {
            detail->setText(QString("Выделено ячеек   %1").arg(count));
            return;
        }
        double sum = 0;
        int n = 0;
        for (const auto &range : ranges)
            for (int r = range.top(); r <= range.bottom(); r++)
                for (int c = range.left(); c <= range.right(); c++) {
                    auto v = cells->cell(r, c)["value"];
                    if (v.isDouble()) {
                        sum += v.toDouble();
                        ++n;
                    }
                }
        auto ru = QLocale(QLocale::Russian);
        detail->setText(QString("Ячеек   %1    •    Чисел   %2    •    Сумма   %3")
                            .arg(count)
                            .arg(n)
                            .arg(ru.toString(sum, 'g', 12)));
    }
    void goTo() {
        auto p = position(location->text());
        if (p.x() < 0) {
            message("Укажите адрес от A1 до XFD1048576");
            sync();
            return;
        }
        auto idx = cells->index(p.y(), p.x());
        grid->setCurrentIndex(idx);
        grid->scrollTo(idx);
        grid->setFocus();
    }
    void aggregate(QString fn) {
        if (cells->locked)
            return;
        auto ranges = grid->selectionModel()->selection();
        auto idx = grid->currentIndex();
        if (ranges.size() > 1) {
            QStringList refs;
            int last = -1;
            for (const auto &part : ranges) {
                refs.append(reference(part));
                last = qMax(last, part.bottom());
            }
            auto result = cells->index(last + 1, ranges.first().left());
            if (!result.isValid() || !result.data(Qt::EditRole).toString().isEmpty())
                throw QString("Нет свободной ячейки под выделением.");
            grid->setCurrentIndex(result);
            cells->setData(result, "=" + fn + "(" + refs.join(',') + ")", Qt::EditRole);
            return;
        }
        auto area = selection();
        if (area.width() * qint64(area.height()) > 1) {
            if (area.bottom() + 1 >= Rows)
                throw QString("Нет места под выделением.");
            idx = cells->index(area.bottom() + 1, area.left());
            if (!idx.data(Qt::EditRole).toString().isEmpty())
                throw QString("Освободите ячейку под выделением.");
            grid->setCurrentIndex(idx);
            cells->setData(idx, "=" + fn + "(" + reference(area) + ")", Qt::EditRole);
            return;
        }
        if (!idx.data(Qt::EditRole).toString().isEmpty())
            throw QString("Выберите пустую ячейку или выделите диапазон для вычисления.");
        auto range =
            idx.row() > 0 ? address(0, idx.column()) + ":" + address(idx.row() - 1, idx.column()) : QString();
        formula->setText("=" + fn + "(" + range + ")");
        formulaPending = true;
        formulaIndex = idx;
        grid->updateFormula(true);
        formula->setFocus();
        formula->setSelection(fn.size() + 2, range.size());
    }
    void clearRange() {
        auto area = selection();
        if (!area.isValid())
            return;
        if (qint64(area.width()) * area.height() > 100000)
            throw QString("Выделите до 100 000 ячеек.");
        Array line, rows;
        for (int c = 0; c < area.width(); ++c)
            line.append(QJsonValue::Null);
        for (int r = 0; r < area.height(); ++r)
            rows.append(line);
        write(area.top(), area.left(), rows);
    }
    const QString clipType = "application/x-rusty-office-cells-v1";
    void copy(bool cut = false) {
        auto area = selection();
        if (!area.isValid())
            return;
        if (qint64(area.width()) * area.height() > 100000)
            throw QString("Скопируйте не более 100 000 ячеек за раз.");
        auto sheet = cells->sheet.name;
        auto at = address(area.top(), area.left());
        Obj content;
        try {
            worker.run([&](Engine &e) {
                content = e.request({{"op", "copy_range"},
                                     {"sheet", sheet},
                                     {"at", at},
                                     {"rows", area.height()},
                                     {"columns", area.width()}})
                              .toObject();
            });
        } catch (const QString &) {
            if (cut)
                throw;
            message("Доступна только текстовая копия. Проверьте формулы и стили.");
        }
        QStringList lines;
        Array input;
        for (int r = area.top(); r <= area.bottom(); ++r) {
            QStringList row;
            Array entries;
            for (int c = area.left(); c <= area.right(); ++c) {
                row << cells->index(r, c).data(Qt::EditRole).toString();
                auto cell = cells->cell(r, c);
                if (cell["formula"].isString())
                    entries.append(Obj{{"formula", cell["formula"]}});
                else
                    entries.append(cell["value"]);
            }
            lines << row.join('\t');
            input.append(entries);
        }
        auto data = new QMimeData;
        data->setText(lines.join('\n'));
        if (!content.isEmpty()) {
            Obj clip{{"content", content}, {"input", input}, {"cut", cut}};
            data->setData(clipType, QJsonDocument(clip).toJson(QJsonDocument::Compact));
        }
        QApplication::clipboard()->setMimeData(data);
        if (cut)
            clearRange();
    }
    void paste(QString mode = {}) {
        auto area = selection();
        auto data = QApplication::clipboard()->mimeData();
        if (!data || cells->locked || !area.isValid())
            return;
        auto at = address(area.top(), area.left());
        if (data->hasFormat(clipType)) {
            auto clip = QJsonDocument::fromJson(data->data(clipType)).object();
            if (clip.isEmpty())
                throw QString("Не удалось прочитать данные ячеек.");
            // Cut must retain formulas. The separate values operation is
            // deliberately unable to introduce executable expressions.
            if (mode == "input" || (mode.isEmpty() && clip["cut"].toBool())) {
                write(area.top(), area.left(), clip["input"].toArray());
                return;
            }
            change({{"op", "paste_range"},
                    {"sheet", cells->sheet.name},
                    {"at", at},
                    {"content", clip["content"]},
                    {"mode", mode.isEmpty() ? "source" : mode}});
            return;
        }
        if (data->hasHtml() && mode != "input" && (mode != "values" || !data->hasText())) {
            auto content = htmlCells(data->html(), mode == "values");
            if (!content.isEmpty()) {
                change({{"op", "paste_range"},
                        {"sheet", cells->sheet.name},
                        {"at", at},
                        {"content", content},
                        {"mode", mode.isEmpty() ? "source" : mode}});
                return;
            }
        }
        if (mode == "formats" || mode == "source")
            throw QString("Скопируйте диапазон Green или простую HTML-таблицу без объединённых ячеек.");
        auto text = data->text();
        if (text.isEmpty())
            return;
        if (mode == "values") {
            change({{"op", "paste_tsv"}, {"sheet", cells->sheet.name}, {"at", at}, {"text", text}});
            return;
        }
        text.replace("\r\n", "\n");
        if (text.endsWith('\n'))
            text.chop(1);
        auto lines = text.split('\n');
        int width = 1;
        for (auto &line : lines)
            width = qMax(width, line.count('\t') + 1);
        if (qint64(width) * lines.size() > 100000)
            throw QString("За один раз можно вставить до 100 000 ячеек.");
        Array rows;
        for (auto &line : lines) {
            Array values;
            for (auto &text : line.split('\t'))
                values.append(parseValue(text));
            while (values.size() < width)
                values.append(QJsonValue::Null);
            rows.append(values);
        }
        write(area.top(), area.left(), rows);
    }
    void pasteOptions(QMenu *menu) {
        auto option = [&](QString label, QString mode) {
            menu->addAction(label, this, [this, mode] { attempt([&] { paste(mode); }); });
        };
        option("Значения с оформлением", "source");
        option("Только значения или текст     Ctrl+Shift+V", "values");
        option("Только оформление", "formats");
        option("Вставить с формулами без сдвига ссылок", "input");
    }
    void toggleBreak(bool rows) {
        QString key = rows ? "rows" : "columns";
        int pos = 1 + (rows ? grid->currentIndex().row() : grid->currentIndex().column());
        auto breaks = cells->sheet.layout["print"].toObject()[key].toArray();
        int i = 0;
        while (i < breaks.size() && breaks.at(i).toInt() < pos)
            ++i;
        bool remove = i < breaks.size() && breaks.at(i).toInt() == pos;
        if (remove)
            breaks.removeAt(i);
        else
            breaks.insert(i, pos);
        layoutCommand({{"action", "page_breaks"}, {key, breaks}});
        message(remove ? "Разрыв снят" : "Разрыв установлен");
    }
    void formulaBar();
    void tools();
    void gridSetup();

public:
    Green() : OfficeWindow("Green") {
        tools();
        formulaBar();
        gridSetup();
    }
    friend class GreenTest;
};
void Green::formulaBar() {
    auto bar = new QWidget;
    bar->setObjectName("formulaBar");
    auto line = row(bar, 5);
    line->setContentsMargins(10, 3, 10, 4);
    location->setFixedWidth(110);
    location->setAlignment(Qt::AlignCenter);
    location->setToolTip("Перейти к ячейке (Ctrl+G)");
    line->addWidget(location);
    auto cancel = [this] {
        if (!returnToFormula())
            return;
        formulaPending = false;
        grid->updateFormula(false);
        sync();
        grid->setFocus();
    };
    button(line, "x", "Отменить ввод", cancel, false, false, "#bf4f51");
    button(
        line, "check", "Ввести",
        [this] {
            if (submit())
                grid->setFocus();
        },
        false, false, accent);
    auto fx = new QLabel("ƒx");
    fx->setStyleSheet("font: italic bold 18px 'Liberation Serif'; color:#107354; padding:0 7px;");
    line->addWidget(fx);
    formula->setPlaceholderText("Введите значение или формулу, например =SUM(A1:A10)");
    line->addWidget(formula, 1);
    connect(location, &QLineEdit::returnPressed, this, [this] { goTo(); });
    grid->bind(formula);
    grid->startFormula = [this](const QString &text) {
        formulaIndex = grid->currentIndex();
        formulaPending = true;
        formula->setText(text);
        formula->setCursorPosition(text.size());
        grid->updateFormula(true);
        formula->setFocus();
        stats.start(0);
    };
    connect(formula, &QLineEdit::textEdited, this, [this] {
        if (!formulaPending)
            formulaIndex = grid->currentIndex();
        formulaPending = true;
        grid->updateFormula(true);
        stats.start(80);
    });
    connect(formula, &QLineEdit::returnPressed, this, [this] {
        if (submit())
            grid->setFocus();
    });
    connect(formula, &QLineEdit::editingFinished, this, [this] {
        if (!formulaPending)
            return;
        // A platform can move focus to the viewport just before the mouse
        // press. Give the picker a chance to restore focus before committing.
        if (formula->text().startsWith('=')) {
            QTimer::singleShot(0, this, [this] {
                if (formulaPending && !worker.busy() && !formula->hasFocus() &&
                    !QApplication::activeModalWidget())
                    submit();
            });
        } else {
            submit();
        }
    });
    auto escape = new QShortcut(Qt::Key_Escape, formula);
    escape->setContext(Qt::WidgetShortcut);
    connect(escape, &QShortcut::activated, this, cancel);
    shortcut(QKeySequence("Ctrl+G"), [this] {
        location->setFocus();
        location->selectAll();
    });
    body->addWidget(bar);
}

void Green::gridSetup() {
    grid->setFrameShape(QFrame::NoFrame);
    grid->setStyleSheet(
        "QTableView {background:white;gridline-color:#dbe2e8;selection-background-color:#ddf2e9;}"
        "QTableView::item {padding:0 5px;}"
        "QTableView QLineEdit {border:2px solid #107354; padding:0 3px;border-radius:0;}"
        "QHeaderView::section,QTableCornerButton::section {background:#f2f5f7;color:#49605f;"
        "border:none;border-right:1px solid #d5dee4;border-bottom:1px solid #d5dee4;padding:4px;}"
        "QHeaderView::section:checked {background:#d1ede0;color:#086447;font-weight:bold;}");
    grid->setSelectionMode(QAbstractItemView::ExtendedSelection);
    grid->horizontalHeader()->setMinimumSectionSize(26);
    grid->verticalHeader()->setMinimumSectionSize(12);
    grid->verticalHeader()->setDefaultAlignment(Qt::AlignCenter);
    grid->horizontalHeader()->setFixedHeight(28);
    grid->verticalHeader()->setFixedWidth(70);
    grid->setHorizontalScrollMode(QAbstractItemView::ScrollPerItem);
    grid->setVerticalScrollMode(QAbstractItemView::ScrollPerItem);
    grid->setWordWrap(false);
    grid->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                          QAbstractItemView::AnyKeyPressed);
    grid->setModel(cells);
    grid->horizontalHeader()->setResizeContentsPrecision(60);
    grid->verticalHeader()->setResizeContentsPrecision(16);
    grid->setContextMenuPolicy(Qt::CustomContextMenu);
    cells->write = [this](int r, int c, Array m) { return write(r, c, m); };
    cells->report = [this](QString error) { message(error); };
    connect(grid, &QTableView::customContextMenuRequested, this, [this](QPoint p) {
        auto index = grid->indexAt(p);
        if (!index.isValid())
            return;
        if (!grid->selectionModel()->isSelected(index))
            grid->setCurrentIndex(index);
        QMenu menu(this);
        menu.addAction(glyph("scissors"), "Вырезать", [this] { attempt([this] { copy(true); }); });
        menu.addAction(glyph("copy"), "Копировать", [this] { attempt([this] { copy(); }); });
        menu.addAction(glyph("clipboard-paste"), "Вставить", [this] { attempt([this] { paste(); }); });
        menu.addAction("Вставить с оформлением", [this] { attempt([this] { paste("source"); }); });
        menu.addAction("Только значения или текст     Ctrl+Shift+V",
                       [this] { attempt([this] { paste("values"); }); });
        pasteOptions(menu.addMenu("Специальная вставка"));
        menu.addSeparator();
        menu.addAction(glyph("eraser"), "Очистить значения", [this] { attempt([this] { clearRange(); }); });
        menu.exec(grid->viewport()->mapToGlobal(p));
    });
    auto key = [&](QKeySequence seq, Action fn) {
        auto s = new QShortcut(seq, grid);
        s->setContext(Qt::WidgetShortcut);
        connect(s, &QShortcut::activated, this, [this, fn] { attempt(fn); });
    };
    key(QKeySequence("Ctrl+Shift+V"), [this] { paste("values"); });
    key(QKeySequence::Paste, [this] { paste(); });
    key(QKeySequence::Copy, [this] { copy(); });
    key(QKeySequence::Cut, [this] { copy(true); });
    key(QKeySequence::Delete, [this] { clearRange(); });
    key(QKeySequence::Bold, [this] { bold->click(); });
    key(QKeySequence::Italic, [this] { italic->click(); });
    key(QKeySequence::Underline, [this] { underline->click(); });
    key(QKeySequence("Alt+="), [this] { aggregate("SUM"); });
    stats.setSingleShot(true);
    connect(&stats, &QTimer::timeout, this, [this] { summarize(); });
    connect(grid->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] { sync(); });
    connect(grid->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this] { stats.start(120); });
    body->addWidget(grid, 1);
    auto bottom = new QWidget;
    bottom->setObjectName("sheetBar");
    auto line = row(bottom, 6);
    line->setContentsMargins(12, 0, 12, 0);
    sheets->setFocusPolicy(Qt::NoFocus);
    sheets->setDrawBase(false);
    sheets->setExpanding(false);
    sheets->setUsesScrollButtons(true);
    sheets->setElideMode(Qt::ElideRight);
    sheets->setStyleSheet("QTabBar::tab:selected { background:#edf9f2; }");
    line->addWidget(sheets);
    button(line, "plus", "Добавить лист", [this] { addSheet(); });
    line->addStretch();
    connect(sheets, &QTabBar::currentChanged, this, [this](int i) { switchSheet(i); });
    body->addWidget(bottom);
}

void Green::tools() {
    auto home = tab("Главная");
    pasteOptions(clipboardGroup(home, [this] { paste(); }, [this] { copy(true); }, [this] { copy(); }));
    auto font = group(home, "Шрифт");
    auto line = row();
    font->addLayout(line);
    family = fontPicker(line, [this](QString name) { style("family", name); });
    points->setEditable(true);
    points->addItems({"8", "9", "10", "11", "12", "14", "16", "18", "20", "24", "28", "36", "48", "72"});
    points->setValidator(new QIntValidator(1, 409, points));
    points->setFixedWidth(68);
    points->setToolTip("Размер шрифта, пт");
    line->addWidget(points);
    auto size = [this] { attempt([this] { style("points", points->currentText().toInt()); }); };
    connect(points, QOverload<int>::of(&QComboBox::activated), this, size);
    connect(points->lineEdit(), &QLineEdit::returnPressed, this, size);
    line = row();
    font->addLayout(line);
    bold = button(
        line, "bold", "Полужирный (Ctrl+B)", [this] { style("bold", bold->isChecked()); }, false, true);
    italic = button(
        line, "italic", "Курсив (Ctrl+I)", [this] { style("italic", italic->isChecked()); }, false, true);
    underline = button(
        line, "underline", "Подчёркнутый (Ctrl+U)", [this] { style("underline", underline->isChecked()); },
        false, true);
    button(line, "paint-bucket", "Цвет заливки", [this] { color("fill"); }, false, false, "#bd7c10");
    button(line, "palette", "Цвет текста", [this] { color("color"); }, false, false, "#c33c48");
    button(line, "eraser", "Очистить оформление", [this] { formatCells({}, false); });
    auto styles = row();
    group(home, "Оформление")->addLayout(styles);
    styleMenu(
        styles,
        {{"Обычный", Obj{}},
         {"Заголовок",
          {{"bold", true},
           {"fill", "145A47"},
           {"color", "FFFFFF"},
           {"horizontal", "center"},
           {"points", 12}}},
         {"Итого", {{"bold", true}, {"fill", "D9E7F5"}, {"color", "14395F"}, {"border", "6D92B6"}}},
         {"Успех", {{"fill", "D9F1DF"}, {"color", "10633E"}}},
         {"Предупреждение", {{"fill", "FFF1CA"}, {"color", "754E05"}}},
         {"Ошибка", {{"fill", "FDE0E3"}, {"color", "962434"}}},
         {"Ввод данных", {{"fill", "FFF5DA"}, {"color", "1E4182"}, {"border", "CDAD67"}}},
         {"Ссылка", {{"underline", true}, {"color", "1558B3"}}},
         {"Примечание", {{"italic", true}, {"color", "536576"}, {"wrap", true}}}},
        [this] {
            auto idx = grid->currentIndex();
            return cells->sheet.format(idx.row(), idx.column());
        },
        [this](Obj format) { formatCells(format, false); });
    auto number = group(home, "Число");
    numbers->addItem("Общий", 0);
    numbers->addItem("Целое", 1);
    numbers->addItem("Дробное", 2);
    numbers->addItem("С разделителем", 4);
    numbers->addItem("Процентный", 9);
    numbers->addItem("Проценты, 0,00", 10);
    numbers->addItem("Дата", 14);
    numbers->setFixedWidth(156);
    number->addWidget(numbers);
    connect(numbers, QOverload<int>::of(&QComboBox::activated), this,
            [this] { attempt([this] { style("number_format", numbers->currentData().toInt()); }); });
    line = row();
    number->addLayout(line);
    button(line, "hash", "Числовой формат", [this] { style("number_format", 4); });
    button(line, "percent", "Проценты", [this] { style("number_format", 9); });
    button(line, "calendar-days", "Дата", [this] { style("number_format", 14); });
    auto format = group(home, "Ячейки");
    line = row();
    format->addLayout(line);
    button(
        line, "table-cells-merge", "Объединить",
        [this] { layoutCommand({{"action", "merge"}, {"range", reference(selection())}}); }, true);
    button(
        line, "table-cells-split", "Разделить",
        [this] {
            auto idx = grid->currentIndex();
            for (auto value : cells->sheet.layout["merges"].toArray()) {
                auto pair = value.toString().split(':');
                if (pair.size() == 2 &&
                    QRect(position(pair.first()), position(pair.last())).contains(idx.column(), idx.row())) {
                    layoutCommand({{"action", "unmerge"}, {"range", value}});
                    return;
                }
            }
            message("Выберите объединённую ячейку");
        },
        true);
    button(group(home, "Вычисления"), "sigma", "Автосумма", [this] { aggregate("SUM"); }, true);
    button(group(home, "Правка"), "eraser", "Очистить", [this] { clearRange(); }, true);
    button(group(home, "Книга"), "sheet", "Новый лист", [this] { addSheet(); }, true);

    auto formulas = tab("Формулы");
    auto functions = group(formulas, "Функции для выделенного диапазона");
    line = row();
    functions->addLayout(line);
    auto fn = [&](QString text, QString name, QString icon) {
        button(line, icon, text, [this, name] { aggregate(name); }, true);
    };
    fn("Сумма", "SUM", "sigma");
    fn("Среднее", "AVERAGE", "calculator");
    fn("Чисел", "COUNT", "hash");
    fn("Минимум", "MIN", "chevron-down");
    fn("Максимум", "MAX", "chevron-up");
    auto sheet = tab("Разметка");
    auto dimensions = group(sheet, "Размеры в файле");
    line = row();
    dimensions->addLayout(line);
    button(
        line, "columns-3", "Ширина столбца",
        [this] {
            int c = grid->currentIndex().column();
            bool ok = false;
            double width =
                QInputDialog::getDouble(this, "Ширина столбца", "Символы",
                                        grid->columnWidth(c) * 100. / percent() / 8., 1., 255., 1, &ok);
            if (ok)
                layoutCommand({{"action", "column_width"}, {"column", c + 1}, {"width", width}});
        },
        true);
    button(
        line, "rows-3", "Высота строки",
        [this] {
            int r = grid->currentIndex().row();
            bool ok = false;
            double h =
                QInputDialog::getDouble(this, "Высота строки", "Пункты",
                                        grid->rowHeight(r) * 100. / percent() / 1.35, 1., 409., 1, &ok);
            if (ok)
                layoutCommand({{"action", "row_height"}, {"row", r + 1}, {"points", h}});
        },
        true);
    button(
        group(sheet, "Печать"), "printer", "Параметры страницы",
        [this] {
            auto setup = pageDialog(this, cells->sheet.layout["print"].toObject(), true);
            if (!setup.isEmpty())
                layoutCommand({{"action", "page_setup"}, {"setup", setup}});
        },
        true);
    auto breaks = row();
    group(sheet, "Установить или снять разрыв страницы")->addLayout(breaks);
    button(breaks, "rows-3", "После строки", [this] { toggleBreak(true); }, true);
    button(breaks, "columns-3", "После столбца", [this] { toggleBreak(false); }, true);
    button(
        breaks, "eraser", "Снять все",
        [this] { layoutCommand({{"action", "page_breaks"}, {"rows", Array{}}, {"columns", Array{}}}); },
        true);
    auto alignment = row();
    group(sheet, "Выравнивание")->addLayout(alignment);
    button(alignment, "align-left", "По левому краю", [this] { style("horizontal", "left"); });
    button(alignment, "align-center", "По центру", [this] { style("horizontal", "center"); });
    button(alignment, "align-right", "По правому краю", [this] { style("horizontal", "right"); });
    button(alignment, "strikethrough", "Зачёркнутый", [this] {
        auto area = selection();
        style("strike", !cells->sheet.format(area.top(), area.left())["strike"].toBool());
    });
    auto view = tab("Вид");
    viewGroup(view);
    button(
        group(view, "Показать"), "grid-3x3", "Сетка", [this] { grid->setShowGrid(!grid->showGrid()); }, true,
        true)
        ->setChecked(true);
}

#ifdef OFFICE_TEST
#include "test.cpp"
#else
int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication app(argc, argv);
    configureApp(app, "Green");
    Green window;
    window.start(app.arguments().value(1));
    return app.exec();
}
#endif
