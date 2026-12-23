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
    WidowControl,
    LinkId,
    Comment,
    ComplexProjection
};
int level(const QString &style);
} // namespace paragraph

// Offsets are local to the QTextBlock and in UTF-16 until sent to Rust.
struct WordLink {
    int start = 0, end = 0;
    QString url, id;
};
using WordLinks = QMap<int, WordLink>;
QString wordLinkUrl(const QString &input);
WordLinks wordLinks(const QTextBlock &block);
bool patchLinks(const WordLinks &before, const WordLinks &after, int paragraph,
                const QString &text, Array &edits);

// Each run in an annotated range carries the same JSON record. This keeps
// the label, author and text in the native character-format undo history.
using WordComments = QMap<int, Obj>;
WordComments wordComments(const QTextBlock &block);
bool patchComments(const WordComments &before, const WordComments &after, int paragraph,
                   const QString &oldText, const QString &text, Array &edits);

// Qt creates empty paragraphs around tables. Track OOXML indices separately,
// never infer them from the document's block numbers or the visible text.
struct WordSnapshot {
    struct Block {
        int index = -1;
        int row = -1, column = -1;
        int table = -1, list = -1;
        QTextCharFormat cell;
        bool multiple = false;
        QTextBlockFormat paragraph;
        QTextCharFormat defaultFont;
        QStringList pieces;
        QVector<QTextCharFormat> formats;
        WordLinks links;
        WordComments comments;
    };
    Obj setup;
    QVector<Block> blocks;
    QVector<QTextTableFormat> tables;
    QVector<QSize> grids;
    explicit WordSnapshot(QTextDocument *document);
    std::optional<Array> changes(const WordSnapshot &next) const;
};

struct WordData {
    Obj info;
    Array blocks;
    QByteArray hash;
    QVector<QImage> images;
};

WordData readWord(Engine &engine, const QString &path, bool asTemplate = false);
void displayWord(QTextDocument *document, const WordData &data);
struct WordDraft {
    struct Picture {
        int paragraph, run;
        QSize extent;
        QImage image;
        int position = -1;
    };
    Array edits, cellFormats, links, comments;
    void formatCell(const QTextBlock &block, int table, int row, int column);
    QVector<Picture> pictures;
    Array encodedPictures() const;
};
WordDraft wordEdits(QTextDocument *document, const Obj &metadata);
QTextImageFormat wordPicture(const Obj &placement);
QImage loadPictureFile(const QString &path);
QImage loadPictureBytes(QByteArray bytes);
QTextTableFormat tableStyle();

Obj documentPage(QTextDocument *document);
void setDocumentPage(QTextDocument *document, const Obj &setup);

const QMap<QString, QColor> &wordHighlights();
Obj fontInfo(QTextCharFormat fmt);
QTextCharFormat character(Obj run);
