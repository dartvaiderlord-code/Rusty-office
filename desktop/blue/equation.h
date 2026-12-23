#pragma once
#include "engine.h"
#include <QtWidgets>

namespace equations {
constexpr int ObjectType = QTextFormat::UserObject + 71;
constexpr int Source = QTextFormat::UserProperty + 71;
constexpr int MathML = Source + 1;
constexpr int Limited = Source + 2;
bool isEquation(const QTextFormat &fmt);
void insert(QTextCursor &cursor, const Obj &expression);
QTextCursor nearby(QTextCursor cursor);
Obj edit(QWidget *parent, Worker &worker, const QString &source, bool limited = false);

class Renderer : public QObject, public QTextObjectInterface {
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)
    QCache<QString, QPainterPath> shapes{100000};
    QPainterPath shape(const QTextFormat &format);

public:
    explicit Renderer(QTextDocument *document);
    QSizeF intrinsicSize(QTextDocument *, int, const QTextFormat &format) override;
    void drawObject(QPainter *painter, const QRectF &rect, QTextDocument *, int,
                    const QTextFormat &format) override;
};
} // namespace equations
