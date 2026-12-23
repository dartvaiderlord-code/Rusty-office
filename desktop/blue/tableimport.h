#pragma once

#include "tableproperties.h"
#include <functional>

class WordStyles;

namespace blueTable {

// Read the visual grid separately from the editable rectangular table API.
// Merged cells and table styles have no one-to-one mapping to that API.
class Reader {
    using ReadDrawing = std::function<void(QXmlStreamReader &, int, Array &)>;
    const WordStyles &styles;
    ReadDrawing readDrawing;
    QHash<QString, Obj> named;
    QString normal;
    Obj properties(QXmlStreamReader &xml) const;
    Obj stylePart(QXmlStreamReader &xml, bool conditional = false) const;
    Obj resolve(QString id) const;

public:
    Reader(const Package &zip, const WordStyles &styles, ReadDrawing draw);
    Obj read(QXmlStreamReader &xml, const Array &rows, const Obj &style, const Obj &properties) const;
};

void insert(QTextCursor &cursor, const Obj &block, int sourceIndex);
} // namespace blueTable
