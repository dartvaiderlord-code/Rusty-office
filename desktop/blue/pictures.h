#pragma once
#include "document.h"
#include <QtWidgets>

namespace pictures {
struct Source {
    QImage pixels;
    QSize extent;
    QByteArray encoded;
    QString file;
    std::optional<Qt::Alignment> paragraphAlignment;
};

bool available(const QMimeData *data);
Source fromClipboard(const QMimeData *data);
Source fromSelection(const QTextCursor &cursor);
QMimeData *copy(const QTextCursor &cursor);
QSize fit(QSize size, QSize bounds);
std::optional<Source> edit(QWidget *parent, Source source, QSize bounds);
} // namespace pictures
