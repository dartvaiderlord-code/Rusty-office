#pragma once
#include "engine.h"
#include <QtGui>
#include <optional>

namespace paragraph {
enum Property {
    Source = QTextFormat::UserProperty + 2,
    Style,
    KeepNext,
    KeepTogether,
    WidowControl
};
int level(const QString &style);
} // namespace paragraph

// Qt creates empty paragraphs around tables. Track OOXML indices separately,
// never infer them from the document's block numbers or the visible text.
struct WordSnapshot {
    struct Block {
        int index = -1;
        int format = -1;
        int defaultFont = -1;
        int list = -1;
        int columns = 0;
        QStringList pieces;
        QVector<int> formats;
    };
    Obj setup;
    QVector<Block> blocks;
    explicit WordSnapshot(QTextDocument *document);
    std::optional<Array> changes(const WordSnapshot &next) const;
};

struct WordData {
    Obj info;
    Array blocks;
    QByteArray hash;
    QVector<QImage> images;
};

WordData readWord(Engine &engine, const QString &path);
void displayWord(QTextDocument *document, const WordData &data);
Array wordEdits(QTextDocument *document, const Obj &metadata);
QTextTableFormat tableStyle();

Obj documentPage(QTextDocument *document);
void setDocumentPage(QTextDocument *document, const Obj &setup);

Obj fontInfo(QTextCharFormat fmt);
QTextCharFormat character(Obj run);
