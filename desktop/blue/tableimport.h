#pragma once

#include "tableproperties.h"

class WordStyles;

namespace blueTable {

// Read the visual grid separately from the editable rectangular table API.
// Merged cells and table styles have no one-to-one mapping to that API.
class Reader {
    const WordStyles &styles;
    QHash<QString, Obj> named;
    QString normal;
    Obj properties(QXmlStreamReader &xml) const;
    Obj stylePart(QXmlStreamReader &xml, bool conditional = false) const;
    Obj resolve(QString id) const;

public:
    Reader(const Package &zip, const WordStyles &styles);
    Obj read(QXmlStreamReader &xml, const Array &rows, const Obj &style, const Obj &properties) const;
};

void insert(QTextCursor &cursor, const Obj &block, int sourceIndex);
} // namespace blueTable
