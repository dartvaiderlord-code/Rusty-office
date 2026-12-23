#pragma once
#include <QtWidgets>

// All distances are measured in the page scene. Paint only the visible page
// fragments and keep a fixed-size hit area even at fractional zoom.
class VerticalRuler final : public QWidget {
    QGraphicsView *view;
    QTextEdit *edit;
    static constexpr double mm = 96. / 25.4;
    int moving = -1;
    int page = 0;
    int press = 0;
    double initial = 0, pending = 0;

    double zoom() const { return view->transform().m22(); }
    double heightPx() const { return edit->document()->pageSize().height(); }
    double yStart(int i) const {
        return view->mapFromScene(QPointF(0, edit->frameWidth() + i * heightPx())).y();
    }
    double margin(int side) const {
        const auto frame = edit->document()->rootFrame()->frameFormat();
        return side ? frame.bottomMargin() : frame.topMargin();
    }
    int at(int y) const {
        return qBound(0, qFloor((y - yStart(0)) / qMax(1., heightPx() * zoom())),
                      qMax(0, edit->document()->pageCount() - 1));
    }
    double handle(int i, int side) const {
        double distance = moving == side && i == page ? pending : margin(side);
        return yStart(i) + (side ? heightPx() - distance : distance) * zoom();
    }
    int hit(int y) const {
        if (heightPx() < 1 || edit->isReadOnly())
            return -1;
        const int i = at(y);
        for (int side : {0, 1})
            if (qAbs(y - handle(i, side)) <= 7)
                return side;
        return -1;
    }
    void moveTo(int y) {
        const double delta = (y - press) * (moving ? -1. : 1.) / zoom();
        const int upper = qMax(0, qFloor((heightPx() - margin(1 - moving)) / mm) - 2);
        pending = qBound(0, qRound((initial + delta) / mm), upper) * mm;
        if (guide)
            guide(page * heightPx() + (moving ? heightPx() - pending : pending));
        update();
    }
    void end() {
        moving = -1;
        if (guide)
            guide(-1);
        update();
        view->setFocus();
        edit->setFocus();
    }
    bool eventFilter(QObject *, QEvent *e) override {
        if (e->type() == QEvent::Resize || e->type() == QEvent::Show)
            update();
        return false;
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton)
            return;
        moving = hit(e->y());
        if (moving < 0)
            return;
        setFocus(Qt::MouseFocusReason);
        page = at(e->y());
        press = e->y();
        initial = pending = margin(moving);
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (moving >= 0)
            moveTo(e->y());
        else
            setCursor(hit(e->y()) >= 0 ? Qt::SizeVerCursor : Qt::ArrowCursor);
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton || moving < 0)
            return;
        if (e->y() != press && !edit->isReadOnly()) {
            moveTo(e->y());
            if (apply && qAbs(initial - pending) > .01)
                apply(moving ? "bottom" : "top", qRound(pending / mm));
        }
        end();
    }
    bool event(QEvent *e) override {
        if (e->type() == QEvent::ShortcutOverride && moving >= 0 &&
            static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape) {
            e->accept();
            return true;
        }
        return QWidget::event(e);
    }
    void keyPressEvent(QKeyEvent *e) override {
        if (moving >= 0 && e->key() == Qt::Key_Escape)
            end();
        else
            QWidget::keyPressEvent(e);
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton && !edit->isReadOnly() && settings) {
            end();
            settings();
        }
    }
    void wheelEvent(QWheelEvent *e) override {
        auto bar = view->verticalScrollBar();
        bar->setValue(bar->value() - (e->pixelDelta().y() ? e->pixelDelta().y() : e->angleDelta().y()));
        e->accept();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#e9edf3"));
        if (heightPx() < 1)
            return;
        auto f = font();
        f.setPixelSize(11);
        p.setFont(f);
        const auto unit = mm * zoom();
        const int first = at(0), last = at(height());
        for (int i = first; i <= last; ++i) {
            const double start = yStart(i), stop = start + heightPx() * zoom();
            const auto upper = handle(i, 0), lower = handle(i, 1);
            p.fillRect(QRectF(5, start, 20, stop - start), QColor("#ced8e6"));
            p.fillRect(QRectF(5, upper, 20, lower - upper), Qt::white);
            p.setPen(QColor("#495c78"));
            for (int n = 1; n * unit < lower - upper; ++n) {
                int y = qRound(upper + n * unit);
                if (y < -8 || y > height() + 8)
                    continue;
                if (n % 10 == 0)
                    p.drawText(QRect(5, y - 8, 20, 16), Qt::AlignCenter, QString::number(n / 10));
                else if (unit >= 2.8 || n % 5 == 0)
                    p.drawLine(18, y, n % 5 ? 20 : 23, y);
            }
            if (edit->isReadOnly())
                continue;
            p.setPen(Qt::NoPen);
            p.setBrush(QColor("#3267a9"));
            for (auto y : {upper, lower})
                p.drawRoundedRect(QRectF(7, y - 3, 16, 6), 3, 3);
            if (i == page && moving >= 0) {
                QRect tag(1, qRound(handle(i, moving)) - 10, width() - 2, 20);
                p.fillRect(tag, QColor("#2054ad"));
                p.setPen(Qt::white);
                p.drawText(tag, Qt::AlignCenter, QString::number(qRound(pending / mm)));
            }
        }
    }
public:
    std::function<void(QString, double)> apply;
    std::function<void(double)> guide;
    std::function<void()> settings;
    VerticalRuler(QGraphicsView *paper, QTextEdit *editor) : view(paper), edit(editor) {
        setObjectName("verticalRuler");
        setFixedWidth(30);
        setMouseTracking(true);
        setAccessibleName("Вертикальная линейка");
        setToolTip("Перетащите синюю метку, чтобы задать поле в миллиметрах. Двойной щелчок открывает параметры страницы.");
        view->viewport()->installEventFilter(this);
        connect(view->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { update(); });
        connect(edit, &QTextEdit::textChanged, this, [this] { update(); });
        connect(edit->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
                this, [this] { update(); });
    }
};
