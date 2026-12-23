#pragma once
#include "formula_catalog.h"
#include <QtWidgets>

namespace Functions {
struct Point {
    QString token;
    int start = 0, end = 0;
    const Spec *call = nullptr;
    int argument = 0;
    bool literal = false, localized = false;
};
Point context(const QString &text, int caret);
QStringList arguments(const QString &text, bool *ok);
void anchor(QLineEdit *input);

class Assist : public QFrame {
    QLineEdit *edit;
    QTreeWidget *choices = new QTreeWidget;
    QLabel *tip = new QLabel;
    QVector<const Spec *> matches;
    Point point;
    bool russian = false;
    bool applying = false;
    void updateTip();
    void complete();
    bool eventFilter(QObject *watched, QEvent *event) override;
public:
    Assist(QWidget *owner, QLineEdit *input);
    void refresh(bool force = false);
};
}
