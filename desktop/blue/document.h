#pragma once
#include "engine.h"
#include <QtGui>

struct WordData {
    Obj info;
    Array blocks;
    QByteArray hash;
};

WordData readWord(Engine &engine, const QString &path);
void displayWord(QTextDocument *document, const WordData &data);
Array wordEdits(QTextDocument *document, const Obj &metadata);
QTextTableFormat tableStyle();

Obj documentPage(QTextDocument *document);
void setDocumentPage(QTextDocument *document, const Obj &setup);

Obj fontInfo(QTextCharFormat fmt);
QTextCharFormat character(Obj run);
