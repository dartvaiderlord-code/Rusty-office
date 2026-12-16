#include "reader.h"
#include <QtConcurrent>

namespace Red {
void Reader::loadText(int page) {
    auto doc = pdf;
    auto watcher = new QFutureWatcher<TextLayer>(this);
    rendering = true;
    connect(watcher, &QFutureWatcher<TextLayer>::finished, this, [=] {
        rendering = false;
        watcher->deleteLater();
        if (pdf == doc) {
            auto layer = new TextLayer(watcher->result());
            int cost = 1 + (layer->glyphs.size() * sizeof(TextLayer::Glyph) + layer->text.size() * 2) / 1024;
            layers.insert(page, layer, qMin(cost, layers.maxCost()));
            if (selecting)
                extendSelection(pointer);
            viewport()->update();
        }
        schedule();
    });
    watcher->setFuture(QtConcurrent::run(&renderThread, [doc, page] { return doc->layer(page); }));
}

TextPosition Reader::position(QPoint point, bool requireHit) const {
    point += QPoint(horizontalScrollBar()->value(), verticalScrollBar()->value());
    const int page = pageAt(point.y());
    if (page < 0)
        return {};
    const auto *layer = layers.object(page);
    if (!layer)
        return {};
    const auto location = QPointF(point - boxes[page].topLeft()) / scale;
    if (requireHit && layer->nearest(location, true) < 0)
        return {};
    return {page, layer->boundary(location)};
}

bool Reader::hasSelection() const {
    return (hasOcrArea() && !ocr.drawing) ||
           (anchor.page >= 0 && focus.page >= 0 && (anchor < focus || focus < anchor));
}
void Reader::clearSelection() {
    resetOcr();
    autoScroll.stop();
    selecting = false;
    anchor = focus = {};
    viewport()->update();
}
void Reader::selectAll() {
    if (!pdf)
        return;
    clearSelection();
    anchor = {0, 0};
    focus = {boxes.size() - 1, INT_MAX};
    viewport()->update();
}

void Reader::paintSelection(QPainter &p, int page) {
    if (hasOcrArea()) {
        if (page == ocr.page && !ocr.area.isEmpty()) {
            p.save();
            p.translate(boxes[page].topLeft());
            p.scale(scale, scale);
            p.setPen(QPen(QColor("#2567b0"), 0));
            p.setBrush(QColor(54, 137, 239, 52));
            p.drawRect(ocr.area);
            p.restore();
        }
        return;
    }
    if (!hasSelection())
        return;
    const auto first = qMin(anchor, focus), last = qMax(anchor, focus);
    if (page < first.page || page > last.page)
        return;
    const auto *layer = layers.object(page);
    if (!layer)
        return;
    p.save();
    p.translate(boxes[page].topLeft());
    p.scale(scale, scale);
    QPainterPath selection;
    selection.setFillRule(Qt::WindingFill);
    QRectF run;
    for (const auto &glyph : layer->glyphs) {
        if (page == first.page && glyph.offset < first.offset)
            continue;
        if (page == last.page && glyph.offset >= last.offset)
            break;
        const auto box = glyph.box;
        if (!run.isEmpty() && qAbs(run.center().y() - box.center().y()) < box.height() * 0.3 &&
            box.left() - run.right() < box.height() && box.right() >= run.left())
            run = run.united(box);
        else {
            if (!run.isEmpty())
                selection.addRect(run);
            run = box;
        }
    }
    if (!run.isEmpty())
        selection.addRect(run);
    p.fillPath(selection, QColor(54, 137, 239, 90));
    p.restore();
}

void Reader::putText(const QString &text) {
    if (text.isEmpty()) {
        emit feedback("Нет текста для копирования");
        return;
    }
    auto clipboard = QApplication::clipboard();
    clipboard->setText(text);
    if (clipboard->text() == text)
        emit copied();
    else
        emit feedback("Не удалось скопировать текст");
}

void Reader::copy() {
    if (hasOcrArea()) {
        copyOcr();
        return;
    }
    if (!hasSelection()) {
        copyPage();
        return;
    }
    const auto first = qMin(anchor, focus), last = qMax(anchor, focus);
    auto doc = pdf;
    auto watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [=] {
        watcher->deleteLater();
        if (pdf != doc)
            return;
        auto text = watcher->result();
        if (text.isNull())
            emit feedback("Выделено слишком много текста");
        else
            putText(text);
    });
    // For a large range keep only the extracted strings, never every page's geometry.
    QHash<int, QString> cached;
    for (int page : layers.keys())
        if (page >= first.page && page <= last.page)
            cached.insert(page, layers.object(page)->text);
    watcher->setFuture(QtConcurrent::run(&renderThread, [doc, first, last, cached] {
        QString output = "";
        for (int page = first.page; page <= last.page; ++page) {
            const auto text = cached.contains(page) ? cached.value(page) : doc->layer(page).text;
            int start = page == first.page ? first.offset : 0;
            int end = page == last.page ? qMin(last.offset, text.size()) : text.size();
            if (end <= start)
                continue;
            if (!output.isEmpty())
                output += '\n';
            output += text.mid(start, end - start);
            if (output.size() > 32 * 1024 * 1024)
                return QString();
        }
        return output;
    }));
}

void Reader::extendSelection(QPoint point) {
    pointer = point;
    const auto pos = position(point);
    if (pos.page >= 0)
        focus = pos;
    if (!viewport()->rect().contains(point))
        autoScroll.start();
    else
        autoScroll.stop();
    viewport()->update();
}
void Reader::mousePressEvent(QMouseEvent *e) {
    if (e->button() == Qt::RightButton && hasSelection()) {
        copy();
        e->accept();
        return;
    }
    if (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton)
        return;
    setFocus();
    if (e->button() == Qt::LeftButton) {
        const auto pos = position(e->pos(), true);
        if (pos.page >= 0) {
            resetOcr();
            if (anchor.page < 0 || !(e->modifiers() & Qt::ShiftModifier))
                anchor = pos;
            focus = pos;
            pointer = e->pos();
            selecting = true;
            viewport()->setCursor(Qt::IBeamCursor);
            viewport()->update();
            return;
        }
        clearSelection();
        int page = ocrPageAt(e->pos());
        if (page >= 0) {
            ocr.page = page;
            ocr.drawing = true;
            const QPoint offset(horizontalScrollBar()->value(), verticalScrollBar()->value());
            ocr.start = QPointF(e->pos() + offset - boxes[page].topLeft()) / scale;
            viewport()->setCursor(Qt::CrossCursor);
            return;
        }
    }
    origin = e->pos();
    scroll = {horizontalScrollBar()->value(), verticalScrollBar()->value()};
    moving = true;
    viewport()->setCursor(Qt::ClosedHandCursor);
}
void Reader::mouseDoubleClickEvent(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton)
        return;
    const auto pos = position(e->pos(), true);
    if (pos.page < 0)
        return;
    auto point = e->pos() + QPoint(horizontalScrollBar()->value(), verticalScrollBar()->value());
    auto layer = layers.object(pos.page);
    const int i = layer->nearest(QPointF(point - boxes[pos.page].topLeft()) / scale, true);
    if (i < 0)
        return;
    const auto &glyph = layer->glyphs[i];
    clearSelection();
    anchor = {pos.page, glyph.wordStart};
    focus = {pos.page, glyph.wordEnd};
    viewport()->update();
}
void Reader::mouseMoveEvent(QMouseEvent *e) {
    if (ocr.drawing)
        extendOcr(e->pos());
    else if (selecting)
        extendSelection(e->pos());
    else if (moving) {
        auto to = scroll + origin - e->pos();
        horizontalScrollBar()->setValue(to.x());
        verticalScrollBar()->setValue(to.y());
    } else
        viewport()->setCursor(cursorAt(e->pos()));
}
void Reader::mouseReleaseEvent(QMouseEvent *e) {
    if (ocr.drawing && e->button() == Qt::LeftButton) {
        extendOcr(e->pos());
        ocr.drawing = false;
        if (ocr.area.isEmpty())
            clearSelection();
        else
            recognize();
    }
    if (selecting)
        extendSelection(e->pos());
    selecting = moving = false;
    autoScroll.stop();
    viewport()->setCursor(cursorAt(e->pos()));
}
} // namespace Red
