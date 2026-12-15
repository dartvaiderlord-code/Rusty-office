#pragma once
#include <QtCore>

namespace Poppler {
class Document;
}
namespace Red {
// Text positions use UTF-16 offsets in reading order. Rectangles stay in PDF points.
struct TextLayer {
    struct Glyph {
        QRectF box;
        int offset, length, wordStart, wordEnd;
    };
    QVector<Glyph> glyphs;
    QString text;
    static TextLayer extract(Poppler::Document *doc, int index);
    int nearest(QPointF p, bool requireHit) const;
    int boundary(QPointF p) const;
};
struct TextPosition {
    int page = -1;
    int offset = 0;
    bool operator<(const TextPosition &other) const {
        return page < other.page || (page == other.page && offset < other.offset);
    }
};
} // namespace Red
