#pragma once

void Green::expandSelection(bool rows) {
    auto range = selection();
    if (!range.isValid())
        return;
    auto first = cells->index(rows ? range.top() : 0, rows ? 0 : range.left());
    auto last = cells->index(rows ? range.bottom() : Rows - 1, rows ? Columns - 1 : range.right());
    grid->selectionModel()->select(QItemSelection(first, last), QItemSelectionModel::ClearAndSelect);
}

void Green::requireFillArea(QRect target, QRect source) const {
    if (qint64(target.width()) * target.height() > 100000 ||
        qint64(source.width()) * source.height() > 100000)
        throw QString("За один раз можно заполнить до 100 000 ячеек.");
    const auto area = target.united(source);
    requireVisibleRows(area.top(), area.height());
    for (int c = area.left(); c <= area.right(); ++c)
        if (grid->isColumnHidden(c))
            throw QString("Выберите диапазон без скрытых столбцов.");
    for (auto ref : cells->sheet.layout["merges"].toArray()) {
        const auto parts = ref.toString().split(':');
        if (parts.size() == 2 && area.intersects(QRect(position(parts.first()), position(parts.last()))))
            throw QString("Перед заполнением разделите объединённые ячейки.");
    }
}

void Green::submitSelection() {
    QScopedValueRollback<bool> guard(filling, true);
    grid->transferDraft();
    if (!formulaPending)
        return;
    // Picking references, including on another sheet, can move the selection.
    const auto ranges = formulaSelection;
    if (ranges.isEmpty() || (ranges.size() == 1 && ranges.first().width() == 1 &&
                             ranges.first().height() == 1)) {
        if (submit())
            grid->setFocus();
        return;
    }
    if (!returnToFormula())
        return;
    const auto text = formula->text();
    grid->selectionModel()->select(ranges, QItemSelectionModel::ClearAndSelect);
    formulaPending = false;
    grid->updateFormula(false);
    if (!attempt([&] {
            if (ranges.size() != 1 || !ranges.first().contains(formulaIndex) ||
                !formulaIndex.flags().testFlag(Qt::ItemIsEditable))
                throw QString("Выберите один доступный для записи прямоугольный диапазон.");
            const auto &range = ranges.first();
            requireFillArea(QRect(range.left(), range.top(), range.width(), range.height()));
            auto value = cells->inputValue(formulaIndex, text);
            const auto origin = address(formulaIndex.row(), formulaIndex.column());
            Obj content{{"origin", origin},
                        {"fill", Obj{{"rows", range.height()}, {"columns", range.width()}}}};
            if (value.isObject()) {
                content["formulas"] = Obj{{origin, value.toObject()["formula"]}};
                value = QJsonValue::Null;
            }
            content["values"] = Array{Array{value}};
            change({{"op", "paste_range"},
                    {"sheet", cells->sheet.name},
                    {"at", address(range.top(), range.left())},
                    {"content", content},
                    {"mode", "formulas"}});
        })) {
        formulaPending = true;
        formula->setText(text);
        grid->updateFormula(true);
        formula->setFocus();
    }
}

void Green::autoFit(int column) {
    if (cells->locked || !commitPending())
        return;
    auto range = selection();
    if (!range.isValid() && column < 0)
        return;
    int first = range.left(), last = range.right();
    if (column >= 0 && (column < first || column > last || range.height() != Rows))
        first = last = column;
    if (last - first >= 128)
        throw QString("За один раз можно подобрать ширину до 128 столбцов.");
    // Read the sparse worksheet once, including rows outside the viewport.
    // Widths are stored at 100% zoom, independent of the current view.
    QMap<int, int> widths;
    const bool date1904 = cells->sheet.layout["date1904"].toBool();
    indexForSheet().eachOccupied([&](QPoint at, const QString &value, const QString &formula, bool number) {
        const int c = at.x(), r = at.y();
        if (c < first || c > last || grid->isColumnHidden(c) || grid->isRowHidden(r) ||
            grid->columnSpan(r, c) > 1 || grid->rowSpan(r, c) > 1 || widths.value(c) >= 255)
            return;
        const auto style = cells->sheet.displayedFormat(r, c);
        QString text = value;
        if (!formula.isEmpty() && (cells->showFormulas || value.isEmpty()))
            text = formula;
        else if (number) {
            bool valid = false;
            const double n = value.toDouble(&valid);
            if (valid)
                text = NumberFormat::display(n, style, date1904);
        }
        const QFontMetricsF metrics(Cells::displayFont(style, 100));
        const int padding = grid->filterArea.contains(at) && grid->filterArea.top() == r ? 38 : 18;
        for (const auto &line : text.split('\n')) {
            const double pixels = metrics.horizontalAdvance(line.left(1024)) + padding;
            widths[c] = qMax(widths.value(c), qBound(3, qCeil((pixels - 9.) / 8.), 255));
        }
    });
    Array changes;
    for (auto it = widths.cbegin(); it != widths.cend(); ++it)
        changes.append(Obj{{"action", "column_width"}, {"column", it.key() + 1}, {"width", it.value()}});
    if (!changes.isEmpty())
        change({{"op", "change_layout"}, {"sheet", cells->sheet.name}, {"changes", changes}});
}

QMenu *Green::statisticsMenu() {
    // Don't use stale numbers when opening the menu during the debounce delay.
    summarize();
    if (selectionStats.isEmpty())
        return nullptr;
    auto menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->addSection("Копировать значение");
    for (const auto &stat : selectionStats) {
        const auto value = stat.second;
        menu->addAction(stat.first + "\t" + value, [this, value] {
            QApplication::clipboard()->setText(value);
            message("Скопировано " + value);
        });
    }
    return menu;
}

void Green::saveSectionSize(bool row, int section, int before, int pixels) {
    auto header = row ? grid->verticalHeader() : grid->horizontalHeader();
    // Restore the old view first. A failed operation must not leave the
    // display at a size that could not be written to the workbook.
    header->resizeSection(section, before);
    if (cells->locked || formulaPending || worker.busy() || !commitPending())
        return;
    attempt([&] {
        const double zoom = cells->zoom / 100.;
        if (row) {
            const double points = qBound(1., pixels / (1.35 * zoom), 409.);
            layoutCommand({{"action", "row_height"}, {"row", section + 1}, {"points", points}});
        } else {
            const double width = qBound(1., (pixels - 9.) / (8. * zoom), 255.);
            layoutCommand({{"action", "column_width"}, {"column", section + 1}, {"width", width}});
        }
    });
}
