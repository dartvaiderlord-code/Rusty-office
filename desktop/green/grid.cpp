#include "grid.h"
#include "formula_assist.h"
#include <cmath>

namespace {
// Qt also emits sectionResized while applying zoom or loading a workbook.
// Only sample signals raised by Qt's own left-button drag handling.
class SheetHeader : public QHeaderView {
    Grid *grid;
    bool tracking = false;
    int section = -1, before = 0, after = 0;

    void mousePressEvent(QMouseEvent *event) override {
        section = -1;
        QHeaderView::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        QScopedValueRollback<bool> drag(tracking, event->buttons().testFlag(Qt::LeftButton));
        QHeaderView::mouseMoveEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        QHeaderView::mouseReleaseEvent(event);
        const int index = section;
        section = -1;
        if (event->button() == Qt::LeftButton && index >= 0 && before != after && after > 0 &&
            sectionSize(index) == after && grid->resizeFinished)
            grid->resizeFinished(orientation() == Qt::Vertical, index, before, after);
    }

public:
    SheetHeader(Qt::Orientation orientation, Grid *view) : QHeaderView(orientation, view), grid(view) {
        setSectionsClickable(true);
        setHighlightSections(true);
        connect(this, &QHeaderView::sectionResized, this, [this](int index, int oldSize, int newSize) {
            if (!tracking)
                return;
            if (section < 0) {
                section = index;
                before = oldSize;
            }
            if (section == index)
                after = newSize;
        });
    }
};
}

Grid::Grid() {
    setHorizontalHeader(new SheetHeader(Qt::Horizontal, this));
    setVerticalHeader(new SheetHeader(Qt::Vertical, this));
    setMouseTracking(true);
    listButton = new QToolButton(viewport());
    listButton->setObjectName("validationListButton");
    listButton->setToolTip("Выбрать значение списка (Alt+↓)");
    listButton->setAccessibleName("Выбрать значение списка");
    listButton->setFocusPolicy(Qt::NoFocus);
    listButton->setArrowType(Qt::DownArrow);
    listButton->setStyleSheet("QToolButton{color:#10684f;background:#eef8f3;border:1px solid #65a38d;"
                              "border-radius:2px;padding:0;}QToolButton:hover{background:#d6f1e4;}");
    listButton->hide();
    connect(listButton, &QToolButton::clicked, this, [this] { showValidationList(); });
    for (auto header : {horizontalHeader(), verticalHeader()})
        connect(header, &QHeaderView::sectionResized, this, [this] { updateHeaders(); });
    autoScroll.setInterval(65);
    connect(&autoScroll, &QTimer::timeout, this, [this] {
        auto step = [](QScrollBar *bar, int delta) {
            if (delta)
                bar->setValue(bar->value() + delta);
        };
        step(horizontalScrollBar(), (pointer.x() >= viewport()->width()) - (pointer.x() < 0));
        step(verticalScrollBar(), (pointer.y() >= viewport()->height()) - (pointer.y() < 0));
        movePointer(pointer);
    });
}

QRect Grid::selectionBlock() const {
    if (!currentIndex().isValid() || editing() || focusPolicy() == Qt::TabFocus)
        return {};
    const auto ranges = selectionModel()->selection();
    if (ranges.size() != 1)
        return {};
    const auto &r = ranges.first();
    return {r.left(), r.top(), r.width(), r.height()};
}

QRect Grid::viewportBox(const QRect &cells) const {
    return {QPoint(sectionStart(horizontalHeader(), cells.left()), sectionStart(verticalHeader(), cells.top())),
            QPoint(sectionStart(horizontalHeader(), cells.right()) + columnWidth(cells.right()) - 1,
                   sectionStart(verticalHeader(), cells.bottom()) + rowHeight(cells.bottom()) - 1)};
}

QRect Grid::handleBox() const {
    if (paintingFormat || !fill || !currentIndex().flags().testFlag(Qt::ItemIsEditable))
        return {};
    const auto area = selectionBlock();
    if (area.isEmpty() || qint64(area.width()) * area.height() > 100000)
        return {};
    const auto end = viewportBox(area).bottomRight();
    if ((area.right() >= columnsPinned && end.x() < pinnedExtent(horizontalHeader())) ||
        (area.bottom() >= rowsPinned && end.y() < pinnedExtent(verticalHeader())))
        return {};
    return {end - QPoint(4, 4), QSize(8, 8)};
}

void Grid::stopFill() {
    autoScroll.stop();
    fillSource = {};
    fillTarget = {};
    viewport()->unsetCursor();
    viewport()->update();
}

void Grid::focusOutEvent(QFocusEvent *event) {
    if (fillSource.isValid())
        stopFill();
    QTableView::focusOutEvent(event);
}

void Grid::bind(QLineEdit *editor) {
    auto shortcut = new QShortcut(Qt::Key_F4, editor);
    shortcut->setContext(Qt::WidgetShortcut);
    connect(shortcut, &QShortcut::activated, this, [this] { lockReference(); });
    connect(editor, &QLineEdit::cursorPositionChanged, this, [this] {
        if (!replacing)
            resetPoint();
    });
    input = editor;
}

void Grid::updateFormula(bool pending) {
    if (!replacing)
        resetPoint();
    setFocusPolicy(pending && canPick() ? Qt::TabFocus : Qt::StrongFocus);
    references.clear();
    if (pending && canPick())
        refreshReferences();
    viewport()->update();
}

void Grid::refreshReferences() {
    static const QRegularExpression pattern(
        R"((?<![A-Z0-9_.$!])(?:(?:'((?:[^']|'')+)'|([\p{L}_][\p{L}\d_.]*))!)?(\$?[A-Z]{1,3}\$?[1-9][0-9]{0,6})(?::(\$?[A-Z]{1,3}\$?[1-9][0-9]{0,6}))?(?![A-Z0-9_.$!(]))",
        QRegularExpression::CaseInsensitiveOption);
    const auto text = input->text();
    auto matches = pattern.globalMatch(text);
    int scanned = 0;
    bool quoted = false;
    while (matches.hasNext() && references.size() < 256) {
        auto m = matches.next();
        while (scanned < m.capturedStart())
            if (text.at(scanned++) == '"')
                quoted = !quoted;
        if (quoted)
            continue;
        auto sheet = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1).replace("''", "'");
        if ((sheet.isEmpty() ? origin : sheet).compare(shown, Qt::CaseInsensitive))
            continue;
        auto a = position(m.captured(3));
        auto b = m.captured(4).isEmpty() ? a : position(m.captured(4));
        if (a.x() >= 0 && b.x() >= 0)
            references.append({QRect(QPoint(qMin(a.x(), b.x()), qMin(a.y(), b.y())),
                                     QPoint(qMax(a.x(), b.x()), qMax(a.y(), b.y()))),
                               m.capturedStart(3), m.capturedEnd() - m.capturedStart(3)});
    }
}

void Grid::lockReference() {
    if (canPick())
        Functions::anchor(input);
}

void Grid::setFormatPainting(bool active) {
    paintingFormat = active;
    pickingFormat = false;
    if (active)
        viewport()->setCursor(Qt::CrossCursor);
    else
        viewport()->unsetCursor();
    viewport()->update();
}

void Grid::keyPressEvent(QKeyEvent *event) {
    if (paintingFormat && formatPicked) {
        const auto key = event->key();
        if (key == Qt::Key_Escape || key == Qt::Key_Return || key == Qt::Key_Enter) {
            formatPicked(key != Qt::Key_Escape);
            event->accept();
            return;
        }
        if (key == Qt::Key_F2 || (!event->text().isEmpty() && event->text().front().isPrint()))
            formatPicked(false);
    }
    if (fillSource.isValid()) {
        if (event->key() == Qt::Key_Escape)
            stopFill();
        event->accept();
        return;
    }
    if (startFormula && (event->text() == "=" || event->key() == Qt::Key_F2) &&
        currentIndex().flags().testFlag(Qt::ItemIsEditable)) {
        auto text = event->key() == Qt::Key_F2 ? currentIndex().data(Qt::EditRole).toString() : "=";
        if (text.startsWith('=') || text.isEmpty()) {
            startFormula(text);
            event->accept();
            return;
        }
    }
    QTableView::keyPressEvent(event);
}

void Grid::mouseDoubleClickEvent(QMouseEvent *event) {
    if (paintingFormat)
        return;
    if (handleBox().contains(event->pos()))
        return;
    auto index = indexAt(event->pos());
    if (event->button() == Qt::LeftButton && startFormula && index.flags().testFlag(Qt::ItemIsEditable) &&
        (index.data(Qt::EditRole).toString().startsWith('=') ||
         index.data(Qt::EditRole).toString().isEmpty())) {
        startFormula(index.data(Qt::EditRole).toString());
        return;
    }
    QTableView::mouseDoubleClickEvent(event);
}

void Grid::mousePressEvent(QMouseEvent *event) {
    if (fillSource.isValid()) {
        stopFill();
        event->accept();
        return;
    }
    if (paintingFormat && formatPicked) {
        if (event->button() != Qt::LeftButton)
            formatPicked(false);
        else {
            pickingFormat = indexAt(event->pos()).isValid();
            QTableView::mousePressEvent(event);
            return;
        }
    }
    if (event->button() == Qt::LeftButton && handleBox().contains(event->pos())) {
        fillSource = selectionBlock();
        fillPress = event->pos();
        viewport()->setCursor(Qt::CrossCursor);
        event->accept();
        return;
    }
    const auto idx = indexAt(event->pos());
    if (event->button() == Qt::LeftButton && filterRequested && idx.isValid() &&
        !(focusPolicy() == Qt::TabFocus && canPick()) && idx.row() == filterArea.top() &&
        filterButtonRect(idx.column()).contains(event->pos())) {
        event->accept();
        filterRequested(idx.column());
        return;
    }
    if (event->button() != Qt::LeftButton || focusPolicy() != Qt::TabFocus || !canPick() || !idx.isValid()) {
        QTableView::mousePressEvent(event);
        return;
    }
    input->setFocus(Qt::OtherFocusReason);
    bool append = event->modifiers() & Qt::ControlModifier;
    bool extend = (event->modifiers() & Qt::ShiftModifier) && start >= 0;
    if (start < 0 || append || input->hasSelectedText()) {
        start = input->hasSelectedText() ? input->selectionStart() : input->cursorPosition();
        start = qMax(1, start);
        length = input->hasSelectedText() ? input->selectionEnd() - start : 0;
        if (append && start > 1 && !QString("(,;+-*/^=&<>:").contains(input->text().at(start - 1))) {
            QScopedValueRollback<bool> guard(replacing, true);
            input->setSelection(start, length);
            input->insert(input->text().contains(';') ? ";" : ",");
            ++start;
            length = 0;
        }
    }
    if (!extend)
        anchor = {idx.column(), idx.row()};
    dragging = true;
    pointAt({idx.column(), idx.row()});
    event->accept();
}

void Grid::pointAt(QPoint cell) {
    int left = qMin(anchor.x(), cell.x()), right = qMax(anchor.x(), cell.x());
    int top = qMin(anchor.y(), cell.y()), bottom = qMax(anchor.y(), cell.y());
    QString ref = address(top, left);
    if (anchor != cell)
        ref += ":" + address(bottom, right);
    if (shown != origin)
        ref = "'" + QString(shown).replace("'", "''") + "'!" + ref;
    if (ref == input->text().mid(start, length))
        return;
    QScopedValueRollback<bool> guard(replacing, true);
    input->setSelection(start, length);
    input->insert(ref);
    length = input->cursorPosition() - start;
}

void Grid::movePointer(QPoint pos) {
    pointer = pos;
    auto bounds = viewport()->rect();
    if (bounds.contains(pos))
        autoScroll.stop();
    else if (!autoScroll.isActive())
        autoScroll.start();
    // When scrolling back, follow the first visible moving row/column.
    // Jumping straight to a frozen header could overwrite a large hidden gap.
    QPoint point(qBound(0, pos.x(), bounds.right()), qBound(0, pos.y(), bounds.bottom()));
    if (fillSource.isValid()) {
        if (pos.x() < 0 && horizontalHeader()->offset())
            point.setX(pinnedExtent(horizontalHeader()));
        if (pos.y() < 0 && verticalHeader()->offset())
            point.setY(pinnedExtent(verticalHeader()));
    }
    auto idx = indexAt(point);
    if (fillSource.isValid()) {
        fillTarget = {};
        if (!idx.isValid() || (pos - fillPress).manhattanLength() < QApplication::startDragDistance()) {
            viewport()->update();
            return;
        }
        // Measure the extension beyond the nearest edge of the source,
        // not the distance travelled across a multi-row/column selection.
        const auto box = viewportBox(fillSource);
        const int col = idx.column(), row = idx.row();
        // The handle straddles the grid lines. Crossing the source to go
        // up or left must not fill a neighbour on the opposite axis.
        const int dx = col < fillSource.left() ? box.left() - pos.x()
                     : col > fillSource.right() && pos.x() > box.right() + 3 ? pos.x() - box.right() : 0;
        const int dy = row < fillSource.top() ? box.top() - pos.y()
                     : row > fillSource.bottom() && pos.y() > box.bottom() + 3 ? pos.y() - box.bottom() : 0;
        if (dx > dy && dx > 0) {
            const int first = qMin(col, fillSource.right() + 1);
            const int last = qMax(col, fillSource.left() - 1);
            fillTarget = {first, fillSource.top(), last - first + 1, fillSource.height()};
        } else if (dy > 0) {
            const int first = qMin(row, fillSource.bottom() + 1);
            const int last = qMax(row, fillSource.top() - 1);
            fillTarget = {fillSource.left(), first, fillSource.width(), last - first + 1};
        }
        viewport()->update();
    } else if (idx.isValid())
        pointAt({idx.column(), idx.row()});
}

void Grid::mouseMoveEvent(QMouseEvent *event) {
    if (dragging || fillSource.isValid()) {
        movePointer(event->pos());
        return;
    }
    if (paintingFormat || handleBox().contains(event->pos()))
        viewport()->setCursor(Qt::CrossCursor);
    else
        viewport()->unsetCursor();
    QTableView::mouseMoveEvent(event);
}

void Grid::mouseReleaseEvent(QMouseEvent *event) {
    if (fillSource.isValid() && event->button() == Qt::LeftButton) {
        movePointer(event->pos());
        const auto source = fillSource, target = fillTarget;
        stopFill();
        if (target.isValid() && fill)
            fill(source, target, event->modifiers().testFlag(Qt::ControlModifier));
        return;
    }
    if (dragging && event->button() == Qt::LeftButton) {
        movePointer(event->pos());
        dragging = false;
        autoScroll.stop();
        return;
    }
    QTableView::mouseReleaseEvent(event);
    if (paintingFormat && pickingFormat && event->button() == Qt::LeftButton && formatPicked) {
        pickingFormat = false;
        formatPicked(true);
    }
}

QRect Grid::filterButtonRect(int column) const {
    if (!filterArea.isValid() || column < filterArea.left() || column > filterArea.right())
        return {};
    auto h = horizontalHeader(), v = verticalHeader();
    const int row = filterArea.top();
    const int size = qMin(17, qMin(columnWidth(column), rowHeight(row)) - 4);
    if (size < 8)
        return {};
    const int right = sectionStart(h, column) + columnWidth(column);
    const int y = sectionStart(v, row) + (rowHeight(row) - size) / 2;
    if ((column >= columnsPinned && right - size - 3 < pinnedExtent(h)) ||
        (row >= rowsPinned && y < pinnedExtent(v)))
        return {};
    return QRect(right - size - 3, y, size, size);
}

void Grid::paintFilters(QPainter &painter) {
    if (!filterArea.isValid())
        return;
    const auto y = sectionStart(verticalHeader(), filterArea.top());
    if (y >= viewport()->height() || y + rowHeight(filterArea.top()) <= 0)
        return;
    painter.save();
    const QColor accent("#107354");
    auto h = horizontalHeader();
    // Only visit columns in the viewport, including the frozen strip.
    for (int x = 0; x < viewport()->width();) {
        const int col = sectionAt(h, x);
        if (col < 0)
            break;
        x = qMax(x + 1, sectionStart(h, col) + columnWidth(col));
        auto box = filterButtonRect(col);
        if (!box.isValid())
            continue;
        const bool active = filteredColumns.contains(col);
        painter.setPen(active ? QColor("#92d2bc") : QColor("#92a5a1"));
        painter.setBrush(active ? accent : QColor("#f6fbf9"));
        painter.drawRoundedRect(box.adjusted(0, 0, -1, -1), 2, 2);
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        painter.translate(box.topLeft());
        painter.scale(box.width() / 16., box.height() / 16.);
        painter.setPen(Qt::NoPen);
        painter.setBrush(active ? Qt::white : accent);
        QPolygonF shape;
        if (active)
            shape << QPointF(3, 4) << QPointF(13, 4) << QPointF(9, 9) << QPointF(9, 12)
                  << QPointF(7, 13) << QPointF(7, 9);
        else
            shape << QPointF(4, 6) << QPointF(12, 6) << QPointF(8, 11);
        painter.drawPolygon(shape);
        painter.restore();
    }
    painter.restore();
}

void Grid::updateValidationList() {
    auto idx = currentIndex();
    auto cells = dynamic_cast<Cells *>(model());
    if (!cells || !idx.isValid() || paintingFormat || editing() || focusPolicy() == Qt::TabFocus ||
        !idx.flags().testFlag(Qt::ItemIsEditable) || !cells->sheet.lists.available(idx.row(), idx.column())) {
        listButton->hide();
        return;
    }
    auto box = visualRect(idx);
    const auto visible = visiblePane(QPoint(idx.column(), idx.row()));
    box = box.intersected(visible);
    int size = qMin(19, box.height() - 3);
    if (size < 10 || box.width() < 12) {
        listButton->hide();
        return;
    }
    // Excel places the arrow just outside the active cell. Move it inside at
    // the right edge, without covering an AutoFilter or the fill handle.
    auto button = QRect(box.right() + 2, box.center().y() - size / 2, size, size);
    if (!visible.contains(button) || button.intersects(filterButtonRect(idx.column() + 1)))
        button.moveRight(box.right() - 5);
    auto filter = filterButtonRect(idx.column());
    if (filter.intersects(button))
        button.moveRight(filter.left() - 2);
    if (!visible.contains(button) || button.left() < box.left()) {
        listButton->hide();
        return;
    }
    listButton->setGeometry(button);
    listButton->show();
}

bool Grid::showValidationList() {
    auto idx = currentIndex();
    auto cells = dynamic_cast<Cells *>(model());
    if (!cells || !idx.isValid() || paintingFormat || editing() || focusPolicy() == Qt::TabFocus ||
        !idx.flags().testFlag(Qt::ItemIsEditable) || !cells->write ||
        !cells->sheet.lists.available(idx.row(), idx.column()))
        return false;
    Array values;
    const auto source = cells->sheet.name;
    try {
        values = cells->choices(idx);
    } catch (const QString &error) {
        if (cells->report)
            cells->report(error);
        return true;
    }
    if (idx != currentIndex() || cells->sheet.name != source)
        return true;
    if (values.isEmpty()) {
        if (cells->report)
            cells->report("В диапазоне списка нет доступных значений.");
        return true;
    }
    auto popup = new QListView(this);
    popup->setObjectName("cellValidationPopup");
    popup->setWindowFlags(Qt::Popup);
    popup->setAttribute(Qt::WA_DeleteOnClose);
    popup->setEditTriggers(NoEditTriggers);
    popup->setUniformItemSizes(true);
    popup->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    popup->setStyleSheet("QListView{background:white;border:1px solid #679684;}"
                         "QListView::item{padding:4px 8px;}"
                         "QListView::item:selected{background:#14765a;color:white;}");
    const auto current = cells->cell(idx.row(), idx.column()).value("value");
    int selected = -1;
    QStringList options;
    auto box = visualRect(idx);
    int width = qMax(125, box.width());
    for (int i = 0; i < values.size(); ++i) {
        auto value = values.at(i);
        auto label = value.isDouble() ? QLocale(QLocale::Russian).toString(value.toDouble(), 'g', 15)
                     : value.isBool() ? (value.toBool() ? QString("ИСТИНА") : QString("ЛОЖЬ"))
                                      : value.toString();
        label.replace('\n', ' ').replace('\r', ' ');
        if (selected < 0 && value == current)
            selected = i;
        if (i < 200)
            width = qMax(width, popup->fontMetrics().horizontalAdvance(label.left(128)) + 42);
        options.append(label);
    }
    auto entries = new QStringListModel(options, popup);
    popup->setModel(entries);
    auto screenRect = screen()->availableGeometry();
    int height = qMin(screenRect.height(), qMax(popup->sizeHintForRow(0), 22) * qMin(10, values.size()) + 4);
    width = qMin(width, qMin(screenRect.width(), 580));
    auto anchor = viewport()->mapToGlobal(box.bottomLeft() + QPoint(0, 2));
    if (anchor.y() + height > screenRect.bottom() + 1)
        anchor.setY(viewport()->mapToGlobal(box.topLeft()).y() - height);
    popup->setGeometry(qBound(screenRect.left(), anchor.x(), screenRect.right() - width + 1),
                       qBound(screenRect.top(), anchor.y(), screenRect.bottom() - height + 1), width, height);
    popup->setCurrentIndex(entries->index(qMax(selected, 0), 0));
    // Preserve the type from the source range. In particular "=..." copied
    // from a literal list must never become executable formula text.
    auto choose = [this, popup, cells, idx, source, values](const QModelIndex &choice) {
        if (!popup->isVisible() || !choice.isValid() || choice.row() >= values.size())
            return;
        auto value = values.at(choice.row());
        popup->close();
        if (idx != currentIndex() || source != cells->sheet.name || !idx.flags().testFlag(Qt::ItemIsEditable))
            return;
        cells->write(idx.row(), idx.column(), Array{Array{value}});
        setFocus();
    };
    connect(popup, &QListView::clicked, popup, choose);
    connect(popup, &QListView::activated, popup, choose);
    connect(cells, &Cells::dataChanged, popup, &QWidget::close);
    connect(selectionModel(), &QItemSelectionModel::currentChanged, popup, &QWidget::close);
    popup->show();
    popup->setFocus();
    return true;
}

void Grid::paintBorders(QPainter &p) {
    const auto cells = dynamic_cast<const Cells *>(model());
    if (!cells || (cells->sheet.borders.isEmpty() && cells->sheet.tables.empty()))
        return;
    auto visible = [this](QHeaderView *header, int limit) {
        QVector<Borders::Section> result;
        for (int pos = 0; pos < limit;) {
            const int i = sectionAt(header, pos);
            if (i < 0)
                break;
            const int start = sectionStart(header, i);
            const int end = start + header->sectionSize(i);
            if (end <= pos)
                break;
            // Put shared edges on Qt's gridline pixel, not inside both cells.
            result.append(Borders::Section{i, qMax(0, start - 1), end - 1});
            pos = end;
        }
        return result;
    };
    const auto rows = visible(verticalHeader(), viewport()->height());
    const auto columns = visible(horizontalHeader(), viewport()->width());
    Borders::paint(p, cells->sheet, rows, columns, cells->zoom / 100., merged);
}

void Grid::paintEvent(QPaintEvent *event) {
    QTableView::paintEvent(event);
    updateValidationList();
    if (!currentIndex().isValid())
        return;
    QPainter painter(viewport());
    paintPanes(painter);
    paintBorders(painter);
    paintFilters(painter);
    const QColor accent("#107354");
    painter.setPen(QPen(accent, 2, paintingFormat ? Qt::DashLine : Qt::SolidLine));
    auto clipToPane = [&](QRect region) {
        int x = region.left() >= columnsPinned ? pinnedExtent(horizontalHeader()) : 0;
        int y = region.top() >= rowsPinned ? pinnedExtent(verticalHeader()) : 0;
        painter.setClipRect(viewport()->rect().adjusted(x, y, 0, 0));
    };
    const auto selected = selectionBlock();
    auto box = selected.isValid() ? viewportBox(selected) : visualRect(currentIndex());
    clipToPane(selected.isValid() ? selected : QRect(currentIndex().column(), currentIndex().row(), 1, 1));
    painter.drawRect(box.adjusted(0, 0, -1, -1));
    painter.setClipping(false);
    const auto handle = handleBox();
    if (fillTarget.isValid()) {
        painter.save();
        clipToPane(fillTarget);
        auto shade = accent;
        shade.setAlpha(25);
        painter.setBrush(shade);
        painter.setPen(QPen(accent, 2, Qt::DashLine));
        painter.drawRect(viewportBox(fillTarget).adjusted(0, 0, -1, -1));
        painter.restore();
    } else if (handle.isValid()) {
        painter.fillRect(handle.adjusted(-1, -1, 1, 1), Qt::white);
        painter.fillRect(handle, accent);
    }
    static const QColor colors[] = {QColor("#2062c5"), QColor("#c3492c"), QColor("#8e46b8"),
                                    QColor("#19897b")};
    int i = 0;
    for (const auto &ref : references) {
        auto box = viewportBox(ref.cells);
        auto color = colors[i++ % 4];
        if (!box.intersects(event->rect()))
            continue;
        painter.setPen(QPen(color, 2, Qt::DashLine));
        color.setAlpha(28);
        painter.setBrush(color);
        clipToPane(ref.cells);
        painter.drawRect(box.adjusted(1, 1, -1, -1));
    }
    if (paintPictures)
        paintPictures(painter);
}

// Paint only the fixed strips of the existing model. Separate million-row
// QTableViews would each allocate another full-size Qt 5 section table.
namespace {
class FrozenHeader : public QWidget {
    QTableView *grid;
    QHeaderView *header;
    bool horizontal;
public:
    FrozenHeader(QTableView *view, QHeaderView *h)
        : QWidget(h->viewport()), grid(view), header(h), horizontal(h->orientation() == Qt::Horizontal) {
        setFocusPolicy(Qt::NoFocus);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#f2f5f7"));
        const int length = horizontal ? width() : height();
        for (int i = 0, pos = 0; pos < length && i < header->count(); ++i) {
            int size = header->sectionSize(i);
            if (!size)
                continue;
            const auto idx = grid->currentIndex();
            bool active = (horizontal ? idx.column() : idx.row()) == i;
            QRect box = horizontal ? QRect(pos, 0, size, height()) : QRect(0, pos, width(), size);
            if (active)
                p.fillRect(box, QColor("#d1ede0"));
            p.setPen(QColor("#d5dee4"));
            p.drawRect(box.adjusted(0, 0, -1, -1));
            p.setPen(QColor(active ? "#086447" : "#49605f"));
            p.drawText(box, Qt::AlignCenter, grid->model()->headerData(i, header->orientation()).toString());
            pos += size;
        }
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton)
            return;
        int pos = horizontal ? e->pos().x() : e->pos().y();
        for (int i = 0; i < header->count(); ++i) {
            pos -= header->sectionSize(i);
            if (pos >= 0)
                continue;
            if (horizontal)
                grid->selectColumn(i);
            else
                grid->selectRow(i);
            grid->setFocus();
            return;
        }
    }
};
}

void Grid::setPanes(const Obj &pane, const QList<QRect> &spans) {
    if (fillSource.isValid())
        stopFill();
    auto state = pane["state"].toString();
    const bool frozen = state == "frozen" || state == "frozenSplit";
    auto count = [&](QString key, int limit) {
        double n = pane[key].toString().toDouble();
        return frozen && n > 0 && n < limit && n == std::floor(n) ? int(n) : 0;
    };
    rowsPinned = count("rows", Rows);
    columnsPinned = count("columns", Columns);
    merged = spans;
    if ((rowsPinned || columnsPinned) && !fixedTop) {
        fixedTop = new FrozenHeader(this, horizontalHeader());
        fixedLeft = new FrozenHeader(this, verticalHeader());
        connect(selectionModel(), &QItemSelectionModel::currentChanged, this, [this] {
            fixedTop->update();
            fixedLeft->update();
        });
    }
    updateHeaders();
    viewport()->update();
}

int Grid::pinnedExtent(QHeaderView *header) const {
    bool horizontal = header == horizontalHeader();
    int count = horizontal ? columnsPinned : rowsPinned;
    if (!count)
        return 0;
    int space = horizontal ? viewport()->width() : viewport()->height();
    int pixels = header->sectionPosition(count);
    // Keep at least one usable strip on small windows or at high zoom.
    return pixels > 0 && pixels < space - 32 ? pixels : 0;
}

int Grid::sectionAt(QHeaderView *header, int point) const {
    if (point < 0 || point >= pinnedExtent(header))
        return header->logicalIndexAt(point);
    int end = header == horizontalHeader() ? columnsPinned : rowsPinned;
    int lo = 0;
    while (lo < end) {
        const int mid = lo + (end - lo) / 2;
        if (header->sectionPosition(mid) + header->sectionSize(mid) <= point)
            lo = mid + 1;
        else
            end = mid;
    }
    return lo;
}

int Grid::sectionStart(QHeaderView *header, int index) const {
    int count = header == horizontalHeader() ? columnsPinned : rowsPinned;
    if (index >= 0 && index < count && pinnedExtent(header))
        return header->sectionPosition(index);
    return header->sectionViewportPosition(index);
}

void Grid::updateHeaders() {
    if (!fixedTop)
        return;
    auto h = horizontalHeader(), v = verticalHeader();
    int width = pinnedExtent(h), height = pinnedExtent(v);
    fixedTop->setGeometry(0, 0, width, h->viewport()->height());
    fixedLeft->setGeometry(0, 0, v->viewport()->width(), height);
    fixedTop->setVisible(width && h->offset());
    fixedLeft->setVisible(height && v->offset());
    fixedTop->update();
    fixedLeft->update();
}

void Grid::resizeEvent(QResizeEvent *event) {
    QTableView::resizeEvent(event);
    updateHeaders();
}

void Grid::scrollContentsBy(int dx, int dy) {
    QTableView::scrollContentsBy(dx, dy);
    if (rowsPinned || columnsPinned) {
        updateHeaders();
        if (editing())
            updateEditorGeometries();
        viewport()->update();
    }
}

QRect Grid::visualRect(const QModelIndex &idx) const {
    auto box = QTableView::visualRect(idx);
    if (idx.isValid() && !box.isEmpty()) {
        if (idx.column() < columnsPinned && pinnedExtent(horizontalHeader()))
            box.moveLeft(horizontalHeader()->sectionPosition(idx.column()));
        if (idx.row() < rowsPinned && pinnedExtent(verticalHeader()))
            box.moveTop(verticalHeader()->sectionPosition(idx.row()));
    }
    return box;
}

QModelIndex Grid::indexAt(const QPoint &point) const {
    if ((!rowsPinned && !columnsPinned) || !model() ||
        (point.x() >= pinnedExtent(horizontalHeader()) && point.y() >= pinnedExtent(verticalHeader())))
        return QTableView::indexAt(point);
    int col = sectionAt(horizontalHeader(), point.x()), row = sectionAt(verticalHeader(), point.y());
    if (row < rowsPinned || col < columnsPinned)
        for (const auto &span : merged)
            if (span.contains(col, row))
                return model()->index(span.top(), span.left());
    return model()->index(row, col);
}

void Grid::setSelection(const QRect &rect, QItemSelectionModel::SelectionFlags flags) {
    auto box = rect.normalized();
    if ((rowsPinned || columnsPinned) &&
        (box.left() < pinnedExtent(horizontalHeader()) || box.top() < pinnedExtent(verticalHeader()))) {
        auto a = indexAt(box.topLeft()), b = indexAt(box.bottomRight());
        if (a.isValid() && b.isValid()) {
            selectionModel()->select(QItemSelection(a, b), flags);
            return;
        }
    }
    QTableView::setSelection(rect, flags);
}

void Grid::scrollTo(const QModelIndex &idx, ScrollHint hint) {
    int oldX = horizontalScrollBar()->value(), oldY = verticalScrollBar()->value();
    QTableView::scrollTo(idx, hint);
    if ((!rowsPinned && !columnsPinned) || !idx.isValid())
        return;
    auto adjust = [&](QHeaderView *header, QScrollBar *bar, int section, int count, int old) {
        int pixels = pinnedExtent(header);
        if (!pixels)
            return;
        if (section < count) {
            bar->setValue(old);
            return;
        }
        // Per-item scrolling. Reveal a cell that Qt put under the fixed strip.
        if (header->sectionViewportPosition(section) < pixels) {
            int n = section, left = pixels;
            while (n > 0 && left > 0)
                left -= header->sectionSize(--n);
            int visible = n;
            if (header->sectionsHidden())
                for (int i = 0; i < n; ++i)
                    visible -= header->isSectionHidden(i);
            bar->setValue(visible);
        }
    };
    adjust(horizontalHeader(), horizontalScrollBar(), idx.column(), columnsPinned, oldX);
    adjust(verticalHeader(), verticalScrollBar(), idx.row(), rowsPinned, oldY);
}

void Grid::paintPanes(QPainter &p) {
    if (!rowsPinned && !columnsPinned)
        return;
    auto h = horizontalHeader(), v = verticalHeader();
    int width = pinnedExtent(h), height = pinnedExtent(v);
    const int top = v->offset() ? height : 0, left = h->offset() ? width : 0;
    p.save();
    // Draw either strip only if the corresponding axis has actually scrolled.
    for (int y = 0; (top || left) && y < viewport()->height();) {
        int row = sectionAt(v, y);
        if (row < 0 || rowHeight(row) <= 0)
            break;
        int rowEnd = sectionStart(v, row) + rowHeight(row);
        int right = y < top ? viewport()->width() : left;
        for (int x = 0; x < right;) {
            int col = sectionAt(h, x);
            if (col < 0 || columnWidth(col) <= 0)
                break;
            auto idx = indexAt({x, y});
            if (idx.isValid() && idx.row() == row && idx.column() == col) {
                p.save();
                p.setClipRect(QRect(x, y, viewport()->width() - x, viewport()->height() - y),
                              Qt::IntersectClip);
                QStyleOptionViewItem option = viewOptions();
                option.rect = visualRect(idx);
                option.state &= ~QStyle::State_HasFocus;
                if (selectionModel()->isSelected(idx))
                    option.state |= QStyle::State_Selected;
                p.fillRect(option.rect, Qt::white);
                itemDelegate(idx)->paint(&p, option, idx);
                if (showGrid()) {
                    p.setPen(QColor("#dbe2e8"));
                    auto end = option.rect.bottomRight() + QPoint(1, 1);
                    p.drawLine(option.rect.left(), end.y(), end.x(), end.y());
                    p.drawLine(end.x(), option.rect.top(), end.x(), end.y());
                }
                p.restore();
            }
            x = qMax(x + 1, sectionStart(h, col) + columnWidth(col));
        }
        y = qMax(y + 1, rowEnd);
    }
    p.setPen(QColor("#819e92"));
    if (width)
        p.drawLine(width - 1, 0, width - 1, viewport()->height());
    if (height)
        p.drawLine(0, height - 1, viewport()->width(), height - 1);
    p.restore();
}
