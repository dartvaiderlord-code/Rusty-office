#pragma once
#include "engine.h"
#include <QtGui>

// This is a view of SpreadsheetML. None of its result properties are written
// back as cell styles or sent to the clipboard.
class WorkbookColors {
    QVector<QColor> theme;

public:
    explicit WorkbookColors(const QByteArray &themeXml = {});
    QString resolve(const QXmlStreamAttributes &attributes) const;
    QColor slot(int index, double tint = 0.) const;
};

class ConditionalFormats {
    struct Area {
        QVector<QRect> ranges;
        bool aggregate = false, counts = false;
        QHash<QString, int> frequency;
        bool contains(QPoint p) const;
    };
    struct Threshold {
        QString type;
        double value;
    };
    struct Rule {
        QString type, op, text;
        Obj style;
        QVector<QJsonValue> operands;
        QVector<Threshold> thresholds;
        QVector<QColor> colors;
        QVector<double> limits;
        int area = 0, priority = 0;
        bool stop = false, hide = false, above = true, equal = false;
        int rank = 0;
        bool percent = false;
        double minLength = .1, maxLength = .9;
    };
    QVector<Area> areas;
    QVector<Rule> rules;
    bool summaries = false;
    bool readRule(QXmlStreamReader &xml, Rule &rule, const QVector<Obj> &styles, const WorkbookColors &colors);

public:
    using Lookup = std::function<QJsonValue(int, int)>;
    bool empty() const { return rules.isEmpty(); }
    bool needsSummary() const { return summaries; }
    void read(const QByteArray &worksheet, const QByteArray &styles, const WorkbookColors &colors);
    void summarize(const QByteArray &worksheet, Engine *engine, const QString &sheet);
    Obj evaluate(int row, int column, const QJsonValue &value, const Lookup &lookup) const;
    static QBrush bar(const Obj &style);
};
