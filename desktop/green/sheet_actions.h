#pragma once

// A rectangle means as many whole rows/columns as it spans. Do not iterate
// selectedIndexes(): a single selected column contains over a million cells.
void Green::shiftCells(bool rows, bool remove) {
    if (!commitPending() || cells->locked)
        return;
    if (filterMasksRows)
        throw QString("Сначала снимите условия фильтра на вкладке «Данные».");
    auto area = selection();
    if (!area.isValid())
        throw QString("Выделите ячейку или диапазон.");
    const int first = rows ? area.top() : area.left();
    const int count = rows ? area.height() : area.width();
    if (count > 100000 || count == (rows ? Rows : Columns))
        throw QString("Выберите часть листа. За одну операцию можно изменить до 100 000 строк.");
    if (remove) {
        for (int i = first; i < first + count; ++i)
            if (rows ? grid->isRowHidden(i) : grid->isColumnHidden(i))
                throw QString("В выделении есть скрытые строки или столбцы. Сначала покажите их.");
        if (rows ? area.width() != Columns : area.height() != Rows) {
            const auto label = [rows](int i) { return rows ? QString::number(i + 1) : columnName(i); };
            auto range = label(first);
            if (count > 1)
                range += "–" + label(first + count - 1);
            const auto question = rows ? QString("Удалить строки %1 целиком?").arg(range)
                                       : QString("Удалить столбцы %1 целиком?").arg(range);
            if (QMessageBox::question(this, "Удаление", question + "\nБудут удалены и данные за пределами выделения.",
                                      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
                return;
        }
    }
    const QRect block(QPoint(area.left(), area.top()), QPoint(area.right(), area.bottom()));
    change({{"op", "shift_cells"}, {"sheet", cells->sheet.name}, {"axis", rows ? "row" : "column"},
            {"index", first + 1}, {"count", count}, {"delete", remove}});
    auto cursor = cells->index(block.top(), block.left());
    grid->selectionModel()->setCurrentIndex(cursor, QItemSelectionModel::NoUpdate);
    grid->selectionModel()->select(QItemSelection(cursor, cells->index(block.bottom(), block.right())),
                                   QItemSelectionModel::ClearAndSelect);
    grid->scrollTo(cursor);
}

void Green::shiftMenu(QMenu *menu, bool rows) {
    menu->setEnabled(!cells->locked);
    if (!rows)
        menu->addAction(glyph("columns-3"), "Автоподбор ширины", [this] {
            attempt([this] { autoFit(); });
        });
    menu->addAction(glyph("plus"), rows ? "Вставить строки выше" : "Вставить столбцы слева", [this, rows] {
        attempt([&] { shiftCells(rows, false); });
    });
    menu->addAction(glyph("minus"), rows ? "Удалить строки" : "Удалить столбцы", [this, rows] {
        attempt([&] { shiftCells(rows, true); });
    });
}

void Green::headerMenu(QHeaderView *header, bool rows) {
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(header, &QWidget::customContextMenuRequested, this, [this, header, rows](QPoint p) {
        const int i = grid->sectionAt(header, rows ? p.y() : p.x());
        if (i < 0 || cells->locked || formulaPending)
            return;
        auto model = grid->selectionModel();
        if (rows ? !model->isRowSelected(i, {}) : !model->isColumnSelected(i, {})) {
            const auto index = cells->index(rows ? i : 0, rows ? 0 : i);
            model->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect |
                                   (rows ? QItemSelectionModel::Rows : QItemSelectionModel::Columns));
        }
        QMenu menu(this);
        shiftMenu(&menu, rows);
        menu.exec(header->viewport()->mapToGlobal(p));
    });
}

void Green::shiftShortcut(bool remove) {
    if (cells->locked)
        return;
    const auto area = selection();
    if (area.width() == Columns || area.height() == Rows)
        return shiftCells(area.width() == Columns, remove);
    QMenu menu(this);
    auto rows = menu.addAction(glyph("rows-3"), remove ? "Удалить строки…" : "Вставить строки выше");
    auto columns = menu.addAction(glyph("columns-3"), remove ? "Удалить столбцы…" : "Вставить столбцы слева");
    auto chosen = menu.exec(grid->viewport()->mapToGlobal(grid->visualRect(grid->currentIndex()).bottomLeft()));
    if (chosen == rows || chosen == columns)
        shiftCells(chosen == rows, remove);
}

QRect Green::dataArea() {
    const auto selected = selection();
    if (!selected.isValid())
        throw QString("Выделите данные вместе с заголовками.");
    QRect area(QPoint(selected.left(), selected.top()), QPoint(selected.right(), selected.bottom()));
    if (area.width() > 1 || area.height() > 1)
        return area;
    const auto origin = area.topLeft();
    if (grid->filterArea.contains(origin))
        return grid->filterArea;
    const auto &index = indexForSheet();
    worker.run([&](Engine &) { area = index.region(origin); });
    return area;
}

void Green::editChart() {
    if (!commitPending() || cells->locked)
        return;
    auto area = dataArea();
    auto command = SheetCharts::edit(this, worker, cells->sheet.name,
                                     area.isValid() ? SortDialog::reference(area) : QString());
    if (command.isEmpty())
        return;
    change(command);
    message(command["chart"].toObject()["action"] == "delete" ? "Диаграмма удалена"
                                                             : "Диаграмма сохранена. Открыть — «Вид → Диаграммы»");
}

void Green::createPivot() {
    if (!commitPending() || cells->locked)
        return;
    const auto area = dataArea();
    if (area.width() < 2 || area.height() < 2)
        throw QString("Выделите заголовки и данные как минимум в двух столбцах.");
    if (area.width() > 64 || area.height() > 10001 || qint64(area.width()) * area.height() > 100000)
        throw QString("Уменьшите диапазон до 64 столбцов, 10 000 строк данных и 100 000 ячеек.");
    QStringList names, headers;
    for (auto v : info["sheets"].toArray())
        names.append(v.toString());
    for (int c = area.left(); c <= area.right(); ++c) {
        const auto text = cells->cell(area.top(), c)["value"].toString();
        if (text.trimmed().isEmpty() || text.size() > 230 || headers.contains(text.trimmed(), Qt::CaseInsensitive))
            throw QString("Проверьте заголовок в %1. Нужны разные текстовые названия длиной до 230 символов.")
                .arg(address(area.top(), c));
        headers.append(text.trimmed());
    }
    auto pivot = pivotDialog(this, cells->sheet.name, area, names, headers);
    if (!pivot.isEmpty())
        change({{"op", "pivot_table"}, {"pivot", pivot}}, pivot["target"].toString());
}

void Green::refreshPivot() {
    if (!commitPending() || cells->locked)
        return;
    try {
        change({{"op", "refresh_pivot"}, {"sheet", cells->sheet.name}});
    } catch (const QString &error) {
        throw QString("Выберите лист со сводной таблицей, созданной в Green. "
                      "После ручных правок на листе отчёта создайте новую сводную таблицу.\n\n%1")
            .arg(error);
    }
    message("Сводная таблица обновлена");
}
