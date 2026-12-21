#pragma once
#include "engine.h"

// Existing list validations provide choices, not a local enforcement policy.
class ValidationLists {
    struct Reference {
        QPoint at;
        bool fixedRow = false, fixedColumn = false;
        QPoint resolve(QPoint delta) const;
    };
    struct Rule {
        QVector<QRect> targets;
        QString sheet;
        Array literals;
        Reference first, last;
        bool source(QPoint target, QRect &range) const;
    };
    QVector<Rule> rules;
    const Rule *match(QPoint target, QRect &range) const;

public:
    void read(const QByteArray &worksheet, const Package &zip, const QString &sheet);
    bool available(int row, int column) const;
    Array choices(Worker &worker, int row, int column) const;
};
