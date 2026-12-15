#include "grid.h"

Grid::Grid() {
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
    if (!canPick())
        return;
    for (auto ref : references) {
        auto pos = input->cursorPosition();
        if (pos < ref.offset || pos > ref.offset + ref.length)
            continue;
        auto parts = input->text().mid(ref.offset, ref.length).split(':');
        for (QString &part : parts) {
            bool col = part.startsWith('$'), row = part.lastIndexOf('$') > 0;
            part.remove('$');
            // A1 -> $A$1 -> A$1 -> $A1 -> A1
            if (col == row) {
                int i = 0;
                while (i < part.size() && !part.at(i).isDigit())
                    ++i;
                part.insert(i, '$');
            }
            if (!col)
                part.prepend('$');
        }
        input->setSelection(ref.offset, ref.length);
        input->insert(parts.join(':'));
        return;
    }
}

void Grid::keyPressEvent(QKeyEvent *event) {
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
    const auto idx = indexAt(event->pos());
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
        if (append && start > 1 && !QString("(,+-*/^=&<>:").contains(input->text().at(start - 1))) {
            QScopedValueRollback<bool> guard(replacing, true);
            input->setSelection(start, length);
            input->insert(",");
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
    auto idx = indexAt({qBound(0, pos.x(), bounds.right()), qBound(0, pos.y(), bounds.bottom())});
    if (idx.isValid())
        pointAt({idx.column(), idx.row()});
}

void Grid::mouseMoveEvent(QMouseEvent *event) {
    if (dragging) {
        movePointer(event->pos());
        return;
    }
    QTableView::mouseMoveEvent(event);
}

void Grid::mouseReleaseEvent(QMouseEvent *event) {
    if (dragging && event->button() == Qt::LeftButton) {
        movePointer(event->pos());
        dragging = false;
        autoScroll.stop();
        return;
    }
    QTableView::mouseReleaseEvent(event);
}

void Grid::paintEvent(QPaintEvent *event) {
    QTableView::paintEvent(event);
    if (!currentIndex().isValid())
        return;
    QPainter painter(viewport());
    painter.setPen(QPen(QColor("#107354"), 2));
    painter.drawRect(visualRect(currentIndex()).adjusted(0, 0, -1, -1));
    static const QColor colors[] = {QColor("#2062c5"), QColor("#c3492c"), QColor("#8e46b8"),
                                    QColor("#19897b")};
    int i = 0;
    for (const auto &ref : references) {
        auto rect = ref.cells;
        QRect box(columnViewportPosition(rect.left()), rowViewportPosition(rect.top()),
                  columnViewportPosition(rect.right()) + columnWidth(rect.right()) -
                      columnViewportPosition(rect.left()),
                  rowViewportPosition(rect.bottom()) + rowHeight(rect.bottom()) -
                      rowViewportPosition(rect.top()));
        auto color = colors[i++ % 4];
        if (!box.intersects(event->rect()))
            continue;
        painter.setPen(QPen(color, 2, Qt::DashLine));
        color.setAlpha(28);
        painter.setBrush(color);
        painter.drawRect(box.adjusted(1, 1, -1, -1));
    }
}
