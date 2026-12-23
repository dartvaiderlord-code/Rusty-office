#include "charts.h"
#include "sheet.h"
#include <cmath>

namespace SheetCharts {
int Chart::count() const {
    int length = 0;
    for (const auto &s : series)
        length = qMax(length, qMax(s.xValues.size(), s.values.size()));
    return length;
}
QString Chart::label(int index) const {
    for (const auto &s : series)
        if (!s.labels.value(index).isEmpty())
            return s.labels[index];
    return QString::number(index + 1);
}

namespace {
// Follow only internal relationships actually used in the active sheet.
// Targets stay inside the zip archive. Never resolve external references.
QStringList parts(const Package &zip, QString path, QString kind, int limit) {
    auto root = path.left(path.lastIndexOf('/') + 1);
    auto filename = path.mid(root.size());
    QXmlStreamReader rels(zip.part(root + "_rels/" + filename + ".rels", 2 << 20));
    QHash<QString, QString> targets;
    while (!rels.atEnd()) {
        rels.readNext();
        if (!rels.isStartElement() || rels.name() != "Relationship")
            continue;
        auto a = rels.attributes();
        if (a.value("TargetMode") == "External" || !a.value("Type").toString().endsWith("/" + kind))
            continue;
        QString target = a.value("Target").toString();
        if (target.contains(':') || target.contains('\\'))
            continue;
        target = QDir::cleanPath(target.startsWith('/') ? target.mid(1) : root + target);
        if (target.startsWith("xl/"))
            targets.insert(a.value("Id").toString(), target);
    }
    QStringList result;
    if (targets.isEmpty() || rels.hasError())
        return result;
    QXmlStreamReader body(zip.part(path, kind == "drawing" ? 128 << 20 : 8 << 20));
    while (!body.atEnd()) {
        body.readNext();
        if (!body.isStartElement() || body.name() != kind)
            continue;
        for (auto attr : body.attributes()) {
            if (attr.name() != "id")
                continue;
            auto part = targets.value(attr.value().toString());
            if (!part.isEmpty() && !result.contains(part)) {
                if (result.size() >= limit)
                    throw QString("Слишком много диаграмм на листе.");
                result.append(part);
            }
        }
    }
    return result;
}

constexpr int maxPoints = 8192;
struct Source {
    QString formula;
    QVector<QString> entries;
};

// Reads c:strLit, c:numLit, cached points in c:*Ref, a rich chart title,
// or the direct c:v in a series name. Sparse indexes keep their gaps.
Source source(QXmlStreamReader &xml) {
    Source out;
    int depth = 1, index = 0;
    while (depth && !xml.atEnd()) {
        xml.readNext();
        if (xml.isEndElement())
            --depth;
        if (!xml.isStartElement())
            continue;
        auto name = xml.name().toString();
        if (name == "f") {
            out.formula = xml.readElementText().trimmed();
        } else if (name == "t" || name == "v") {
            auto text = xml.readElementText();
            if (index >= 0 && index < maxPoints) {
                if (out.entries.size() <= index)
                    out.entries.resize(index + 1);
                out.entries[index].append(text.left(qMax(0, 256 - out.entries[index].size())));
            }
        } else {
            ++depth;
            if (name == "pt") {
                bool ok = false;
                index = xml.attributes().value("idx").toInt(&ok);
                if (!ok || index < 0 || index >= maxPoints)
                    throw QString("Превышен допустимый индекс точки.");
            } else if (name == "ptCount") {
                auto count = xml.attributes().value("val").toUInt();
                if (count > maxPoints)
                    throw QString("В ряду больше 8192 точек.");
                if (count > unsigned(out.entries.size()))
                    out.entries.resize(int(count));
            }
        }
    }
    return out;
}

struct Reader {
    Engine &engine;
    QString sheet;
    WorkbookColors palette;
    int remaining = 100000, storage = 200000;

    bool refresh(Source &data) {
        static const QRegularExpression ref(
            R"(^=?(?:(?:'((?:[^']|'')+)'|([^'!\s\[\]:]+))!)?(\$?[A-Za-z]{1,3}\$?[1-9][0-9]{0,6})(?::(\$?[A-Za-z]{1,3}\$?[1-9][0-9]{0,6}))?$)");
        auto m = ref.match(data.formula);
        if (!m.hasMatch())
            return false;
        QString name = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1).replace("''", "'");
        if (name.isEmpty())
            name = sheet;
        if (name.contains('[') || name.contains(']'))
            return false;
        auto a = position(m.captured(3)), b = m.captured(4).isEmpty() ? a : position(m.captured(4));
        auto area = QRect(a, b);
        bool vertical = area.width() == 1;
        if (!area.isValid() || a.x() < 0 || (!vertical && area.height() != 1))
            return false;
        int length = vertical ? area.height() : area.width();
        if (length > maxPoints || length > remaining)
            return false;
        remaining -= length;
        QVector<QString> values;
        for (int i = 0; i < length; i += 128) {
            int n = qMin(128, length - i);
            auto first = address(a.y() + (vertical ? i : 0), a.x() + (vertical ? 0 : i));
            auto rows = engine.request({{"op", "range"}, {"sheet", name}, {"at", first},
                                        {"rows", vertical ? n : 1}, {"columns", vertical ? 1 : n}}).toArray();
            for (auto row : rows)
                for (auto cell : row.toArray()) {
                    auto fields = cell.toObject();
                    auto v = fields.value("value");
                    if (fields.value("formula").isString() && v.isNull())
                        return false;
                    values.append(v.isDouble() ? QString::number(v.toDouble(), 'g', 17) : v.toString().left(256));
                }
        }
        if (values.size() != length)
            return false;
        data.entries = std::move(values);
        return true;
    }

    QVector<QString> values(QXmlStreamReader &xml, Chart &chart) {
        auto data = source(xml);
        if (!data.formula.isEmpty()) {
            try {
                if (!refresh(data))
                    chart.cached = true;
            } catch (const QString &) {
                chart.cached = true;
            }
        }
        storage -= data.entries.size();
        if (storage < 0)
            throw QString("Слишком много данных диаграмм для отображения.");
        return data.entries;
    }

    QColor brush(QXmlStreamReader &xml) const {
        const auto value = xml.attributes().value("val").toString();
        if (xml.name() == "srgbClr" && value.size() == 6)
            return QColor("#" + value);
        if (xml.name() == "schemeClr" && value.startsWith("accent")) {
            int accent = value.mid(6).toInt();
            if (accent >= 1 && accent <= 6)
                return palette.slot(accent + 3);
        }
        return {};
    }

    void shape(QXmlStreamReader &xml, Series &series, bool marker) const {
        // Excel often saves lineMarker but explicitly disables the series
        // stroke. A noFill on a marker outline must not disable the series.
        int depth = 1, line = 0;
        auto &color = marker ? series.markerColor : series.color;
        while (depth && !xml.atEnd()) {
            xml.readNext();
            if (xml.isEndElement()) {
                if (line == depth)
                    line = 0;
                --depth;
            } else if (xml.isStartElement()) {
                ++depth;
                if (xml.name() == "ln") {
                    line = depth;
                    const double width = xml.attributes().value("w").toDouble();
                    if (!marker && width > 0)
                        series.lineWidth = qBound(.5, width / 9525., 12.);
                } else if (line && !marker && xml.name() == "noFill")
                    series.connected = false;
                else if (!color.isValid())
                    color = brush(xml);
            }
        }
    }

    void marker(QXmlStreamReader &xml, Series &series) const {
        while (xml.readNextStartElement()) {
            const auto v = xml.attributes().value("val");
            if (xml.name() == "symbol")
                series.marker = v.toString().left(20);
            else if (xml.name() == "size")
                series.markerSize = qBound(2., v.toDouble() * 96. / 72., 96.);
            else if (xml.name() == "spPr") {
                shape(xml, series, true);
                continue;
            }
            xml.skipCurrentElement();
        }
    }

    Series series(QXmlStreamReader &xml, Chart &chart, const QString &scatterStyle) {
        Series s;
        const bool scatter = chart.type == Chart::Scatter;
        bool smooth = false;
        if (scatter) {
            smooth = scatterStyle.startsWith("smooth");
            s.connected = smooth || scatterStyle.startsWith("line");
            s.marker = scatterStyle.endsWith("marker", Qt::CaseInsensitive) ? "circle" : "none";
        }
        while (xml.readNextStartElement()) {
            if (xml.name() == "tx")
                s.name = values(xml, chart).value(0);
            else if (xml.name() == "cat")
                s.labels = values(xml, chart).toList();
            else if (xml.name() == "val" || (scatter && (xml.name() == "xVal" || xml.name() == "yVal"))) {
                auto &numbers = xml.name() == "xVal" ? s.xValues : s.values;
                for (const auto &text : values(xml, chart)) {
                    bool ok = false;
                    auto n = text.toDouble(&ok);
                    numbers.append(ok && std::isfinite(n) ? n : qQNaN());
                }
            } else if (xml.name() == "spPr")
                shape(xml, s, false);
            else if (scatter && xml.name() == "marker")
                marker(xml, s);
            else if (scatter && xml.name() == "smooth") {
                const auto v = xml.attributes().value("val");
                smooth = v != "0" && v != "false";
                xml.skipCurrentElement();
            } else
                xml.skipCurrentElement();
        }
        if (s.name.isEmpty())
            s.name = QString("Ряд %1").arg(chart.series.size() + 1);
        chart.straightApproximation |= s.connected && smooth;
        return s;
    }

    void axis(QXmlStreamReader &xml, Chart &chart, bool valueAxis, bool first) {
        QString side, title;
        Axis axis;
        const bool scatter = chart.type == Chart::Scatter;
        while (xml.readNextStartElement()) {
            const auto v = xml.attributes().value("val");
            if (xml.name() == "title") {
                title = values(xml, chart).value(0);
                continue;
            }
            if (xml.name() == "axPos")
                side = v.toString();
            else if (scatter && xml.name() == "majorUnit")
                axis.major = v.toDouble();
            else if (scatter && xml.name() == "scaling") {
                while (xml.readNextStartElement()) {
                    const auto value = xml.attributes().value("val");
                    bool ok = false;
                    const auto n = value.toDouble(&ok);
                    if (xml.name() == "orientation")
                        axis.reverse = value == "maxMin";
                    else if (xml.name() == "logBase")
                        chart.problem = "Логарифмические шкалы пока не поддерживаются.";
                    else if (ok && std::isfinite(n)) {
                        if (xml.name() == "min")
                            axis.minimum = n;
                        if (xml.name() == "max")
                            axis.maximum = n;
                    }
                    xml.skipCurrentElement();
                }
                continue;
            }
            xml.skipCurrentElement();
        }
        const bool x = scatter ? (side == "b" || side == "t" || (side.isEmpty() && first)) : !valueAxis;
        (x ? chart.categoriesTitle : chart.valuesTitle) = title;
        (x ? chart.xAxis : chart.yAxis) = axis;
    }

    Chart parse(const QByteArray &bytes) {
        Chart chart;
        bool stacking = false;
        int plots = 0, axes = 0;
        QString scatterStyle = "marker";
        QXmlStreamReader xml(bytes);
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement())
                continue;
            const auto tag = xml.name().toString();
            if (tag.endsWith("Chart")) {
                ++plots;
                if (tag == "barChart")
                    chart.type = Chart::Column;
                else if (tag == "lineChart")
                    chart.type = Chart::Line;
                else if (tag == "scatterChart")
                    chart.type = Chart::Scatter;
                else if (tag == "pieChart")
                    chart.type = Chart::Pie;
                else
                    xml.skipCurrentElement();
            } else if (tag == "scatterStyle")
                scatterStyle = xml.attributes().value("val").toString();
            else if (tag == "barDir" && xml.attributes().value("val") == "bar")
                chart.type = Chart::Bar;
            else if (tag == "grouping" && xml.attributes().value("val").toString().contains("stacked", Qt::CaseInsensitive))
                stacking = true;
            else if (tag == "title")
                chart.title = values(xml, chart).value(0);
            else if (tag == "catAx" || tag == "dateAx" || tag == "valAx")
                axis(xml, chart, tag == "valAx", axes++ == 0);
            else if (tag == "ser") {
                if (chart.series.size() >= 24)
                    throw QString("В диаграмме больше 24 рядов.");
                chart.series.append(series(xml, chart, scatterStyle));
            } else if (tag == "extLst")
                xml.skipCurrentElement();
        }
        if (xml.hasError())
            throw QString("Не удалось прочитать XML диаграммы.");
        if (plots != 1 || stacking || chart.type == Chart::Unsupported || axes > 2 ||
            (chart.type == Chart::Pie && chart.series.size() > 1))
            chart.problem = "Этот вид диаграммы пока не поддерживается.";
        else if (!chart.count())
            chart.problem = "Нет доступных данных для диаграммы.";
        else if (chart.type == Chart::Scatter) {
            bool valid = false;
            for (const auto &s : chart.series)
                for (int i = 0; i < qMin(s.values.size(), s.xValues.size()); ++i)
                    valid |= std::isfinite(s.xValues[i]) && std::isfinite(s.values[i]);
            if (!valid)
                chart.problem = "Нет числовых пар X и Y для диаграммы.";
        }
        return chart;
    }
};
} // namespace

QVector<Chart> read(Engine &engine, const QString &sheet) {
    Package zip(engine.output("original"));
    auto path = worksheetPath(zip, sheet);
    QVector<Chart> result;
    QByteArray theme;
    try {
        theme = zip.part("xl/theme/theme1.xml", 2 << 20);
    } catch (const QString &) {
        // Theme is optional.
    }
    Reader reader{engine, sheet, WorkbookColors(theme)};
    int remaining = 24 << 20;
    for (auto drawing : parts(zip, path, "drawing", 4)) {
        for (auto file : parts(zip, drawing, "chart", 32)) {
            if (result.size() >= 32)
                throw QString("На листе больше 32 диаграмм.");
            Chart chart;
            try {
                auto bytes = zip.part(file, qMin(remaining, 4 << 20));
                remaining -= bytes.size();
                chart = reader.parse(bytes);
            } catch (const QString &error) {
                chart.problem = error;
            }
            if (chart.title.isEmpty())
                chart.title = chart.type == Chart::Scatter ? QString("Точечная диаграмма %1").arg(result.size() + 1)
                                                          : QString("Диаграмма %1").arg(result.size() + 1);
            result.append(std::move(chart));
        }
    }
    return result;
}
} // namespace SheetCharts
