#pragma once

QVector<QRect> Green::borderRanges() const {
    auto selection = grid->selectionModel()->selection();
    if (selection.isEmpty() && grid->currentIndex().isValid())
        selection.append(QItemSelectionRange(grid->currentIndex()));
    if (selection.size() > 128)
        throw QString("Выберите до 128 диапазонов.");
    QVector<QRect> ranges;
    qint64 count = 0;
    for (const auto &part : selection) {
        QRect area(part.left(), part.top(), part.width(), part.height());
        if (!area.isValid())
            continue;
        for (auto item : cells->sheet.layout["merges"].toArray()) {
            const auto pair = item.toString().split(':');
            if (pair.size() != 2)
                continue;
            const QRect merged(position(pair.first()), position(pair.last()));
            if (merged.contains(area))
                area = merged;
            else if (merged.intersects(area) && !area.contains(merged))
                throw QString("Выделите объединённую ячейку целиком.");
        }
        count += qint64(area.width()) * area.height();
        if (count > 100000)
            throw QString("За один раз можно настроить границы до 100 000 ячеек.");
        ranges.append(area);
    }
    return ranges;
}

void Green::applyBorders(const QVector<QRect> &ranges, const Borders::Patch &patch) {
    Array changes;
    for (const auto &range : ranges) {
        Obj command = patch.sides(range.size());
        if (command.isEmpty())
            continue;
        command["action"] = "borders";
        command["range"] = SortDialog::reference(range);
        changes.append(command);
    }
    if (!changes.isEmpty())
        change({{"op", "change_layout"}, {"sheet", cells->sheet.name}, {"changes", changes}});
}

void Green::quickBorders(Borders::Preset option) {
    if (cells->locked || !commitPending())
        return;
    cancelBrush();
    applyBorders(borderRanges(), Borders::preset(option, borderPen));
}

void Green::editBorders() {
    if (cells->locked || !commitPending())
        return;
    cancelBrush();
    const auto ranges = borderRanges();
    if (ranges.isEmpty())
        return;
    const auto title = ranges.size() == 1 ? SortDialog::reference(ranges.first())
                                          : QString("Диапазонов — %1").arg(ranges.size());
    auto summary = Borders::summarize(cells->sheet, ranges);
    if (ranges.size() == 1) {
        for (const auto item : cells->sheet.layout["merges"].toArray()) {
            if (item.toString() == title) {
                summary.columns = false;
                summary.rows = false;
                break;
            }
        }
    }
    Borders::Dialog dialog(this, summary, title, borderPen);
    if (dialog.exec() != QDialog::Accepted)
        return;
    applyBorders(ranges, dialog.result());
    if (dialog.pen())
        borderPen = dialog.pen();
}

void Green::borderButton(QBoxLayout *line) {
    using namespace Borders;
    auto tool = button(line, "grid-2x2", "Границы", [] {});
    insertTools << tool;
    tool->setObjectName("borderMenuButton");
    tool->setToolTip("Границы ячеек и другие параметры (Ctrl+1)");
    tool->setFixedWidth(35);
    tool->setPopupMode(QToolButton::InstantPopup);
    tool->setStyleSheet("QToolButton{padding-right:10px;}"
                        "QToolButton::menu-indicator{image:url(:/icons/chevron-down.svg);width:10px;height:10px;"
                        "subcontrol-position:center right;right:2px;}");
    auto menu = new QMenu(tool);
    menu->setObjectName("cellBorders");
    tool->setMenu(menu);
    auto add = [this, menu](Preset type, QString keys = {}) {
        auto action = menu->addAction(icon(preset(type, {Thin, qRgb(34, 79, 68)}), 18), title(type) + keys,
                                      [this, type] { attempt([&] { quickBorders(type); }); });
        action->setData(int(type));
        return action;
    };
    for (auto type : {Below, Above, Before, After})
        add(type);
    menu->addSeparator();
    add(Clear, "\tCtrl+Shift+_");
    add(GridLines);
    add(Outline, "\tCtrl+Shift+&&");
    add(BoldOutline);
    auto inside = add(Interior);
    connect(menu, &QMenu::aboutToShow, this, [this, inside] {
        const auto parts = grid->selectionModel()->selection();
        inside->setEnabled(std::any_of(parts.cbegin(), parts.cend(), [](const QItemSelectionRange &part) {
            return part.width() > 1 || part.height() > 1;
        }));
    });
    menu->addSeparator();
    for (auto type : {BoldBelow, DoubleBelow, AboveBelow, AboveDoubleBelow})
        add(type);
    menu->addSeparator();
    menu->addAction(glyph("grid-3x3", accent), "Другие границы…\tCtrl+1",
                    [this] { attempt([this] { editBorders(); }); });
}

namespace {
class RepeatBrush : public QObject {
    Action activate;
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() != QEvent::MouseButtonDblClick ||
            static_cast<QMouseEvent *>(event)->button() != Qt::LeftButton)
            return false;
        activate();
        return true;
    }
public:
    RepeatBrush(QToolButton *button, Action action) : QObject(button), activate(std::move(action)) {
        button->installEventFilter(this);
    }
};
}

void Green::brushTool(QBoxLayout *line) {
    brush = button(line, "green-brush", "Формат по образцу", [this] { toggleBrush(false); }, false, true);
    insertTools << brush;
    brush->setObjectName("formatPainter");
    brush->setToolTip("Формат по образцу (Ctrl+Shift+C)\nДвойной щелчок — применить несколько раз. Esc — выход.");
    new RepeatBrush(brush, [this] { attempt([this] { toggleBrush(true); }); });
    grid->formatPicked = [this](bool apply) {
        if (!apply || !attempt([this] { applyBrush(); }) || !repeatBrush)
            cancelBrush();
    };
}

void Green::cancelBrush() {
    brush->setChecked(false);
    if (!grid->formatPainting())
        return;
    brushContent = {};
    brushSize = {};
    repeatBrush = false;
    grid->setFormatPainting(false);
    stats.start(0);
}

void Green::toggleBrush(bool repeat) {
    if (grid->formatPainting() && !repeat) {
        cancelBrush();
        return;
    }
    brush->setChecked(false);
    if (cells->locked || !commitPending() || pictures->selectedImage())
        return;
    if (!grid->formatPainting()) {
        auto area = selection();
        if (!area.isValid())
            return;
        const QRect source(area.left(), area.top(), area.width(), area.height());
        requireFillArea(source);
        // Use the existing same-workbook paste contract. Keep only the XF
        // indices, never formulas, data, or the user's system clipboard.
        Array values, ids;
        Array blanks;
        for (int c = 0; c < source.width(); ++c)
            blanks.append(QJsonValue::Null);
        for (int r = source.top(); r <= source.bottom(); ++r) {
            Array row;
            for (int c = source.left(); c <= source.right(); ++c)
                row.append(cells->sheet.styleId(r, c));
            ids.append(row);
            values.append(blanks);
        }
        brushDigest = cells->sheet.styleDigest;
        brushSize = source.size();
        Obj formatting{{"digest", brushDigest}, {"ids", ids}, {"palette", Obj{}}};
        brushContent = {{"values", values}, {"formatting", formatting}};
    }
    repeatBrush = repeat;
    brush->setChecked(true);
    grid->setFormatPainting(true);
    grid->setFocus();
    stats.start(0);
}

void Green::applyBrush() {
    if (!grid->formatPainting() || cells->locked || formulaPending || cells->sheet.styleDigest != brushDigest)
        return;
    const auto area = selection();
    if (!area.isValid())
        return;
    QRect target(area.left(), area.top(), area.width(), area.height());
    if (target.size() == QSize(1, 1))
        target.setSize(brushSize);
    if (target.right() >= Columns || target.bottom() >= Rows)
        throw QString("Для образца недостаточно места на листе.");
    requireFillArea(target);
    auto content = brushContent;
    content["fill"] = Obj{{"rows", target.height()}, {"columns", target.width()}};
    change({{"op", "paste_range"}, {"sheet", cells->sheet.name},
            {"at", address(target.top(), target.left())}, {"content", content}, {"mode", "formats"}});
    grid->selectionModel()->select(QItemSelection(cells->index(target.top(), target.left()),
                                                 cells->index(target.bottom(), target.right())),
                                   QItemSelectionModel::ClearAndSelect);
}
