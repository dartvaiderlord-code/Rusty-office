#include "theme.h"
#include "reader.h"
#include <QtConcurrent>
#include <poppler-qt5.h>

namespace Red {
PdfPtr Pdf::load(const QByteArray &bytes, const QString &path) {
    auto pdf = std::make_shared<Pdf>();
    auto &doc = pdf->document;
    doc.reset(path.isEmpty() ? Poppler::Document::loadFromData(bytes) : Poppler::Document::load(path));
    if (doc && doc->isLocked())
        throw QString("PDF защищён паролем. Откройте незашифрованную копию.");
    if (!doc || doc->isLocked() || doc->numPages() < 1 || doc->numPages() > 10000)
        throw QString("Нет доступных страниц или документ превышает лимит в 10 000 страниц.");
    doc->setRenderHint(Poppler::Document::Antialiasing, true);
    doc->setRenderHint(Poppler::Document::TextAntialiasing, true);
    pdf->sizes.reserve(doc->numPages());
    for (int i = 0; i < doc->numPages(); ++i) {
        std::unique_ptr<Poppler::Page> page(doc->page(i));
        auto size = page ? page->pageSizeF() : QSizeF();
        if (!(size.width() >= 1 && size.height() >= 1 && size.width() <= 20000 && size.height() <= 20000))
            throw QString("Недопустимый размер страницы %1.").arg(i + 1);
        pdf->sizes.append(size);
    }
    return pdf;
}

QImage Pdf::render(int index, int width) const {
    if (djvu)
        return renderDjvu(index, width);
    std::unique_ptr<Poppler::Page> page(document->page(index));
    if (!page)
        return {};
    auto size = sizes.at(index);
    double factor = qMin(width / size.width(), qSqrt(8e6 / (size.width() * size.height())));
    factor = qMin(factor, 16000. / qMax(size.width(), size.height()));
    return page->renderToImage(72 * factor, 72 * factor);
}

class Reader::Numbers : public QAbstractListModel {
    int count = 0;

public:
    explicit Numbers(QObject *parent) : QAbstractListModel(parent) {}
    int rowCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : count; }
    QVariant data(const QModelIndex &idx, int role) const override {
        if (role == Qt::DisplayRole)
            return idx.row() + 1;
        return {};
    }
    void reset(int n) {
        beginResetModel();
        count = n;
        endResetModel();
    }
};

class Reader::Thumbnails : public QStyledItemDelegate {
    Reader *reader;

public:
    explicit Thumbnails(Reader *r) : QStyledItemDelegate(r), reader(r) {}
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {148, 174}; }
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override {
        int n = index.row();
        if (!reader->pdf || n >= reader->boxes.size())
            return;
        const auto size = reader->pdf->sizes.at(n).scaled(106, 132, Qt::KeepAspectRatio).toSize();
        QRect page(QPoint(), size);
        page.moveCenter(opt.rect.center() - QPoint(0, 10));
        bool active = n == reader->current;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (active || (opt.state & QStyle::State_MouseOver)) {
            p->setPen(Qt::NoPen);
            p->setBrush(
                QColor(darkMode() ? (active ? "#512d39" : "#343e4c") : (active ? "#fff0ef" : "#f1f3f5")));
            p->drawRoundedRect(opt.rect.adjusted(8, 3, -8, -3), 8, 8);
        }
        reader->drawPage(p, n, page, true);
        p->setPen(QPen(QColor(active ? "#c72f3c" : "#d6dbe2"), active ? 2 : 1));
        p->setBrush(Qt::NoBrush);
        p->drawRect(page.adjusted(-1, -1, 0, 0));
        p->setPen(QColor(darkMode() ? (active ? "#ff96a7" : "#becada") : (active ? "#b72135" : "#536273")));
        auto f = p->font();
        f.setBold(active);
        p->setFont(f);
        p->drawText(opt.rect.adjusted(0, 0, 0, -10), Qt::AlignHCenter | Qt::AlignBottom,
                    QString::number(n + 1));
        p->restore();
    }
};

Reader::Reader(QWidget *parent)
    : QAbstractScrollArea(parent), navigation(new QListView), numbers(new Numbers(this)) {
    renderThread.setMaxThreadCount(1);
    renderThread.setStackSize(8 << 20);
    setFocusPolicy(Qt::StrongFocus);
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setBackgroundRole(QPalette::Base);
    viewport()->setCursor(Qt::OpenHandCursor);
    viewport()->setMouseTracking(true);
    autoScroll.setInterval(30);
    connect(&autoScroll, &QTimer::timeout, this, [this] {
        if (!selecting)
            return;
        auto move = [](QScrollBar *bar, int x, int extent) {
            const int d = x < 0 ? x : qMax(0, x - extent + 1);
            bar->setValue(bar->value() + qBound(-45, d, 45));
        };
        move(horizontalScrollBar(), pointer.x(), viewport()->width());
        move(verticalScrollBar(), pointer.y(), viewport()->height());
        extendSelection(pointer);
    });
    navigation->setModel(numbers);
    navigation->setItemDelegate(new Thumbnails(this));
    navigation->setUniformItemSizes(true);
    navigation->setVerticalScrollMode(QListView::ScrollPerPixel);
    navigation->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    navigation->setMouseTracking(true);
    navigation->setFixedWidth(174);
    navigation->setObjectName("navigation");
    navigation->setAccessibleName("Миниатюры страниц");
    connect(navigation, &QListView::clicked, this, [this](QModelIndex i) {
        goTo(i.row());
        setFocus();
    });
    connect(navigation, &QListView::activated, this, [this](QModelIndex i) { goTo(i.row()); });
    connect(navigation->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { schedule(); });
    repaintLater.setSingleShot(true);
    connect(&repaintLater, &QTimer::timeout, this, &Reader::renderNext);
}

void Reader::contextMenuEvent(QContextMenuEvent *event) {
    // Qt may send a context-menu event in addition to the right press.
    if (event->reason() == QContextMenuEvent::Mouse && hasSelection()) {
        event->accept();
        return;
    }
    QMenu menu(this);
    menu.addAction("Копировать выделенное\tCtrl+C", this, &Reader::copy)->setEnabled(hasSelection());
    menu.addAction("Выделить всё\tCtrl+A", this, &Reader::selectAll);
    menu.addAction("Копировать текст страницы", this, &Reader::copyPage);
    menu.addAction("По ширине", [this] { setMode(Width); });
    menu.addAction("Страница целиком", [this] { setMode(Whole); });
    menu.addSeparator();
    menu.addAction("Переключить режим чтения", this, &Reader::toggleReading);
    menu.addAction("Настройки…", this, &Reader::preferences);
    menu.exec(event->globalPos());
}
Reader::~Reader() {
    resetOcr();
    if (searching)
        searching->store(false);
}
void Reader::showPdf(PdfPtr data) {
    if (searching)
        searching->store(false);
    emit searchStatus({});
    matches.clear();
    needle.clear();
    match = -1;
    pdf = std::move(data);
    current = 0;
    images.clear();
    clearSelection();
    layers.clear();
    moving = false;
    unavailable.clear();
    boxes.clear();
    numbers->reset(pdf ? pdf->sizes.size() : 0);
    arrange(false);
    if (pdf)
        goTo(0);
    emit pageChanged(0);
}
int Reader::pageAt(int y) const {
    auto it = std::lower_bound(boxes.cbegin(), boxes.cend(), y,
                               [](const QRect &box, int pos) { return box.bottom() + 10 < pos; });
    return qMin(int(it - boxes.cbegin()), boxes.size() - 1);
}

void Reader::arrange(bool preserve) {
    if (!pdf || layingOut)
        return;
    QScopedValueRollback<bool> lock(layingOut, true);
    auto h = horizontalScrollBar(), v = verticalScrollBar();
    int width = viewport()->width(), height = viewport()->height();
    if (width < 20 || height < 20)
        return;
    double dx = 0.5, dy = 0.;
    if (preserve && !boxes.isEmpty()) {
        auto old = boxes.at(current);
        dx = (h->value() + width / 2. - old.x()) / old.width();
        dy = (v->value() + height / 2. - old.y()) / old.height();
    } else
        preserve = false;
    double widest = 0, tallest = 0;
    for (auto s : pdf->sizes) {
        widest = qMax(widest, s.width());
        tallest = qMax(tallest, s.height());
    }
    if (mode != Manual) {
        scale = (width - 64) / widest;
        if (mode == Whole)
            scale = qMin(scale, (height - 44) / tallest);
        scale = qBound(0.01, scale, 4.);
    }
    boxes.resize(pdf->sizes.size());
    const int canvas = qMax(width, qRound(widest * scale) + 48);
    int y = 20;
    for (int i = 0; i < boxes.size(); ++i) {
        auto size = (pdf->sizes[i] * scale).toSize().expandedTo(QSize(1, 1));
        boxes[i] = QRect((canvas - size.width()) / 2, y, size.width(), size.height());
        y += size.height() + 20;
    }
    h->setRange(0, canvas - width);
    h->setPageStep(width);
    h->setSingleStep(40);
    v->setRange(0, qMax(0, y - height));
    v->setPageStep(height);
    v->setSingleStep(48);
    auto box = boxes[current];
    h->setValue(preserve ? qRound(box.left() + box.width() * dx - width / 2.) : 0);
    v->setValue(preserve ? qRound(box.top() + box.height() * dy - height / 2.) : 0);
    positionOcr();
    emit zoomChanged(percent(), mode);
    viewport()->update();
    schedule();
}

void Reader::zoomBy(int steps) {
    mode = Manual;
    scale = qBound(0.20, scale * qPow(1.15, steps), 16. / 3.);
    arrange();
}
void Reader::actualSize() { setZoom(100); }
void Reader::setZoom(int value) {
    if (value == 0) {
        setMode(Width);
        return;
    }
    if (value == -1) {
        setMode(Whole);
        return;
    }
    scale = qBound(15, value, 400) / 75.;
    setMode(Manual);
}
void Reader::setMode(Mode m) {
    mode = m;
    arrange();
}
void Reader::resizeEvent(QResizeEvent *event) {
    QAbstractScrollArea::resizeEvent(event);
    arrange();
}
void Reader::activate(int n) {
    if (n < 0 || n >= boxes.size())
        return;
    current = n;
    emit pageChanged(current);
    if (navigation->isVisible()) {
        navigation->scrollTo(numbers->index(n), QAbstractItemView::EnsureVisible);
        navigation->viewport()->update();
    }
}
void Reader::goTo(int n) {
    if (n < 0 || n >= boxes.size())
        return;
    verticalScrollBar()->setValue(boxes[n].top() - 20);
    activate(n);
    viewport()->update();
}
void Reader::scrollContentsBy(int, int) {
    int page = pageAt(verticalScrollBar()->value() + viewport()->height() / 2);
    if (!layingOut && page != current)
        activate(page);
    positionOcr();
    viewport()->update();
    schedule();
}
void Reader::wheelEvent(QWheelEvent *event) {
    if (event->modifiers() & Qt::ControlModifier) {
        zoomBy(event->angleDelta().y() > 0 ? 1 : -1);
        event->accept();
    } else
        QAbstractScrollArea::wheelEvent(event);
}
void Reader::keyPressEvent(QKeyEvent *event) {
    if (event->matches(QKeySequence::SelectAll)) {
        selectAll();
        return;
    }
    if (event->matches(QKeySequence::Copy)) {
        copy();
        return;
    }
    switch (event->key()) {
    case Qt::Key_Home:
        goTo(0);
        break;
    case Qt::Key_End:
        goTo(boxes.size() - 1);
        break;
    case Qt::Key_Right:
        goTo(current + 1);
        break;
    case Qt::Key_Left:
        goTo(current - 1);
        break;
    case Qt::Key_Space:
        verticalScrollBar()->triggerAction(QAbstractSlider::SliderPageStepAdd);
        break;
    default:
        QAbstractScrollArea::keyPressEvent(event);
    }
}
int Reader::renderWidth(int page, bool thumb) const {
    return thumb ? 160 : qMax(1, qRound(boxes[page].width() * viewport()->devicePixelRatioF()));
}
quint64 Reader::key(int page, bool thumb) const {
    return (quint64(page) << 32) | quint32(renderWidth(page, thumb));
}
bool Reader::hasImage(int page) const {
    return page >= 0 && page < boxes.size() && images.contains(key(page));
}
void Reader::drawPage(QPainter *p, int page, QRect bounds, bool thumb) {
    auto id = key(page, thumb);
    p->fillRect(bounds, Qt::white);
    if (auto bitmap = images.object(id)) {
        p->setRenderHint(QPainter::SmoothPixmapTransform);
        p->drawImage(bounds, *bitmap);
    } else {
        p->setPen(QColor("#748090"));
        p->drawText(bounds, Qt::AlignCenter,
                    unavailable.contains(id) ? "Ошибка страницы" : QString::number(page + 1));
        schedule();
    }
}
void Reader::paintEvent(QPaintEvent *) {
    QPainter p(viewport());
    p.fillRect(viewport()->rect(), QColor(darkMode() ? "#15191f" : "#e9edf2"));
    if (boxes.isEmpty())
        return;
    int y = verticalScrollBar()->value();
    p.translate(-horizontalScrollBar()->value(), -y);
    for (int i = pageAt(y); i < boxes.size() && boxes[i].top() < y + viewport()->height(); ++i) {
        auto bound = boxes.at(i);
        p.fillRect(bound.adjusted(-1, -1, 1, 2), QColor(darkMode() ? "#0e1015" : "#ced4dc"));
        drawPage(&p, i, bound);
        paintSelection(p, i);
        if (match >= 0 && matches[match].page == i) {
            auto hit = matches[match].points;
            QRectF rect(bound.x() + hit.x() * scale, bound.y() + hit.y() * scale, hit.width() * scale,
                        hit.height() * scale);
            p.fillRect(rect.adjusted(-2, -2, 2, 2), QColor(255, 176, 35, 135));
        }
    }
}

void Reader::schedule() {
    if (!rendering && !repaintLater.isActive())
        repaintLater.start(0);
}
void Reader::renderNext() {
    if (rendering || !pdf || boxes.isEmpty() || !isVisible())
        return;
    int first = pageAt(verticalScrollBar()->value());
    int last = pageAt(verticalScrollBar()->value() + viewport()->height());
    int target = -1;
    bool mini = false;
    auto missing = [&](int i, bool thumb) {
        auto id = key(i, thumb);
        return !images.contains(id) && !unavailable.contains(id);
    };
    for (int i = first; i <= last; ++i)
        if (missing(i, false)) {
            target = i;
            break;
        }
    if (target < 0) {
        for (int i = first; i <= last; ++i)
            if (!layers.contains(i)) {
                loadText(i);
                return;
            }
    }
    if (target < 0 && navigation->isVisible()) {
        int start = qMax(0, navigation->indexAt(QPoint(10, 1)).row());
        int end = qMin(boxes.size(), start + navigation->height() / 174 + 2);
        for (int i = start; i < end; ++i)
            if (missing(i, true)) {
                target = i;
                mini = true;
                break;
            }
    }
    if (target < 0 && last + 1 < boxes.size() && missing(last + 1, false))
        target = last + 1;
    if (target < 0)
        return;
    auto doc = pdf;
    auto id = key(target, mini);
    auto watcher = new QFutureWatcher<QImage>(this);
    rendering = true;
    connect(watcher, &QFutureWatcher<QImage>::finished, this, [=] {
        rendering = false;
        watcher->deleteLater();
        if (pdf == doc) {
            auto result = watcher->result();
            if (result.isNull())
                unavailable.insert(id);
            else
                images.insert(id, new QImage(result), int(result.sizeInBytes() / 1024) + 1);
            if (mini)
                navigation->viewport()->update();
            else
                viewport()->update();
        }
        schedule();
    });
    auto width = renderWidth(target, mini);
    watcher->setFuture(
        QtConcurrent::run(&renderThread, [doc, target, width] { return doc->render(target, width); }));
}

void Reader::selectMatch(int step) {
    if (matches.isEmpty()) {
        emit searchStatus("Нет совпадений");
        return;
    }
    match = (match + step + matches.size()) % matches.size();
    auto hit = matches[match];
    auto point = hit.points.center() * scale + boxes[hit.page].topLeft();
    horizontalScrollBar()->setValue(qRound(point.x()) - viewport()->width() / 2);
    verticalScrollBar()->setValue(qRound(point.y()) - viewport()->height() / 2);
    activate(hit.page);
    emit searchStatus(QString("%1 из %2").arg(match + 1).arg(matches.size()));
    viewport()->update();
}
void Reader::find(const QString &text, int direction) {
    if (!pdf)
        return;
    if (!text.isEmpty() && text == needle && !matches.isEmpty()) {
        selectMatch(direction);
        return;
    }
    needle = text;
    match = -1;
    matches.clear();
    if (searching)
        searching->store(false);
    viewport()->update();
    if (text.isEmpty()) {
        emit searchStatus({});
        return;
    }
    auto active = searching = std::make_shared<std::atomic_bool>(true);
    emit searchStatus("Поиск…");
    auto doc = pdf;
    auto watcher = new QFutureWatcher<QVector<Match>>(this);
    connect(watcher, &QFutureWatcher<QVector<Match>>::finished, this, [=] {
        watcher->deleteLater();
        if (!active->load())
            return;
        matches = watcher->result();
        selectMatch(1);
    });
    watcher->setFuture(QtConcurrent::run(&renderThread, [doc, text, active] {
        QVector<Match> found;
        for (int i = 0; active->load() && i < doc->sizes.size() && found.size() < 10000; ++i) {
            if (doc->djvu) {
                const auto layer = doc->layer(i);
                int start = 0;
                for (int at = layer.text.indexOf(text, 0, Qt::CaseInsensitive);
                     at >= 0 && found.size() < 10000;
                     at = layer.text.indexOf(text, at + text.size(), Qt::CaseInsensitive)) {
                    while (start < layer.glyphs.size() && layer.glyphs[start].offset < at)
                        ++start;
                    QRectF box;
                    for (int j = start; j < layer.glyphs.size() && layer.glyphs[j].offset < at + text.size();
                         ++j)
                        box = box.united(layer.glyphs[j].box);
                    if (!box.isEmpty())
                        found.append(Match{i, box});
                }
                continue;
            }
            std::unique_ptr<Poppler::Page> page(doc->document->page(i));
            if (!page)
                continue;
            for (auto rect : page->search(text, Poppler::Page::IgnoreCase)) {
                found.append(Match{i, rect});
                if (found.size() == 10000)
                    break;
            }
        }
        return found;
    }));
}

void Reader::copyPage() {
    if (!pdf)
        return;
    auto doc = pdf;
    int index = current;
    auto watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [=] {
        watcher->deleteLater();
        if (pdf != doc)
            return;
        putText(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run(&renderThread, [doc, index] {
        if (doc->djvu)
            return doc->layer(index).text;
        std::unique_ptr<Poppler::Page> page(doc->document->page(index));
        return page ? page->text(QRectF()) : QString();
    }));
}
} // namespace Red
