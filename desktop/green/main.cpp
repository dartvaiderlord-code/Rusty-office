#include "color_menu.h"
#include "office.h"
#include "sheet.h"
#include "charts.h"
#include "chart_edit.h"
#include "pivot_dialog.h"

#include "grid.h"
#include "pictures.h"
#include "navigation.h"
#include "filter_dialog.h"
#include "sort_dialog.h"
#include "function_dialog.h"
#include "border_dialog.h"

static QString reference(const QItemSelectionRange &range) {
    return address(range.top(), range.left()) + ":" + address(range.bottom(), range.right());
}

class Green : public OfficeWindow {
    Grid *grid = new Grid;
    PictureLayer *pictures = nullptr;
    QHBoxLayout *insertRibbon = nullptr;
    void pictureTools(QHBoxLayout *insert);
    Cells *cells = new Cells(worker, grid);
    QLineEdit *location = new QLineEdit, *formula = new QLineEdit;
    QWidget *findBar = new QWidget, *replaceBar = new QWidget;
    QLineEdit *findTerm = new QLineEdit, *replaceTerm = new QLineEdit;
    QToolButton *replaceToggle = nullptr;
    QPushButton *replaceOne = new QPushButton("Заменить"), *replaceAll = new QPushButton("Заменить всё");
    QCheckBox *includeFormulas = new QCheckBox("В формулах"), *exact = new QCheckBox("Ячейка целиком"),
              *matchCase = new QCheckBox("Учитывать регистр");
    std::unique_ptr<SheetIndex> navigation;
    QTabBar *sheets = new QTabBar;
    QComboBox *family = nullptr;
    QComboBox *points = new QComboBox, *numbers = new QComboBox;
    QToolButton *bold, *italic, *underline, *showFormulas;
    QToolButton *sortAscending, *sortDescending;
    QList<QToolButton *> insertTools;
    void shiftCells(bool rows, bool remove);
    void shiftMenu(QMenu *menu, bool rows);
    void headerMenu(QHeaderView *header, bool rows);
    void shiftShortcut(bool remove);
    QRect dataArea();
    void editChart();
    void createPivot();
    void refreshPivot();
    QToolButton *toggleFilters, *chooseValues, *resetFilters, *repeatFilters;
    QLabel *recalcNotice = new QLabel("Пересчитайте книгу в Excel. Результаты формул, включая массивы и промежуточные итоги, могут отсутствовать или устареть.");
    QTimer stats;
    QVector<QPair<QString, QString>> selectionStats;
    QMenu *statisticsMenu();
    Obj info;
    QSet<int> customRows, customColumns;
    bool partial = false, filterMasksRows = false;
    bool formulaPending = false, filling = false;
    QItemSelection formulaSelection;
    void submitSelection();
    void autoFit(int column = -1);
    void dataTools(QHBoxLayout *data);
    void transformData(int op);
    void specialCells();
    void formatTable();
    Borders::Line borderPen{Borders::Thin};
    QVector<QRect> borderRanges() const;
    void applyBorders(const QVector<QRect> &ranges, const Borders::Patch &patch);
    void quickBorders(Borders::Preset option);
    void editBorders();
    void borderButton(QBoxLayout *line);
    QToolButton *brush = nullptr;
    QString brushDigest;
    Obj brushContent;
    QSize brushSize;
    bool repeatBrush = false;
    void brushTool(QBoxLayout *line);
    void toggleBrush(bool repeat);
    void cancelBrush();
    void applyBrush();
    void insertFunction();
    Functions::Assist *assist = nullptr;
    void saveSectionSize(bool row, int section, int before, int pixels);
    void expandSelection(bool rows);
    void requireFillArea(QRect area, QRect source = {}) const;
    QModelIndex formulaIndex;
    QString formulaSheet;
    struct ViewState {
        QModelIndex cursor;
        int x, y;
    };
    QHash<QString, ViewState> views;
    QItemSelectionRange selection() const {
        auto parts = grid->selectionModel()->selection();
        if (parts.size() > 1)
            throw QString("Для этой команды выберите один прямоугольный диапазон.");
        return parts.isEmpty() ? QItemSelectionRange(grid->currentIndex()) : parts.first();
    }
    const ExcelTables::Table *filterTable() const {
        const auto &objects = cells->sheet.tables.objects;
        return objects.size() == 1 && !cells->sheet.layout["auto_filter"].isObject() &&
                       objects.first().info["auto_filter"].isObject()
                   ? &objects.first() : nullptr;
    }
    Obj filterInfo() const {
        if (auto table = filterTable())
            return table->info["auto_filter"].toObject();
        return cells->sheet.layout["auto_filter"].toObject();
    }
    void updateFilters() {
        auto filter = filterInfo();
        grid->filterArea = {};
        grid->filteredColumns.clear();
        const auto parts = filter["range"].toString().split(':');
        if (parts.size() == 2) {
            QPoint a = position(parts.first()), b = position(parts.last());
            if (a.x() >= 0 && b.x() >= a.x() && b.y() >= a.y())
                grid->filterArea = QRect(a, b);
        }
        for (auto v : filter["filters"].toArray())
            grid->filteredColumns.insert(v.toObject()["column"].toInt() - 1);
        const bool available = !cells->locked && (filter.isEmpty() || filter["supported"].toBool());
        const bool active = !grid->filteredColumns.isEmpty();
        const bool structured = !cells->sheet.tables.empty() || cells->sheet.layout["tables"].isNull();
        const bool uncertain = cells->sheet.layout["tables"].isNull() ||
                               (grid->filterArea.isValid() && !filter["supported"].toBool());
        if (structured && !available)
            grid->filterArea = {};
        // The core leaves advanced Excel rules opaque. Keep any hidden
        // records in that range out of destructive selection commands too.
        filterMasksRows = active || uncertain;
        for (const auto &table : cells->sheet.tables.objects)
            filterMasksRows |= table.info["filtered"].toBool();
        toggleFilters->setChecked(!filter.isEmpty() && (!structured || available));
        toggleFilters->setEnabled(available && !structured);
        chooseValues->setEnabled(available && grid->filterArea.isValid());
        resetFilters->setEnabled(available && active);
        repeatFilters->setEnabled(available && active);
        toggleFilters->setToolTip(structured
            ? "Фильтры объектов Excel хранятся в таблицах. Для доступных фильтров используйте стрелки в заголовках."
            : !filter.isEmpty() && !filter["supported"].toBool()
            ? "Книга содержит сложный фильтр. Его параметры можно изменить в Excel."
            : "Включить или снять фильтр (Ctrl+Shift+L)");
    }
    void setFilter(QRect area, const Array &criteria) {
        if (cells->locked)
            throw QString("Фильтр нельзя изменить на защищённом листе.");
        if (!filterInfo().isEmpty() && !filterInfo()["supported"].toBool())
            throw QString("Этот фильтр содержит параметры Excel, недоступные для изменения.");
        QJsonValue range(QJsonValue::Null);
        if (area.isValid()) {
            if (area.height() < 2)
                throw QString("Выберите строку заголовков и хотя бы одну строку данных.");
            if (area.height() > 100001 || qint64(area.height() - 1) * criteria.size() > 1000000)
                throw QString("Уменьшите диапазон фильтра или число условий. Предел — 100 000 строк и миллион сравнений.");
            range = address(area.top(), area.left()) + ":" + address(area.bottom(), area.right());
        }
        if (auto table = filterTable()) {
            if (area != grid->filterArea || !area.isValid())
                throw QString("Диапазон фильтра задан таблицей Excel.");
            layoutCommand({{"action", "table_filter"}, {"name", table->name()},
                           {"range", table->info["range"]}, {"filters", criteria}});
        } else
            layoutCommand({{"action", "auto_filter"}, {"range", range}, {"filters", criteria}});
        if (!area.isValid()) {
            message("Фильтр снят");
            return;
        }
        if (criteria.isEmpty()) {
            message("Выберите значения стрелкой в заголовке столбца");
            return;
        }
        const auto current = grid->currentIndex();
        if (current.isValid() && grid->isRowHidden(current.row())) {
            auto heading = cells->index(area.top(), qBound(area.left(), current.column(), area.right()));
            grid->setCurrentIndex(heading);
            grid->scrollTo(heading);
        }
        int visible = area.height() - 1;
        for (int r = area.top() + 1; r <= area.bottom(); ++r)
            visible -= grid->isRowHidden(r);
        message(QString("Видно строк — %1 из %2").arg(visible).arg(area.height() - 1));
    }
    void toggleFilter() {
        if (!cells->sheet.tables.empty() || cells->sheet.layout["tables"].isNull()) {
            message("Используйте стрелку в заголовке таблицы Excel для доступных фильтров.");
            return;
        }
        // Checkable buttons toggle before invoking the command. Restore the
        // persisted state first so cancellation or a failed edit is harmless.
        toggleFilters->setChecked(!filterInfo().isEmpty());
        if (!commitPending())
            return;
        if (!filterInfo().isEmpty())
            return setFilter({}, {});
        auto selected = selection();
        if (!selected.isValid())
            throw QString("Выберите диапазон для фильтра.");
        QRect area(QPoint(selected.left(), selected.top()), QPoint(selected.right(), selected.bottom()));
        if (selected.width() == 1 && selected.height() == 1) {
            const auto &index = indexForSheet();
            const auto origin = area.topLeft();
            worker.run([&](Engine &) { area = index.region(origin); });
        }
        if (!area.isValid())
            throw QString("Выделите таблицу вместе с заголовками.");
        setFilter(area, {});
    }
    void reapplyFilter(bool clear) {
        if (!commitPending() || !grid->filterArea.isValid())
            return;
        setFilter(grid->filterArea, clear ? Array{} : filterInfo()["filters"].toArray());
    }
    void columnFilter(int column) {
        if (!commitPending())
            return;
        const auto area = grid->filterArea;
        if (!area.isValid() || column < area.left() || column > area.right())
            throw QString("Выберите столбец в диапазоне фильтра.");
        if (cells->locked || !filterInfo()["supported"].toBool())
            throw QString("Фильтр защищён или использует недоступные для редактирования параметры Excel.");
        Obj current;
        Array others;
        for (auto value : filterInfo()["filters"].toArray()) {
            auto item = value.toObject();
            if (item["column"].toInt() == column + 1)
                current = item;
            else
                others.append(item);
        }
        QString label = cells->index(area.top(), column).data().toString().simplified().left(60);
        if (label.isEmpty())
            label = "Столбец " + columnName(column);
        const auto &index = indexForSheet();
        QVector<SheetIndex::Choice> choices;
        const auto sheet = cells->sheet;
        worker.run([&](Engine &) { choices = index.filterChoices(sheet, area, column); });
        FilterDialog dialog(this, label, std::move(choices), current);
        if (dialog.exec() != QDialog::Accepted)
            return;
        auto replacement = dialog.criterion(column);
        if (replacement == current)
            return;
        if (!replacement.isEmpty())
            others.append(replacement);
        setFilter(area, others);
    }
    void applySort(QRect area, int column, bool header, bool descending,
                   const Array &thenBy = {}, bool caseSensitive = false) {
        if (cells->locked)
            throw QString("Сортировка на этом листе запрещена.");
        const int rows = area.height() - int(header);
        if (!area.isValid() || area.left() < 0 || area.top() < 0 || area.bottom() >= Rows ||
            area.right() >= Columns || column < area.left() || column > area.right() ||
            rows < 2 || qint64(area.width()) * rows > 100000)
            throw QString("Проверьте диапазон и столбец сортировки.");
        if (filterMasksRows)
            throw QString("Сначала снимите условия фильтра на вкладке «Данные».");
        if (grid->filterArea.isValid() && grid->filterArea.intersects(area) &&
            (header ? area : area.adjusted(0, -1, 0, 0)) != grid->filterArea)
            throw QString("Выберите весь диапазон фильтра с заголовками или снимите фильтр.");
        for (int r = area.top() + int(header); r <= area.bottom(); ++r)
            if (grid->isRowHidden(r))
                throw QString("В диапазоне есть скрытые строки. Покажите их перед сортировкой.");
        for (auto v : cells->sheet.layout["merges"].toArray()) {
            auto pair = v.toString().split(':');
            if (pair.size() == 2 && QRect(position(pair.first()), position(pair.last())).intersects(area))
                throw QString("Сначала разделите объединённые ячейки в диапазоне сортировки.");
        }
        const auto ref = SortDialog::reference(area);
        change({{"op", "sort_range"}, {"sheet", cells->sheet.name}, {"range", ref},
                {"column", column + 1}, {"header", header}, {"descending", descending},
                {"then_by", thenBy}, {"case_sensitive", caseSensitive}});
        auto cursor = cells->index(area.top() + int(header), column);
        grid->selectionModel()->setCurrentIndex(cursor, QItemSelectionModel::NoUpdate);
        grid->selectionModel()->select(QItemSelection(cells->index(area.top(), area.left()),
                                                     cells->index(area.bottom(), area.right())),
                                       QItemSelectionModel::ClearAndSelect);
        grid->scrollTo(cursor);
        QStringList names{columnName(column) + (descending ? " ↓" : " ↑")};
        for (auto item : thenBy) {
            const auto level = item.toObject();
            names << columnName(level["column"].toInt() - 1) + (level["descending"].toBool() ? " ↓" : " ↑");
        }
        message(QString("Сортировка %1 по столбцам %2").arg(ref, names.join(", ")));
    }
    void sortRange(bool descending) {
        if (!commitPending() || cells->locked)
            return;
        if (filterMasksRows)
            throw QString("Сначала снимите условия фильтра на вкладке «Данные».");
        const auto area = dataArea();
        SortDialog dialog(this, indexForSheet(), area, grid->currentIndex().column(), descending);
        if (dialog.exec() == QDialog::Accepted)
            applySort(dialog.area(), dialog.column(), dialog.hasHeader(), dialog.descending(),
                      dialog.thenBy(), dialog.caseSensitive());
    }
    void updateInfo(const Obj &value) {
        info = value;
        undoButton->setEnabled(info["can_undo"].toBool());
        redoButton->setEnabled(info["can_redo"].toBool());
        cells->locked = info["read_only"].toBool() || cells->sheet.layout["protected"].toBool();
        updateFilters();
        for (auto tool : insertTools)
            tool->setEnabled(!cells->locked);
        sortAscending->setEnabled(!cells->locked);
        sortDescending->setEnabled(!cells->locked);
        recalcNotice->setVisible(info["requires_excel_recalc"].toBool());
        replaceOne->setEnabled(!cells->locked);
        replaceAll->setEnabled(!cells->locked);
        formula->setReadOnly(cells->locked && !formulaPending);
        state->setText(cells->locked ? "Только чтение"
                       : partial     ? "Расчёт неполный — проверьте формулы"
                                     : info["format"].toString("xlsx").toUpper());
    }
    static QString firstWorksheet(const Obj &details) {
        const auto charts = details["chart_sheets"].toArray();
        for (const auto name : details["sheets"].toArray())
            if (!charts.contains(name))
                return name.toString();
        throw QString("Нет доступных листов с ячейками.");
    }
    void updateTabs() {
        QSignalBlocker guard(sheets);
        while (sheets->count())
            sheets->removeTab(0);
        for (auto sheet : info["sheets"].toArray()) {
            auto name = sheet.toString();
            int idx = sheets->addTab(QString(name).replace("&", "&&"));
            sheets->setTabData(idx, name);
            if (info["chart_sheets"].toArray().contains(name)) {
                sheets->setTabIcon(idx, glyph("green-chart"));
                sheets->setTabToolTip(idx, "Открыть лист диаграммы в отдельном окне");
            }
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
        QList<QRect> spans;
        for (auto ref : layout["merges"].toArray()) {
            auto parts = ref.toString().split(':');
            if (parts.size() != 2)
                continue;
            auto a = position(parts.first()), b = position(parts.last());
            if (a.x() >= 0 && b.x() >= a.x() && b.y() >= a.y() && a != b) {
                grid->setSpan(a.y(), a.x(), b.y() - a.y() + 1, b.x() - a.x() + 1);
                spans.append(QRect(a, b));
            }
        }
        grid->doItemsLayout();
        grid->setPanes(layout["pane"].toObject(), spans);
        grid->viewport()->update();
    }
    void showSheet(Sheet sheet, const Obj &details, bool reset = true) {
        navigation.reset();
        if (reset && !cells->sheet.name.isEmpty() && cells->sheet.name != sheet.name)
            views.insert(cells->sheet.name, {grid->currentIndex(), grid->horizontalScrollBar()->value(),
                                             grid->verticalScrollBar()->value()});
        pictures->reset();
        cells->sheet = std::move(sheet);
        if (cells->sheet.incompletePictures)
            message("Некоторые рисунки не показаны. Они остаются в книге.");
        if (!formulaPending)
            formulaSheet = cells->sheet.name;
        grid->origin = formulaSheet;
        grid->shown = cells->sheet.name;
        updateInfo(details);
        if (grid->formatPainting() && (cells->locked || cells->sheet.styleDigest != brushDigest))
            cancelBrush();
        updateTabs();
        cells->invalidate();
        refreshDimensions();
        if (reset) {
            const auto view = views.value(cells->sheet.name, {cells->index(0, 0), 0, 0});
            grid->selectionModel()->setCurrentIndex(view.cursor, QItemSelectionModel::ClearAndSelect);
            grid->horizontalScrollBar()->setValue(view.x);
            grid->verticalScrollBar()->setValue(view.y);
        }
        sync();
        if (formulaPending) {
            grid->updateFormula(true);
            formula->setFocus();
        } else {
            grid->setFocus();
        }
    }
    void loadDocument(const QString &name, bool asTemplate) override {
        Sheet sheet;
        Obj details;
        worker.run([&](Engine &e) {
            Engine next;
            details = next.open(name, "xlsx", asTemplate);
            sheet.read(next, firstWorksheet(details));
            e = std::move(next);
        });
        cancelBrush();
        partial = false;
        formulaPending = false;
        views.clear();
        cells->sheet.name.clear();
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
        if (info["chart_sheets"].toArray().contains(name)) {
            // A chartsheet has no cell grid. Keep the underlying worksheet
            // and its selection intact, including a pending formula draft.
            {
                const QSignalBlocker guard(sheets);
                for (int i = 0; i < sheets->count(); ++i)
                    if (sheets->tabData(i).toString() == cells->sheet.name) {
                        sheets->setCurrentIndex(i);
                        break;
                    }
            }
            attempt([&] { SheetCharts::show(this, worker, name); });
            if (formulaPending)
                formula->setFocus();
            else
                grid->setFocus();
            return;
        }
        if (!attempt([&] {
                Sheet sheet;
                worker.run([&](Engine &e) { sheet.read(e, name); }, !formulaPending);
                showSheet(std::move(sheet), info);
            }))
            updateTabs();
    }
    Obj change(Obj command, QString target = {}) {
        grid->finish();
        Sheet sheet;
        Obj details, report;
        auto name = target.isEmpty() ? cells->sheet.name : target;
        const auto previous = info["sheets"].toArray();
        worker.run([&](Engine &e) {
            report = e.request(command).toObject();
            try {
                details = e.request({{"op", "info"}}).toObject();
                auto names = details["sheets"].toArray();
                if (!names.contains(name) && previous.size() == names.size())
                    for (int i = 0; i < names.size(); ++i)
                        if (previous.at(i) == name) {
                            name = names.at(i).toString();
                            break;
                        }
                if (!names.contains(name) || details["chart_sheets"].toArray().contains(name))
                    name = firstWorksheet(details);
                sheet.read(e, name);
            } catch (...) {
                e.request({{"op", command["op"] == "undo" ? "redo" : "undo"}});
                throw;
            }
        });
        if (report.contains("coverage"))
            calculation(report);
        dirty(true);
        bool reset = sheet.name != cells->sheet.name;
        const auto names = details["sheets"].toArray();
        if (previous.size() == names.size()) {
            for (int i = 0; i < names.size(); ++i) {
                auto oldName = previous.at(i).toString(), newName = names.at(i).toString();
                if (oldName == newName)
                    continue;
                if (views.contains(oldName))
                    views.insert(newName, views.take(oldName));
                if (oldName == cells->sheet.name && newName == sheet.name)
                    reset = false;
            }
        }
        showSheet(std::move(sheet), details, reset);
        return report;
    }
    void history(bool redo) override { change({{"op", redo ? "redo" : "undo"}}); }
    void addSheet() {
        bool ok = false;
        auto text = QInputDialog::getText(this, "Новый лист", "Название листа", QLineEdit::Normal,
                                          "Лист" + QString::number(sheets->count() + 1), &ok);
        if (ok && !text.isEmpty())
            change({{"op", "add_sheet"}, {"name", text}}, text);
    }
    void renameSheet(const QString &oldName, const QString &name) {
        if (oldName.isEmpty() || oldName == name)
            return;
        if (name.trimmed().isEmpty() || name.size() > 31 || name.startsWith('\'') ||
            name.endsWith('\'') || name.contains(QRegularExpression(R"([\\/:?*\[\]])")))
            throw QString("Укажите название до 31 знака без символов \\ / : ? * [ ] и апострофов по краям.");
        for (auto sheet : info["sheets"].toArray())
            if (sheet.toString() != oldName && sheet.toString().compare(name, Qt::CaseInsensitive) == 0)
                throw QString("В книге уже есть лист с таким названием.");
        change({{"op", "rename_sheet"}, {"sheet", oldName}, {"name", name}},
               oldName == cells->sheet.name ? name : cells->sheet.name);
    }
    void promptRename(QString oldName) {
        if (oldName.isEmpty() || !commitPending())
            return;
        bool ok = false;
        auto name = QInputDialog::getText(this, "Переименовать лист", "Новое название",
                                          QLineEdit::Normal, oldName, &ok);
        if (ok)
            renameSheet(oldName, name);
    }
    void layoutCommand(Obj item) {
        if (cells->locked)
            throw QString("Изменения запрещены на этом листе.");
        change({{"op", "change_layout"}, {"sheet", cells->sheet.name}, {"changes", Array{item}}});
    }
    void freeze(int rows, int columns) {
        if (!commitPending())
            return;
        if (rows < 0 || columns < 0)
            throw QString("Выберите ячейку на листе.");
        layoutCommand({{"action", "freeze"}, {"rows", rows}, {"columns", columns}});
        if (rows || columns) {
            grid->scrollTo(grid->currentIndex());
            if ((rows && grid->verticalHeader()->sectionPosition(rows) >= grid->viewport()->height() - 32) ||
                (columns && grid->horizontalHeader()->sectionPosition(columns) >= grid->viewport()->width() - 32))
                message("Область сохранена. Уменьшите масштаб, чтобы увидеть закрепление.");
        }
    }
    void formatCells(const Obj &preset, bool merge) {
        if (cells->locked)
            throw QString("Изменения запрещены на этом листе.");
        Array changes;
        auto ranges = grid->selectionModel()->selection();
        if (ranges.isEmpty() && grid->currentIndex().isValid())
            ranges.append(QItemSelectionRange(grid->currentIndex()));
        if (ranges.size() > 128)
            throw QString("Выберите до 128 диапазонов.");
        qint64 count = 0;
        for (const auto &range : ranges) {
            count += qint64(range.width()) * range.height();
            if (count > 100000)
                throw QString("Выберите до 100 000 ячеек.");
            changes.append(Obj{{"action", merge ? "patch_style" : "style"},
                               {"range", reference(range)}, {"format", preset}});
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
    void calculation(const Obj &report) {
        partial = report["coverage"] == "partial";
        if (report["errors"].toInt() > 0)
            message(QString("Ошибок в формулах — %1").arg(report["errors"].toInt()));
    }
    bool write(int r, int c, const Array &matrix) {
        if (cells->locked || matrix.isEmpty())
            return false;
        return attempt([&] {
            Obj report, details;
            Sheet refreshed = cells->sheet;
            Obj edit{{"sheet", cells->sheet.name}, {"at", address(r, c)}, {"values", matrix}};
            worker.run([&](Engine &e) {
                report = e.request({{"op", "excel"}, {"edits", Array{edit}}}).toObject();
                details = e.request({{"op", "info"}}).toObject();
                refreshed.refreshScales(e);
            });
            cells->sheet = std::move(refreshed);
            calculation(report);
            updateInfo(details);
            navigation.reset();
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
        auto fmt = cells->sheet.displayedFormat(idx.row(), idx.column());
        if (const auto table = cells->sheet.tables.at(idx.row(), idx.column())) {
            QString hint = QString("Таблица Excel %1   ·   %2\nИзменить оформление — Ctrl+T")
                               .arg(table->name(), table->info["range"].toString());
            if (table->info["auto_filter"].isObject() &&
                !table->info["auto_filter"].toObject()["supported"].toBool())
                hint += "\nПараметры фильтра сохраняются в книге. Для изменения откройте её в Excel.";
            location->setToolTip(hint.toHtmlEscaped().replace("\n", "<br>"));
        } else
            location->setToolTip("Ячейка, диапазон или имя таблицы Excel на листе (Ctrl+G)");
        bold->setChecked(fmt["bold"].toBool());
        italic->setChecked(fmt["italic"].toBool());
        underline->setChecked(fmt["underline"].toBool());
        if (family && !family->hasFocus())
            family->setEditText(fmt["family"].toString("Liberation Sans"));
        points->setEditText(QString::number(fmt["points"].toDouble(11)));
        numbers->setCurrentIndex(fmt.contains("number_format_code")
                                     ? numbers->findData(-1)
                                     : qMax(0, numbers->findData(fmt["number_format"].toInt())));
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
        selectionStats.clear();
        detail->setToolTip({});
        if (grid->formatPainting()) {
            detail->setText(repeatBrush ? "Формат по образцу   •   Выбирайте диапазоны   •   Esc — выход"
                                        : "Формат по образцу   •   Выделите ячейки мышью или нажмите Enter   •   Esc — отмена");
            return;
        }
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
        selectionStats.append(qMakePair(QString("Ячеек"), QString::number(count)));
        detail->setToolTip("Правая кнопка мыши — скопировать показатель выделения");
        if (count > 4096) {
            detail->setText(QString("Выделено ячеек   %1").arg(count));
            return;
        }
        double sum = 0, smallest = 0, largest = 0;
        int n = 0;
        for (const auto &range : ranges)
            for (int r = range.top(); r <= range.bottom(); r++) {
                if (hiddenByFilter(r)) {
                    count -= range.width();
                    continue;
                }
                for (int c = range.left(); c <= range.right(); c++) {
                    const auto v = cells->cell(r, c).value("value");
                    if (v.isDouble()) {
                        const double value = v.toDouble();
                        smallest = n ? qMin(smallest, value) : value;
                        largest = n ? qMax(largest, value) : value;
                        sum += value;
                        ++n;
                    }
                }
            }
        auto ru = QLocale(QLocale::Russian);
        auto text = QString("Ячеек   %1    •    Чисел   %2").arg(count).arg(n);
        if (n)
            text += QString("    •    Среднее   %1    •    Сумма   %2")
                        .arg(ru.toString(sum / n, 'g', 12), ru.toString(sum, 'g', 12));
        detail->setText(text);
        // Keep the clipboard value usable as a numeric input, without thousands separators.
        ru.setNumberOptions(QLocale::OmitGroupSeparator);
        selectionStats[0].second = QString::number(count);
        selectionStats.append(qMakePair(QString("Чисел"), QString::number(n)));
        if (n) {
            auto add = [&](QString name, double value) {
                selectionStats.append(qMakePair(name, ru.toString(value, 'g', 15)));
            };
            add("Среднее", sum / n);
            add("Сумма", sum);
            add("Минимум", smallest);
            add("Максимум", largest);
        }
    }
    void goTo() {
        QString destination = location->text().trimmed();
        for (const auto &table : cells->sheet.tables.objects)
            if (destination.compare(table.name(), Qt::CaseInsensitive) == 0) {
                destination = table.info["range"].toString();
                break;
            }
        const auto parts = destination.split(':');
        auto a = position(parts.first()), b = position(parts.last());
        if (a.x() < 0 || b.x() < 0 || parts.size() > 2) {
            message("Укажите ячейку или диапазон, например A1 или B2:D10");
            sync();
            return;
        }
        auto idx = cells->index(qMin(a.y(), b.y()), qMin(a.x(), b.x()));
        auto last = cells->index(qMax(a.y(), b.y()), qMax(a.x(), b.x()));
        grid->setCurrentIndex(idx);
        grid->selectionModel()->select(QItemSelection(idx, last), QItemSelectionModel::ClearAndSelect);
        grid->scrollTo(idx);
        sync();
        grid->setFocus();
    }
    const SheetIndex &indexForSheet() {
        if (!navigation) {
            auto next = std::make_unique<SheetIndex>();
            const auto name = cells->sheet.name;
            worker.run([&](Engine &e) { next->read(e, name); });
            navigation = std::move(next);
        }
        return *navigation;
    }
    void jump(int direction, bool extendSelection) {
        auto current = grid->currentIndex();
        if (!current.isValid())
            return;
        const auto dest = direction == Qt::Key_Home
                              ? QPoint()
                              : indexForSheet().jump({current.column(), current.row()}, direction);
        auto idx = cells->index(dest.y(), dest.x());
        if (extendSelection) {
            auto area = selection();
            int r = current.row() == area.top() ? area.bottom() : area.top();
            int c = current.column() == area.left() ? area.right() : area.left();
            auto first = cells->index(qMin(r, idx.row()), qMin(c, idx.column()));
            auto last = cells->index(qMax(r, idx.row()), qMax(c, idx.column()));
            grid->selectionModel()->setCurrentIndex(idx, QItemSelectionModel::NoUpdate);
            grid->selectionModel()->select(QItemSelection(first, last), QItemSelectionModel::ClearAndSelect);
        } else
            grid->selectionModel()->setCurrentIndex(idx, QItemSelectionModel::ClearAndSelect);
        grid->scrollTo(idx);
    }
    void openSearch(bool replacing = false) {
        if (!commitPending())
            return;
        replaceToggle->setChecked(replacing);
        replaceBar->setVisible(replacing);
        includeFormulas->setVisible(!replacing);
        findBar->show();
        findTerm->setFocus();
        findTerm->selectAll();
    }
    QBitArray hiddenRows() const {
        if (!grid->verticalHeader()->sectionsHidden())
            return {};
        // Copy the visibility mask before handing search to the worker.
        QBitArray hidden(Rows);
        for (int r : customRows)
            if (grid->isRowHidden(r))
                hidden.setBit(r);
        return hidden;
    }
    void findCell(bool backwards) {
        if (findTerm->text().isEmpty()) {
            findTerm->setFocus();
            return;
        }
        auto idx = grid->currentIndex();
        const auto pos = indexForSheet().find({idx.column(), idx.row()}, findTerm->text(), backwards,
                                              includeFormulas->isChecked(), exact->isChecked(),
                                              matchCase->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive,
                                              replaceBar->isVisible(), hiddenRows());
        if (pos.x() < 0) {
            message("Совпадений на этом листе нет");
            return;
        }
        idx = cells->index(pos.y(), pos.x());
        grid->selectionModel()->setCurrentIndex(idx, QItemSelectionModel::ClearAndSelect);
        grid->scrollTo(idx, QAbstractItemView::EnsureVisible);
    }
    void replaceCells(bool all) {
        if (cells->locked || !commitPending())
            return;
        const auto term = findTerm->text(), replacement = replaceTerm->text();
        if (term.isEmpty()) {
            findTerm->setFocus();
            return;
        }
        const auto idx = grid->currentIndex();
        const QPoint current(idx.column(), idx.row());
        const auto sheet = cells->sheet.name;
        const auto sensitivity = matchCase->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive;
        const bool whole = exact->isChecked();
        const auto &index = indexForSheet();
        Array edits;
        QPoint next(-1, -1);
        const auto hidden = hiddenRows();
        worker.run([&](Engine &) {
            edits = index.replacements(sheet, current, term, replacement, all, whole, sensitivity, hidden);
            if (!all)
                next = index.find(current, term, false, false, whole, sensitivity, true, hidden);
        });
        if (!edits.isEmpty()) {
            change({{"op", "excel"}, {"edits", edits}});
            message(QString("Изменено ячеек — %1").arg(edits.size()) +
                    (hidden.isEmpty() ? QString() : ". Скрытые строки пропущены."));
        } else if (next.x() < 0 || next == current) {
            message(hidden.isEmpty() ? "Нет текстовых ячеек для замены"
                                     : "В видимых строках нет текстовых ячеек для замены");
        } else {
            message("Найдено совпадение. Нажмите «Заменить», чтобы изменить эту ячейку.");
        }
        if (next.x() >= 0 && next != current) {
            auto target = cells->index(next.y(), next.x());
            grid->selectionModel()->setCurrentIndex(target, QItemSelectionModel::ClearAndSelect);
            grid->scrollTo(target);
        }
        replaceTerm->setFocus();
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
        formulaSelection = grid->selectionModel()->selection();
        grid->updateFormula(true);
        formula->setFocus();
        formula->setSelection(fn.size() + 2, range.size());
    }
    void clearRange() {
        if (pictures->selectedImage()) {
            pictures->remove();
            return;
        }
        auto area = selection();
        if (!area.isValid())
            return;
        if (qint64(area.width()) * area.height() > 100000)
            throw QString("Выделите до 100 000 ячеек.");
        Array line, rows;
        for (int c = 0; c < area.width(); ++c)
            line.append(QJsonValue::Null);
        if (!filterMasksRows) {
            for (int r = 0; r < area.height(); ++r)
                rows.append(line);
            write(area.top(), area.left(), rows);
            return;
        }
        if (cells->locked)
            return;
        // Never clear a hidden filter result when deleting the visible rows.
        // Each contiguous run is an edit in one undoable transaction.
        Array edits;
        for (int r = area.top(); r <= area.bottom();) {
            if (hiddenByFilter(r)) {
                ++r;
                continue;
            }
            int first = r;
            rows = {};
            while (r <= area.bottom() && !hiddenByFilter(r)) {
                rows.append(line);
                ++r;
            }
            edits.append(Obj{{"sheet", cells->sheet.name}, {"at", address(first, area.left())},
                             {"values", rows}});
        }
        if (!edits.isEmpty())
            change({{"op", "excel"}, {"edits", edits}});
    }
    const QString clipType = "application/x-rusty-office-cells-v1";
    Obj readBlock(QRect source) {
        Obj content;
        const Obj request{{"op", "copy_range"},
                          {"sheet", cells->sheet.name},
                          {"at", address(source.top(), source.left())},
                          {"rows", source.height()},
                          {"columns", source.width()}};
        worker.run([&](Engine &e) { content = e.request(request).toObject(); });
        return content;
    }
    // A dense paste cannot skip hidden rows without changing the mapping
    // of relative references. Check the actual footprint before any write.
    void requireVisibleRows(int first, int count) const {
        if (first < 0 || count < 0 || first > Rows - count)
            throw QString("Диапазон выходит за пределы листа.");
        if (!grid->verticalHeader()->sectionsHidden())
            return;
        for (int r = first; r < first + count; ++r)
            if (grid->isRowHidden(r))
                throw QString("Строка %1 скрыта. Снимите условия фильтра или выберите непрерывный "
                              "диапазон видимых строк. Изменения не внесены.").arg(r + 1);
    }
    // Keep source cells outside the write. Repeating the block in Rust makes
    // the whole gesture a single undo step, without touching the clipboard.
    enum class FillMode { Command, Drag, CopyDrag };
    void extend(QRect source, QRect target, FillMode mode = FillMode::Command) {
        if (cells->locked || formulaPending || !source.isValid() || !target.isValid())
            return;
        const auto all = source.united(target);
        requireFillArea(target, source);
        auto content = readBlock(source);
        Obj fill{{"rows", target.height()}, {"columns", target.width()}};
        if (mode != FillMode::Command) {
            fill["direction"] = target.bottom() < source.top() ? "up"
                              : target.top() > source.bottom() ? "down"
                              : target.right() < source.left() ? "left" : "right";
            if (mode == FillMode::CopyDrag)
                fill["copy"] = true;
        }
        content["fill"] = fill;
        change({{"op", "paste_range"},
                {"sheet", cells->sheet.name},
                {"at", address(target.top(), target.left())},
                {"content", content},
                {"mode", content["formatting"].isObject() ? "all" : "formulas"}});
        grid->selectionModel()->select(QItemSelection(cells->index(all.top(), all.left()),
                                                     cells->index(all.bottom(), all.right())),
                                       QItemSelectionModel::ClearAndSelect);
    }
    void fillSelection(bool vertical, bool reverse = false) {
        if (cells->locked || !commitPending())
            return;
        const auto area = selection();
        if (!area.isValid())
            return;
        QRect target(area.left(), area.top(), area.width(), area.height());
        QRect source = target;
        if (vertical) {
            if (target.height() == 1)
                source.translate(0, reverse ? 1 : -1);
            else if (reverse) {
                source.setTop(target.bottom());
                target.adjust(0, 0, 0, -1);
            } else {
                source.setHeight(1);
                target.adjust(0, 1, 0, 0);
            }
        } else {
            if (target.width() == 1)
                source.translate(reverse ? 1 : -1, 0);
            else if (reverse) {
                source.setLeft(target.right());
                target.adjust(0, 0, -1, 0);
            } else {
                source.setWidth(1);
                target.adjust(1, 0, 0, 0);
            }
        }
        if (source.left() < 0 || source.top() < 0)
            throw QString("Выберите диапазон с исходными данными сверху или слева.");
        if (source.right() >= Columns || source.bottom() >= Rows)
            throw QString("Выберите диапазон с исходными данными снизу или справа.");
        extend(source, target);
    }
    bool hiddenByFilter(int row) const {
        if (!filterMasksRows || !grid->isRowHidden(row))
            return false;
        if (cells->sheet.layout["tables"].isNull() ||
            (row > grid->filterArea.top() && row <= grid->filterArea.bottom()))
            return true;
        if (!grid->filterArea.isValid() && cells->sheet.layout["auto_filter"].isObject())
            return true;
        for (const auto &table : cells->sheet.tables.objects)
            if (table.info["filtered"].toBool() && row > table.area.top() &&
                row <= table.area.bottom() - int(table.totals()))
                return true;
        return false;
    }
    void copyVisible() {
        if (!commitPending())
            return;
        const auto area = selection();
        if (!area.isValid())
            return;
        if (qint64(area.width()) * area.height() > 100000)
            throw QString("Выберите до 100 000 ячеек.");
        // Project the values into a dense rectangle. Do not retain formula
        // text, styles or any hidden cell contents in the private MIME type.
        const auto source = readBlock({area.left(), area.top(), area.width(), area.height()});
        const auto values = source["values"].toArray();
        Array rows;
        QStringList lines;
        for (int r = area.top(); r <= area.bottom(); ++r) {
            if (grid->isRowHidden(r))
                continue;
            const auto original = values.at(r - area.top()).toArray();
            Array row;
            QStringList line;
            for (int c = area.left(); c <= area.right(); ++c) {
                if (grid->isColumnHidden(c))
                    continue;
                auto value = original.at(c - area.left());
                row.append(value);
                if (value.isDouble())
                    line << NumberFormat::display(value.toDouble(), cells->sheet.displayedFormat(r, c),
                                                  cells->sheet.layout["date1904"].toBool());
                else if (value.isBool())
                    line << (value.toBool() ? "ИСТИНА" : "ЛОЖЬ");
                else
                    line << value.toString();
            }
            if (!row.isEmpty()) {
                rows.append(row);
                lines.append(line.join('\t'));
            }
        }
        if (rows.isEmpty())
            throw QString("В выделении нет видимых ячеек.");
        Obj content{{"values", rows}, {"origin", address(area.top(), area.left())}};
        Obj clip{{"content", content}, {"input", rows}, {"cut", false}, {"values_only", true}};
        auto mime = new QMimeData;
        mime->setText(lines.join('\n'));
        mime->setData(clipType, QJsonDocument(clip).toJson(QJsonDocument::Compact));
        QApplication::clipboard()->setMimeData(mime);
        message(QString("Скопировано видимых строк — %1").arg(rows.size()));
    }
    void copy(bool cut = false) {
        if (pictures->selectedImage()) {
            pictures->copy(cut);
            return;
        }
        if ((cut && cells->locked) || !commitPending())
            return;
        auto area = selection();
        if (!area.isValid())
            return;
        if (qint64(area.width()) * area.height() > 100000)
            throw QString("Скопируйте не более 100 000 ячеек за раз.");
        if (cut)
            for (int r = area.top(); r <= area.bottom(); ++r)
                if (hiddenByFilter(r))
                    throw QString("Для вырезания выделите непрерывный блок видимых строк.");
        Obj content;
        try {
            content = readBlock({area.left(), area.top(), area.width(), area.height()});
        } catch (const QString &) {
            if (cut)
                throw;
            message("Доступна только текстовая копия. Проверьте формулы и стили.");
        }
        if (cut) {
            const auto expressions = content.value("formulas").toObject();
            for (const auto &expr : expressions)
                if (expr.isNull())
                    throw QString("Формулу массива нельзя вырезать по частям. Скопируйте только значения.");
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
        if (!commitPending())
            return;
        auto area = selection();
        auto data = QApplication::clipboard()->mimeData();
        if (!data || cells->locked || !area.isValid())
            return;
        if (mode.isEmpty() && !data->hasFormat(clipType) &&
            (data->hasImage() || data->hasFormat("image/png")) &&
            !(data->hasHtml() && data->html().contains("<table", Qt::CaseInsensitive))) {
            pictures->paste();
            return;
        }
        auto at = address(area.top(), area.left());
        if (data->hasFormat(clipType)) {
            auto clip = QJsonDocument::fromJson(data->data(clipType)).object();
            if (clip.isEmpty())
                throw QString("Не удалось прочитать данные ячеек.");
            Obj content = clip["content"].toObject();
            const bool cut = clip["cut"].toBool();
            const bool modern = content["origin"].isString();
            if (mode == "input" || (mode.isEmpty() && cut && !modern)) {
                auto input = clip["input"].toArray();
                requireVisibleRows(area.top(), input.size());
                write(area.top(), area.left(), input);
                return;
            }
            if (mode.isEmpty()) {
                if (clip["values_only"].toBool())
                    mode = "values";
                else if (!modern)
                    mode = "source";
                else if (cut)
                    mode = "move";
                else
                    mode = content["formatting"].isObject() ? "all" : "formulas";
            }
            content.remove("fill");
            auto rows = content["values"].toArray();
            int height = rows.size(), width = rows.at(0).toArray().size();
            if (!cut && modern && height && width && area.height() % height == 0 &&
                area.width() % width == 0 && (area.height() > height || area.width() > width)) {
                if (qint64(area.height()) * area.width() > 100000)
                    throw QString("За один раз можно вставить до 100 000 ячеек.");
                content["fill"] = Obj{{"rows", area.height()}, {"columns", area.width()}};
                height = area.height();
            }
            requireVisibleRows(area.top(), height);
            change({{"op", "paste_range"},
                    {"sheet", cells->sheet.name},
                    {"at", at},
                    {"content", content},
                    {"mode", mode}});
            return;
        }
        if (mode == "formulas")
            throw QString("Для переноса формул со сдвигом скопируйте ячейки в Green.");
        if (data->hasHtml() && mode != "input" && (mode != "values" || !data->hasText())) {
            const auto html = data->html();
            // Word exports paragraph and document defaults as cell styles.
            // Keep the destination workbook's formats unless the user asks
            // for source formatting. QRichText covers tables copied in Blue.
            static const QRegularExpression wordMarkup(
                R"(<[^<>]*(?:urn:schemas-microsoft-com:office:word|Microsoft\s+Word|Mso(?:Normal|Table)|Word\.Document|qrichtext|LibreOffice[^<>]+Writer))",
                QRegularExpression::CaseInsensitiveOption);
            static const QRegularExpression sheetMarkup(
                R"(<[^<>]*(?:urn:schemas-microsoft-com:office:excel|Microsoft\s+Excel|Excel\.Sheet|LibreOffice[^<>]+Calc))",
                QRegularExpression::CaseInsensitiveOption);
            const auto prefix = html.left(65536);
            const bool fromWord = wordMarkup.match(prefix).hasMatch() && !sheetMarkup.match(prefix).hasMatch();
            const bool keepTarget = mode.isEmpty() &&
                                    (fromWord || cells->sheet.tables.at(area.top(), area.left()) ||
                                     cells->sheet.layout["tables"].isNull());
            auto content = htmlCells(html, mode == "values", keepTarget || mode == "values");
            if (keepTarget)
                mode = "values";
            if (!content.isEmpty()) {
                const auto rows = content["values"].toArray();
                requireVisibleRows(area.top(), rows.size());
                if (mode.isEmpty()) {
                    const QRect destination(area.left(), area.top(), rows.first().toArray().size(), rows.size());
                    for (const auto &table : cells->sheet.tables.objects)
                        if (table.area.intersects(destination)) {
                            mode = "values";
                            break;
                        }
                }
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
        text.replace("\r\n", "\n").replace('\r', '\n');
        requireVisibleRows(area.top(), text.count('\n') + int(!text.endsWith('\n')));
        if (mode == "values") {
            change({{"op", "paste_tsv"}, {"sheet", cells->sheet.name}, {"at", at}, {"text", text}});
            return;
        }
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
        option("Формулы и значения без оформления", "formulas");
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
    void searchBar();
    void renderWorkbook(const Action &operation);
    void printWorkbook(bool preview);
    void savePdf(const QString &name);
    void previewWorkbook();
    void tools();
    void gridSetup();

public:
    Green() : OfficeWindow("Green") {
        tools();
        formulaBar();
        searchBar();
        recalcNotice->setStyleSheet("background:#fff3d4;color:#744704;padding:5px 12px");
        recalcNotice->setWordWrap(true);
        recalcNotice->hide();
        body->addWidget(recalcNotice);
        gridSetup();
        pictures = new PictureLayer(this, grid, cells);
        pictures->canUse = [this] { return !formulaPending && !grid->editing() && !worker.busy(); };
        pictures->apply = [this](Obj op) {
            return commitPending() ? change(op) : Obj{};
        };
        pictureTools(insertRibbon);
    }
    friend class GreenDataTest;
    friend class GreenTest;
    friend class GreenSortTest;
    friend class GreenStructureTest;
    friend class GreenQuickEditTest;
    friend class GreenPictureTest;
    friend class GreenFunctionsTest;
    friend class GreenBordersTest;
    friend class GreenExcelTableTest;
};

#include "sheet_actions.h"
#include "data_tools.h"
#include "quick_edit.h"
#include "picture_tools.h"
#include "table_format.h"
#include "border_tools.h"

// Do not retain consent past a single modal preview or export. Page requests
// within the dialog share the PDF cached by the Rust rendering session.
void Green::renderWorkbook(const Action &operation) {
    auto configure = [&](QString engine) {
        worker.run([&](Engine &e) {
            e.file({{"op", "configure_rendering"}, {"settings", Obj{{"engine", engine}}}});
        });
    };
    try {
        configure("libreoffice");
        operation();
    } catch (...) {
        configure("native");
        throw;
    }
    configure("native");
}

void Green::printWorkbook(bool preview) {
    if (!commitPending())
        return;
    if (info["format"] != "xlsx")
        throw QString("Для просмотра и экспорта в PDF нужна книга XLSX без макросов.");
    if (QMessageBox::question(this, "Внешняя обработка книги",
                              "Green передаст копию книги с текущими правками установленному LibreOffice. "
                              "Открывайте так только книги из доверенных источников. Продолжить?",
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    if (preview)
        renderWorkbook([this] { previewWorkbook(); });
    else {
        auto name = destination("pdf");
        if (!name.isEmpty())
            renderWorkbook([&] { savePdf(name); });
    }
}

void Green::savePdf(const QString &name) {
    QByteArray pdf;
    worker.run([&](Engine &e) { pdf = e.output("pdf"); });
    writeBytes(name, pdf);
    message("PDF сохранён");
}

void Green::previewWorkbook() {
    int total = 0;
    worker.run([&](Engine &e) { total = e.request({{"op", "pages"}}).toInt(); });
    previewPages(total, [this](int n) {
        QByteArray png;
        worker.run([&](Engine &e) { png = e.output("png", n); });
        return png;
    }, [this] {
        QByteArray pdf;
        worker.run([&](Engine &e) { pdf = e.output("pdf"); });
        return pdf;
    });
}

void Green::searchBar() {
    auto layout = column(findBar, 4);
    layout->setContentsMargins(10, 4, 10, 4);
    auto line = row(nullptr, 6);
    layout->addLayout(line);
    findTerm->addAction(glyph("search", accent), QLineEdit::LeadingPosition);
    findTerm->setPlaceholderText("Найти на листе");
    findTerm->setClearButtonEnabled(true);
    line->addWidget(findTerm, 1);
    button(line, "chevron-up", "Найти предыдущее (Shift+Enter)", [this] { findCell(true); });
    button(line, "chevron-down", "Найти следующее (Enter)", [this] { findCell(false); });
    replaceToggle = button(line, "replace", "Замена (Ctrl+H)",
                            [this] { openSearch(replaceToggle->isChecked()); }, false, true);
    line->addWidget(includeFormulas);
    line->addWidget(exact);
    line->addWidget(matchCase);
    auto closeFind = [this] {
        findBar->hide();
        grid->setFocus();
    };
    button(line, "x", "Закрыть поиск (Esc)", closeFind);
    auto replace = row(replaceBar, 6);
    replaceTerm->setPlaceholderText("Заменить на…");
    replaceTerm->setClearButtonEnabled(true);
    replace->addWidget(replaceTerm, 1);
    replace->addWidget(new QLabel("Только текст на текущем листе"));
    replace->addWidget(replaceOne);
    replace->addWidget(replaceAll);
    layout->addWidget(replaceBar);
    replaceBar->hide();
    connect(replaceOne, &QPushButton::clicked, this, [this] { attempt([this] { replaceCells(false); }); });
    connect(replaceAll, &QPushButton::clicked, this, [this] { attempt([this] { replaceCells(true); }); });
    connect(replaceTerm, &QLineEdit::returnPressed, replaceOne, &QPushButton::click);
    connect(findTerm, &QLineEdit::returnPressed, this, [this] { attempt([this] { findCell(false); }); });
    auto escape = new QShortcut(Qt::Key_Escape, findBar);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, closeFind);
    auto previous = new QShortcut(QKeySequence("Shift+Return"), findTerm);
    previous->setContext(Qt::WidgetShortcut);
    connect(previous, &QShortcut::activated, this, [this] { attempt([this] { findCell(true); }); });
    shortcut(QKeySequence::Find, [this] { openSearch(); });
    shortcut(QKeySequence("Ctrl+H"), [this] { openSearch(true); });
    body->addWidget(findBar);
    findBar->hide();
}

void Green::insertFunction() {
    if (cells->locked && !formulaPending)
        return;
    QScopedValueRollback<bool> guard(filling, true);
    grid->transferDraft();
    const bool editing = formulaPending;
    const auto text = formula->text();
    const int caret = formula->cursorPosition();
    const int selected = editing ? formula->selectionStart() : -1;
    Functions::Dialog dialog(this, text, caret, selected, formula->selectedText().size(), editing);
    if (dialog.exec() != QDialog::Accepted) {
        if (editing) {
            formula->setFocus();
            if (selected >= 0)
                formula->setSelection(selected, formula->selectedText().size());
            else
                formula->setCursorPosition(caret);
        } else
            grid->setFocus();
        return;
    }
    if (!editing)
        grid->startFormula(dialog.draft());
    else {
        formula->selectAll();
        formula->insert(dialog.draft());
        formula->setFocus();
    }
    formula->setCursorPosition(dialog.cursor());
    grid->updateFormula(true);
    assist->refresh();
}

void Green::formulaBar() {
    auto bar = new QWidget;
    bar->setObjectName("formulaBar");
    auto line = row(bar, 5);
    line->setContentsMargins(10, 3, 10, 4);
    location->setFixedWidth(110);
    location->setAlignment(Qt::AlignCenter);
    location->setToolTip("Ячейка или диапазон, например B2:D10 (Ctrl+G)");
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
    auto fx = button(line, "square-function", "Вставить функцию", [this] { insertFunction(); });
    fx->setObjectName("insertFx");
    fx->setText("ƒx");
    fx->setToolButtonStyle(Qt::ToolButtonTextOnly);
    fx->setFixedWidth(38);
    fx->setStyleSheet("font: italic bold 18px 'Liberation Serif'; color:#107354;padding:0;");
    fx->setToolTip("Вставить функцию (Shift+F3)");
    insertTools << fx;
    shortcut(QKeySequence("Shift+F3"), [this] { insertFunction(); });
    formula->setPlaceholderText("Введите значение или формулу, например =СУММ(A1:A10)");
    formula->setToolTip("Enter — ввести в ячейку, Ctrl+Enter — заполнить выделение, F4 — закрепить ссылку");
    line->addWidget(formula, 1);
    for (int key : {Qt::Key_Return, Qt::Key_Enter}) {
        for (QWidget *target : {static_cast<QWidget *>(grid), static_cast<QWidget *>(formula)}) {
            auto fill = new QShortcut(QKeySequence(Qt::CTRL | key), target);
            fill->setContext(Qt::WidgetWithChildrenShortcut);
            connect(fill, &QShortcut::activated, this, [this] { submitSelection(); });
        }
    }
    connect(location, &QLineEdit::returnPressed, this, [this] { goTo(); });
    grid->bind(formula);
    assist = new Functions::Assist(this, formula);
    grid->startFormula = [this](const QString &text) {
        cancelBrush();
        formulaIndex = grid->currentIndex();
        formulaSelection = grid->selectionModel()->selection();
        formulaPending = true;
        formula->setText(text);
        formula->setCursorPosition(text.size());
        grid->updateFormula(true);
        formula->setFocus();
        stats.start(0);
    };
    connect(formula, &QLineEdit::textEdited, this, [this] {
        cancelBrush();
        if (!formulaPending) {
            formulaIndex = grid->currentIndex();
            formulaSelection = grid->selectionModel()->selection();
        }
        formulaPending = true;
        grid->updateFormula(true);
        stats.start(80);
    });
    connect(formula, &QLineEdit::returnPressed, this, [this] {
        if (submit())
            grid->setFocus();
    });
    connect(formula, &QLineEdit::editingFinished, this, [this] {
        if (!formulaPending || filling)
            return;
        // A platform can move focus to the viewport just before the mouse
        // press. Give the picker a chance to restore focus before committing.
        if (formula->text().startsWith('=')) {
            QTimer::singleShot(0, this, [this] {
                if (formulaPending && !filling && !worker.busy() && !formula->hasFocus() &&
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
    grid->resizeFinished = [this](bool row, int index, int before, int pixels) {
        saveSectionSize(row, index, before, pixels);
    };
    grid->horizontalHeader()->setResizeContentsPrecision(60);
    grid->verticalHeader()->setResizeContentsPrecision(16);
    headerMenu(grid->verticalHeader(), true);
    headerMenu(grid->horizontalHeader(), false);
    connect(grid->horizontalHeader(), &QHeaderView::sectionHandleDoubleClicked, this, [this](int column) {
        if (!formulaPending)
            attempt([&] { autoFit(column); });
    });
    grid->setContextMenuPolicy(Qt::CustomContextMenu);
    grid->filterRequested = [this](int column) {
        attempt([&] { columnFilter(column); });
    };
    grid->fill = [this](QRect source, QRect target, bool copy) {
        attempt([&] { extend(source, target, copy ? FillMode::CopyDrag : FillMode::Drag); });
    };
    cells->write = [this](int r, int c, Array m) { return write(r, c, m); };
    cells->report = [this](QString error) { message(error); };
    connect(grid, &QTableView::customContextMenuRequested, this, [this](QPoint p) {
        if (pictures->imageAt(p) >= 0 && !formulaPending) {
            pictures->contextMenu(p);
            return;
        }
        auto index = grid->indexAt(p);
        if (!index.isValid())
            return;
        if (!grid->selectionModel()->isSelected(index))
            grid->setCurrentIndex(index);
        QMenu menu(this);
        menu.addAction(glyph("scissors"), "Вырезать", [this] { attempt([this] { copy(true); }); });
        menu.addAction(glyph("copy"), "Копировать", [this] { attempt([this] { copy(); }); });
        menu.addAction(glyph("green-image"), "Копировать как рисунок", [this] { attempt([this] { pictures->copyCells(); }); });
        menu.addAction(glyph("clipboard-paste"), "Вставить", [this] { attempt([this] { paste(); }); });
        menu.addAction("Вставить с оформлением", [this] { attempt([this] { paste("source"); }); });
        menu.addAction("Только значения или текст     Ctrl+Shift+V",
                       [this] { attempt([this] { paste("values"); }); });
        pasteOptions(menu.addMenu("Специальная вставка"));
        menu.addSeparator();
        if (cells->sheet.tables.at(index.row(), index.column()))
            menu.addAction(glyph("table-2"), "Оформление таблицы Excel…\tCtrl+T", [this] {
                attempt([this] { formatTable(); });
            })->setEnabled(!cells->locked);
        menu.addAction(glyph("grid-2x2"), "Формат ячеек — Граница…\tCtrl+1", [this] {
            attempt([this] { editBorders(); });
        })->setEnabled(!cells->locked);
        menu.addAction(glyph("green-brush"), "Формат по образцу\tCtrl+Shift+C", [this] {
            attempt([this] { toggleBrush(false); });
        })->setEnabled(!cells->locked);
        menu.addAction("Заполнить вниз\tCtrl+D", [this] { attempt([this] { fillSelection(true); }); });
        menu.addAction("Заполнить вправо\tCtrl+R", [this] { attempt([this] { fillSelection(false); }); });
        menu.addAction("Заполнить вверх", [this] { attempt([this] { fillSelection(true, true); }); });
        menu.addAction("Заполнить влево", [this] { attempt([this] { fillSelection(false, true); }); });
        menu.addAction(glyph("eraser"), "Очистить значения", [this] { attempt([this] { clearRange(); }); });
        menu.addSeparator();
        shiftMenu(menu.addMenu(glyph("rows-3"), "Строки"), true);
        shiftMenu(menu.addMenu(glyph("columns-3"), "Столбцы"), false);
        const int col = index.column();
        if (grid->filterArea.isValid() && col >= grid->filterArea.left() && col <= grid->filterArea.right()) {
            menu.addSeparator();
            menu.addAction(glyph("green-filter"), "Фильтр по значениям…", [this, col] {
                attempt([&] { columnFilter(col); });
            });
        }
        menu.exec(grid->viewport()->mapToGlobal(p));
    });
    auto key = [&](QKeySequence seq, Action fn) {
        auto s = new QShortcut(seq, grid);
        s->setContext(Qt::WidgetShortcut);
        connect(s, &QShortcut::activated, this, [this, fn] { attempt(fn); });
    };
    key(QKeySequence("Ctrl+1"), [this] { editBorders(); });
    key(QKeySequence("Ctrl+Shift+C"), [this] { toggleBrush(false); });
    for (int k : {Qt::Key_Ampersand, Qt::Key_7})
        key(QKeySequence(Qt::CTRL | Qt::SHIFT | k), [this] { quickBorders(Borders::Outline); });
    for (int k : {Qt::Key_Underscore, Qt::Key_Minus})
        key(QKeySequence(Qt::CTRL | Qt::SHIFT | k), [this] { quickBorders(Borders::Clear); });
    key(QKeySequence("Ctrl+T"), [this] { formatTable(); });
    key(QKeySequence("Ctrl+Space"), [this] { expandSelection(false); });
    key(QKeySequence("Shift+Space"), [this] { expandSelection(true); });
    key(QKeySequence(Qt::CTRL | Qt::Key_Semicolon), [this] {
        if (grid->currentIndex().flags().testFlag(Qt::ItemIsEditable))
            grid->startFormula(QDate::currentDate().toString("dd.MM.yyyy"));
    });
    auto timeDraft = [this] {
        if (grid->currentIndex().flags().testFlag(Qt::ItemIsEditable))
            grid->startFormula(QTime::currentTime().toString("HH:mm:ss"));
    };
    key(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Semicolon), timeDraft);
    key(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Colon), timeDraft);
    key(QKeySequence("Ctrl++"), [this] { shiftShortcut(false); });
    key(QKeySequence("Ctrl+="), [this] { shiftShortcut(false); });
    key(QKeySequence("Ctrl+-"), [this] { shiftShortcut(true); });
    key(QKeySequence("Ctrl+Shift+L"), [this] { toggleFilter(); });
    key(QKeySequence("Alt+Down"), [this] {
        if (!grid->showValidationList())
            columnFilter(grid->currentIndex().column());
    });
    key(QKeySequence("Ctrl+Alt+L"), [this] { reapplyFilter(false); });
    key(QKeySequence("Ctrl+Shift+V"), [this] { paste("values"); });
    key(QKeySequence::Paste, [this] { paste(); });
    key(QKeySequence::Copy, [this] { copy(); });
    key(QKeySequence::Cut, [this] { copy(true); });
    key(QKeySequence::Delete, [this] { clearRange(); });
    key(QKeySequence::Bold, [this] { bold->click(); });
    key(QKeySequence::Italic, [this] { italic->click(); });
    key(QKeySequence::Underline, [this] { underline->click(); });
    key(QKeySequence("Alt+="), [this] { aggregate("SUM"); });
    key(QKeySequence("Ctrl+D"), [this] { fillSelection(true); });
    key(QKeySequence("Ctrl+R"), [this] { fillSelection(false); });
    for (int direction : {Qt::Key_Home, Qt::Key_End, Qt::Key_Left, Qt::Key_Right, Qt::Key_Up, Qt::Key_Down}) {
        key(QKeySequence(Qt::CTRL | direction), [this, direction] { jump(direction, false); });
        key(QKeySequence(Qt::CTRL | Qt::SHIFT | direction), [this, direction] { jump(direction, true); });
    }
    key(QKeySequence("Ctrl+`"), [this] { showFormulas->click(); });
    shortcut(QKeySequence("Ctrl+PgUp"), [this] {
        if (sheets->currentIndex() > 0)
            sheets->setCurrentIndex(sheets->currentIndex() - 1);
    });
    shortcut(QKeySequence("Ctrl+PgDown"), [this] {
        if (sheets->currentIndex() + 1 < sheets->count())
            sheets->setCurrentIndex(sheets->currentIndex() + 1);
    });
    shortcut(QKeySequence("Shift+F11"), [this] {
        if (commitPending())
            addSheet();
    });
    detail->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(detail, &QWidget::customContextMenuRequested, this, [this](QPoint p) {
        if (auto menu = statisticsMenu())
            menu->popup(detail->mapToGlobal(p));
    });
    stats.setSingleShot(true);
    connect(&stats, &QTimer::timeout, this, [this] { summarize(); });
    connect(grid->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] { sync(); });
    connect(grid->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        grid->viewport()->update();
        stats.start(120);
    });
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
    connect(sheets, &QTabBar::tabBarDoubleClicked, this, [this](int i) {
        auto name = sheets->tabData(i).toString();
        if (i >= 0 && !info["chart_sheets"].toArray().contains(name))
            attempt([&] { promptRename(name); });
    });
    sheets->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(sheets, &QTabBar::customContextMenuRequested, this, [this](QPoint p) {
        int i = sheets->tabAt(p);
        if (i < 0)
            return;
        const auto name = sheets->tabData(i).toString();
        QMenu menu(this);
        if (info["chart_sheets"].toArray().contains(name))
            menu.addAction(glyph("green-chart"), "Открыть диаграмму…", [this, i] { switchSheet(i); });
        else
            menu.addAction(glyph("sheet"), "Переименовать…",
                           [this, name] { attempt([&] { promptRename(name); }); });
        menu.addAction(glyph("plus"), "Добавить лист…", [this] {
            attempt([this] {
                if (commitPending())
                    addSheet();
            });
        });
        menu.exec(sheets->mapToGlobal(p));
    });
    body->addWidget(bottom);
}

void Green::tools() {
    fileAction("printer", "Предварительный просмотр и печать…", QKeySequence::Print, [this] { printWorkbook(true); });
    fileAction("file-down", "Экспорт в PDF…", {}, [this] { printWorkbook(false); });
    auto home = tab("Главная");
    auto clipboard = clipboardGroup(home, [this] { paste(); }, [this] { copy(true); }, [this] { copy(); });
    pasteOptions(clipboard);
    clipboard->addSeparator();
    clipboard->addAction(glyph("green-image"), "Вставить рисунок из буфера", this,
                         [this] { attempt([this] { if (commitPending()) pictures->paste(); }); });
    clipboard->addAction(glyph("copy"), "Копировать диапазон как рисунок", this,
                         [this] { attempt([this] { if (commitPending()) pictures->copyCells(); }); });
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
    borderButton(line);
    auto colorMenu = [this, line](QString key, QString icon, QString title, QString ink) {
        auto custom = [this, key] { color(key); };
        auto tool = button(line, icon, title, custom, false, false, ink);
        auto menu = OfficeColors::install(tool, [this, key](QColor value) {
            attempt([&] { style(key, value.name().mid(1)); });
        }, custom);
        menu->setObjectName("colors_" + key);
        menu->addAction(key == "fill" ? "Нет заливки" : "Автоматический цвет", this, [this, key] {
            attempt([&] { style(key, key == "fill" ? "none" : "auto"); });
        });
    };
    colorMenu("fill", "paint-bucket", "Цвет заливки", "#bd7c10");
    colorMenu("color", "palette", "Цвет текста", "#c33c48");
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
            return cells->sheet.stylePreset(idx.row(), idx.column());
        },
        [this](Obj format) { formatCells(format, false); });
    auto styleTools = column();
    styles->addLayout(styleTools);
    brushTool(styleTools);
    insertTools << button(styleTools, "table-2", "Форматировать как таблицу", [this] { formatTable(); });
    insertTools.last()->setToolTip("Форматировать как таблицу (Ctrl+T)");
    auto number = group(home, "Число");
    numbers->addItem("Общий", 0);
    numbers->addItem("Целое", 1);
    numbers->addItem("Дробное", 2);
    numbers->addItem("С разделителем", 4);
    numbers->addItem("Процентный", 9);
    numbers->addItem("Проценты, 0,00", 10);
    numbers->addItem("Дата", 14);
    numbers->addItem("Время", 21);
    numbers->addItem("Дата и время", 22);
    numbers->addItem("Длительность", 46);
    numbers->addItem("Экспоненциальный", 11);
    numbers->addItem("Текстовый", 49);
    numbers->addItem("Другой формат…", -1);
    numbers->setFixedWidth(156);
    number->addWidget(numbers);
    connect(numbers, QOverload<int>::of(&QComboBox::activated), this, [this] {
        attempt([this] {
            int id = numbers->currentData().toInt();
            if (id >= 0)
                return style("number_format", id);
            auto idx = grid->currentIndex();
            auto fmt = cells->sheet.displayedFormat(idx.row(), idx.column());
            bool ok = false;
            auto code = QInputDialog::getText(this, "Числовой формат", "Код формата Excel",
                                              QLineEdit::Normal, fmt["number_format_code"].toString("#,##0.00"),
                                              &ok);
            if (ok && !code.trimmed().isEmpty())
                style("number_format_code", code);
        });
        sync();
    });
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
    auto edits = row();
    group(home, "Правка")->addLayout(edits);
    auto fill = column();
    edits->addLayout(fill);
    button(fill, "chevron-down", "Заполнить вниз (Ctrl+D)", [this] { fillSelection(true); });
    button(fill, "columns-3", "Заполнить вправо (Ctrl+R)", [this] { fillSelection(false); });
    button(edits, "eraser", "Очистить", [this] { clearRange(); }, true);
    button(edits, "search", "Найти", [this] { openSearch(); }, true);
    button(group(home, "Книга"), "sheet", "Новый лист", [this] { addSheet(); }, true);

    auto insert = tab("Вставка");
    insertRibbon = insert;
    auto rowTools = row();
    auto columnTools = row();
    group(insert, "Строки")->addLayout(rowTools);
    group(insert, "Столбцы")->addLayout(columnTools);
    insertTools << button(rowTools, "plus", "Вставить выше", [this] { shiftCells(true, false); }, true)
                << button(rowTools, "minus", "Удалить строки", [this] { shiftCells(true, true); }, true)
                << button(columnTools, "plus", "Вставить слева", [this] { shiftCells(false, false); }, true)
                << button(columnTools, "minus", "Удалить столбцы", [this] { shiftCells(false, true); }, true);
    auto objects = row();
    group(insert, "Анализ данных")->addLayout(objects);
    insertTools << button(objects, "table-2", "Сводная таблица", [this] { createPivot(); }, true)
                << button(objects, "green-chart", "Диаграмма", [this] { editChart(); }, true);
    insertTools.last()->setToolTip("Создать, изменить или удалить диаграмму листа");

    auto formulas = tab("Формулы");
    insertTools << button(group(formulas, "Справочник"), "square-function", "Вставить функцию",
                          [this] { insertFunction(); }, true);
    insertTools.last()->setToolTip("Вставить функцию (Shift+F3)");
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
    showFormulas = button(
        group(formulas, "Проверка"), "square-function", "Показать формулы",
        [this] {
            cells->showFormulas = showFormulas->isChecked();
            grid->viewport()->update();
        },
        true, true);
    auto data = tab("Данные");
    auto sortLine = group(data, "Сортировка");
    sortAscending = button(sortLine, "arrow-down-a-z", "По возрастанию", [this] { sortRange(false); }, true);
    sortDescending = button(sortLine, "arrow-up-z-a", "По убыванию", [this] { sortRange(true); }, true);
    sortAscending->setToolTip("По возрастанию. В окне сортировки можно добавить другие столбцы.");
    sortDescending->setToolTip("По убыванию. В окне сортировки можно добавить другие столбцы.");
    dataTools(data);
    auto filterLine = row();
    group(data, "Фильтр по столбцам")->addLayout(filterLine);
    toggleFilters = button(filterLine, "green-filter", "Фильтр", [this] { toggleFilter(); }, true, true);
    chooseValues = button(filterLine, "list", "Значения", [this] {
        columnFilter(grid->currentIndex().column());
    }, true);
    chooseValues->setToolTip("Выбрать значения столбца (Alt+↓)");
    auto filterActions = group(data, "Условия фильтра");
    resetFilters = button(filterActions, "eraser", "Снять условия", [this] { reapplyFilter(true); }, true);
    repeatFilters = button(filterActions, "rotate-ccw", "Применить повторно",
                           [this] { reapplyFilter(false); }, true);
    for (auto tool : {sortAscending, sortDescending, resetFilters, repeatFilters}) {
        tool->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        tool->setIconSize(QSize(18, 18));
        tool->setFixedHeight(29);
    }
    repeatFilters->setToolTip("Применить условия к изменённым данным (Ctrl+Alt+L)");
    button(group(data, "Буфер обмена"), "copy", "Копировать видимые", [this] { copyVisible(); }, true)
        ->setToolTip("Копировать значения из видимых строк и столбцов");
    insertTools << button(group(data, "Сводная таблица"), "rotate-ccw", "Обновить отчёт",
                          [this] { refreshPivot(); }, true);
    insertTools.last()->setToolTip("Пересчитать сводную таблицу на текущем листе по исходным данным");
    auto sheet = tab("Разметка");
    auto dimensions = group(sheet, "Размеры в файле");
    line = row();
    dimensions->addLayout(line);
    button(line, "columns-3", "Автоподбор", [this] { autoFit(); }, true)
        ->setToolTip("Подобрать ширину выделенных столбцов по содержимому и сохранить в книге");
    button(
        line, "columns-3", "Ширина столбца",
        [this] {
            int c = grid->currentIndex().column();
            bool ok = false;
            double width =
                QInputDialog::getDouble(this, "Ширина столбца", "Символы",
                                        qBound(1., (grid->columnWidth(c) - 9.) * 100. / percent() / 8., 255.),
                                        1., 255., 1, &ok);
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
        style("strike", !cells->sheet.displayedFormat(area.top(), area.left())["strike"].toBool());
    });
    auto view = tab("Вид");
    viewGroup(view);
    button(group(view, "Объекты листа"), "green-chart", "Диаграммы", [this] {
        if (commitPending())
            SheetCharts::show(this, worker, cells->sheet.name);
    }, true);
    auto panes = row();
    group(view, "Закрепление областей")->addLayout(panes);
    button(panes, "table-2", "По выделению", [this] {
        auto current = grid->currentIndex();
        if (current.row() == 0 && current.column() == 0)
            throw QString("Выберите ячейку ниже или правее закрепляемой области.");
        freeze(current.row(), current.column());
    }, true);
    button(panes, "rows-3", "Верхняя строка", [this] { freeze(1, 0); }, true);
    button(panes, "columns-3", "Первый столбец", [this] { freeze(0, 1); }, true);
    button(panes, "x", "Снять закрепление", [this] { freeze(0, 0); }, true);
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
