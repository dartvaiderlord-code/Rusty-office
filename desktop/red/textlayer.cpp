#include "textlayer.h"
#include <poppler-qt5.h>
#include <memory>

namespace Red {
TextLayer TextLayer::extract(Poppler::Document *doc, int index) {
    TextLayer layer;
    std::unique_ptr<Poppler::Page> page(doc->page(index));
    if (!page)
        return layer;
    const auto words = page->textList();
    QRectF previous;
    bool space = false;
    for (const auto word : words) {
        const auto bounds = word->boundingBox().normalized();
        const auto value = word->text();
        if (value.isEmpty() || bounds.isEmpty())
            continue;
        if (!previous.isEmpty()) {
            const double height = qMin(previous.height(), bounds.height());
            const double overlap =
                qMin(previous.bottom(), bounds.bottom()) - qMax(previous.top(), bounds.top());
            const double gap = bounds.left() - previous.right();
            if (overlap < height * 0.35)
                layer.text += '\n';
            else if (gap > height * 1.6)
                layer.text += '\t';
            else if (space || gap > height * 0.16)
                layer.text += ' ';
        }
        const int start = layer.text.size();
        layer.text += value;
        int glyph = 0;
        for (int i = 0; i < value.size(); ++glyph) {
            const int length =
                value[i].isHighSurrogate() && i + 1 < value.size() && value[i + 1].isLowSurrogate() ? 2 : 1;
            QRectF box = word->charBoundingBox(glyph).normalized();
            if (box.isEmpty()) {
                const auto advance = bounds.width() / value.size();
                box = {bounds.left() + i * advance, bounds.top(), advance * length, bounds.height()};
            }
            layer.glyphs.append({box, start + i, length, start, layer.text.size()});
            i += length;
        }
        previous = bounds;
        space = word->hasSpaceAfter();
    }
    qDeleteAll(words);
    return layer;
}

int TextLayer::nearest(QPointF p, bool requireHit) const {
    int best = -1;
    double distance = std::numeric_limits<double>::max();
    for (int i = 0; i < glyphs.size(); ++i) {
        auto r = glyphs[i].box;
        double dy = qMax(0., qAbs(r.center().y() - p.y()) - r.height() / 2);
        if (requireHit && dy > 2)
            continue;
        double dx = qMax(0., qAbs(r.center().x() - p.x()) - r.width() / 2);
        if (requireHit && dx > 4)
            continue;
        const double score = dy * dy * 16 + dx * dx;
        if (score < distance) {
            distance = score;
            best = i;
        }
        if (!distance)
            break;
    }
    return best;
}
int TextLayer::boundary(QPointF p) const {
    if (glyphs.isEmpty() || p.y() < glyphs.first().box.top() - 2)
        return 0;
    if (p.y() > glyphs.last().box.bottom() + 2)
        return text.size();
    const auto &c = glyphs[nearest(p, false)];
    return c.offset + (p.x() > c.box.center().x() ? c.length : 0);
}
} // namespace Red
