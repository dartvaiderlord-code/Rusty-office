#pragma once
#include <QtWidgets>

// The scene uses logical pixels at 96 dpi. Marker positions are measured
// from the text area, so zoom and the viewport scroll never affect the file.
class ParagraphRuler : public QWidget {
    QGraphicsView *view;
    QTextEdit *edit;
    enum Handle { None, First, Hanging, Left, Right, PageLeft, PageRight };
    Handle drag = None;
    int pressedAt = 0;
    qreal value = 0;
    static constexpr qreal cm = 96. / 2.54;
    qreal scale() const { return view->transform().m11(); }
    qreal origin() const {
        return view->mapFromScene(QPointF(0, 0)).x() +
               (edit->frameWidth() + edit->document()->rootFrame()->frameFormat().leftMargin()) * scale();
    }
    qreal span() const {
        auto frame = edit->document()->rootFrame()->frameFormat();
        return edit->viewport()->width() - frame.leftMargin() - frame.rightMargin();
    }
    qreal position(Handle which) const {
        if (which == drag)
            return value;
        const auto fmt = edit->textCursor().blockFormat();
        if (which == PageLeft || which == PageRight)
            return which == PageLeft ? 0. : span();
        if (which == Right)
            return span() - fmt.rightMargin();
        if (which == First)
            return (drag == Left ? value : fmt.leftMargin()) + fmt.textIndent();
        return drag == Hanging || drag == Left ? value : fmt.leftMargin();
    }
    int xAt(Handle which) const { return qRound(origin() + position(which) * scale()); }
    Handle hit(const QPoint &point) const {
        auto cursor = edit->textCursor();
        if (!edit->isReadOnly() && changeMargin && point.y() >= 4 && point.y() <= 22) {
            int left = xAt(PageLeft) - point.x();
            int right = point.x() - xAt(PageRight);
            // The outside portion of each handle is reserved for the page.
            // Keep the original inner triangles available for paragraph indents.
            if (left >= 8 && left <= 19)
                return PageLeft;
            if (right >= 8 && right <= 19)
                return PageRight;
        }
        if (edit->isReadOnly() || cursor.hasComplexSelection() || cursor.currentTable() ||
            cursor.currentList() || span() < cm)
            return None;
        if (point.y() <= 11)
            return qAbs(point.x() - xAt(First)) <= 7 ? First : None;
        if (qAbs(point.x() - xAt(Right)) <= 7)
            return Right;
        if (qAbs(point.x() - xAt(Left)) <= 7)
            return point.y() >= 21 ? Left : Hanging;
        return None;
    }
    bool pageDrag() const { return drag == PageLeft || drag == PageRight; }
    qreal pageMargin() const {
        const auto frame = edit->document()->rootFrame()->frameFormat();
        return drag == PageLeft ? frame.leftMargin() + value : frame.rightMargin() + span() - value;
    }
    void moveHandle(int x) {
        if (pageDrag()) {
            const auto frame = edit->document()->rootFrame()->frameFormat();
            const auto current = drag == PageLeft ? frame.leftMargin() : frame.rightMargin();
            const auto direction = drag == PageLeft ? 1 : -1;
            const auto raw = current + direction * (x - pressedAt) / scale();
            const auto snapped = qRound(raw * 10 / cm) * cm / 10;
            const auto bound = qMax(0., current + span() - cm);
            const auto next = qBound(0., snapped, bound);
            value = drag == PageLeft ? next - current : span() - next + current;
            update();
            return;
        }
        const auto fmt = edit->textCursor().blockFormat();
        qreal a = 0, b = span() - fmt.rightMargin() - cm;
        if (drag == Left) {
            a = qMax(0., -fmt.textIndent());
            b -= qMax(0., fmt.textIndent());
        }
        if (drag == Right) {
            a = fmt.leftMargin() + qMax(0., fmt.textIndent()) + cm;
            b = span();
        }
        if (a <= b) {
            // Snap the distance from the relevant margin to a millimetre.
            qreal px = (x - origin()) / scale();
            qreal rounded = qRound((drag == Right ? span() - px : px) * 10 / cm) * cm / 10;
            value = qBound(a, drag == Right ? span() - rounded : rounded, b);
        }
        update();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#e9edf3"));
        auto x = origin();
        auto width = span() * scale();
        if (width <= 0)
            return;
        auto paper = view->mapFromScene(QPointF(0, 0)).x();
        p.fillRect(QRectF(paper, 4, edit->width() * scale(), 19), QColor("#ced8e6"));
        p.fillRect(QRectF(x, 4, width, 19), Qt::white);
        QFont small = font();
        small.setPixelSize(11);
        p.setFont(small);
        p.setPen(QColor("#495c78"));
        const qreal unit = cm * scale();
        for (int i = 0; i * unit <= width * 10; i += unit >= 28 ? 1 : 5) {
            auto tick = qRound(x + i * unit / 10);
            if (i % 10 == 0) {
                if (i && (unit >= 20 || i % 20 == 0))
                    p.drawText(QRect(tick - 10, 4, 20, 19), Qt::AlignCenter, QString::number(i / 10));
            } else {
                p.drawLine(tick, 12, tick, i % 5 == 0 ? 17 : 14);
            }
        }
        if (changeMargin && !edit->isReadOnly()) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor("#3267a9"));
            for (Handle side : {PageLeft, PageRight}) {
                int center = xAt(side) + (side == PageLeft ? -13 : 13);
                p.drawRoundedRect(QRect(center - 3, 5, 6, 16), 3, 3);
            }
            if (pageDrag()) {
                p.setPen(QColor("#2862ac"));
                p.drawLine(xAt(drag), 0, xAt(drag), height());
                auto text = QString("%1 мм").arg(qRound(pageMargin() * 10 / cm));
                QRect box(qBound(0, xAt(drag) - 33, qMax(0, this->width() - 66)), 1, 66, 24);
                p.fillRect(box, QColor("#2054ad"));
                p.setPen(Qt::white);
                p.drawText(box, Qt::AlignCenter, text);
                return;
            }
        }
        if (edit->textCursor().currentTable() || edit->textCursor().currentList())
            return;
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QColor("#1c519f"));
        auto marker = [&](Handle which, int base, int tip) {
            int at = xAt(which);
            p.setBrush(which == drag ? QColor("#2054ad") : QColor("#ecf5ff"));
            QPolygon triangle;
            triangle << QPoint(at - 6, base) << QPoint(at + 6, base) << QPoint(at, tip);
            p.drawPolygon(triangle);
        };
        marker(First, 1, 10);
        marker(Right, 21, 12);
        marker(Hanging, 20, 12);
        p.setBrush(drag == Left ? QColor("#2054ad") : QColor("#ecf5ff"));
        p.drawRect(xAt(Left) - 6, 21, 12, 5);
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton)
            return;
        auto handle = hit(e->pos());
        if (handle != None) {
            pressedAt = e->pos().x();
            value = position(handle);
            drag = handle;
            if (pageDrag())
                setFocus(Qt::MouseFocusReason);
            update();
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (drag == None)
            setCursor(hit(e->pos()) == None ? Qt::ArrowCursor : Qt::SizeHorCursor);
        else
            moveHandle(e->pos().x());
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton || drag == None)
            return;
        // Clicking an existing Word indent must not round its value.
        if (e->pos().x() == pressedAt) {
            if (pageDrag()) {
                view->setFocus();
                edit->setFocus();
            }
            drag = None;
            update();
            return;
        }
        auto cursor = edit->textCursor();
        moveHandle(e->pos().x());
        if (pageDrag()) {
            const bool left = drag == PageLeft;
            const auto mm = pageMargin() * 10 / cm;
            drag = None;
            if (!edit->isReadOnly())
                changeMargin(left, qRound(mm * 100.) / 100.);
            view->setFocus();
            edit->setFocus();
            update();
            return;
        }
        QTextBlockFormat fmt;
        const auto before = cursor.blockFormat();
        if (drag == Right)
            fmt.setRightMargin(span() - value);
        else if (drag == First)
            fmt.setTextIndent(value - before.leftMargin());
        else {
            fmt.setLeftMargin(value);
            if (drag == Hanging)
                fmt.setTextIndent(before.leftMargin() + before.textIndent() - value);
        }
        drag = None;
        if (!edit->isReadOnly())
            cursor.mergeBlockFormat(fmt);
        view->setFocus();
        edit->setFocus();
        update();
    }
    bool event(QEvent *e) override {
        if (e->type() == QEvent::ShortcutOverride && drag != None &&
            static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape) {
            e->accept();
            return true;
        }
        return QWidget::event(e);
    }
    void keyPressEvent(QKeyEvent *e) override {
        if (e->key() == Qt::Key_Escape && drag != None) {
            drag = None;
            view->setFocus();
            edit->setFocus();
            update();
            return;
        }
        QWidget::keyPressEvent(e);
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton && !edit->isReadOnly() && openPageSettings &&
            (e->x() < origin() || e->x() > origin() + span()*scale())) {
            drag = None;
            openPageSettings();
        }
    }
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::Resize)
            update();
        return false;
    }

public:
    std::function<void(bool, double)> changeMargin;
    std::function<void()> openPageSettings;
    ParagraphRuler(QGraphicsView *paper, QTextEdit *editor) : view(paper), edit(editor) {
        setFixedHeight(28);
        setMouseTracking(true);
        setAccessibleName("Линейка абзаца");
        setToolTip("Синие метки по бокам меняют поля страницы. Двойной щелчок по полю открывает настройки.\n"
                   "Сверху — первая строка. Снизу — выступ и правый отступ. "
                   "Переместите прямоугольник, чтобы сдвинуть весь абзац.");
        view->viewport()->installEventFilter(this);
        connect(view->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { update(); });
        connect(edit, &QTextEdit::cursorPositionChanged, this, [this] { update(); });
        connect(edit, &QTextEdit::textChanged, this, [this] { update(); });
    }
};
