#include "sheet.h"
#include <algorithm>
#include <cmath>

WorkbookColors::WorkbookColors(const QByteArray &themeXml) {
    // Excel's indices start with light 1, dark 1, light 2, dark 2.
    static const QStringList slotsByIndex{"lt1", "dk1", "lt2", "dk2", "accent1", "accent2",
                                          "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};
    theme.resize(slotsByIndex.size());
    QXmlStreamReader xml(themeXml);
    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement() || xml.name() != "clrScheme")
            continue;
        while (xml.readNextStartElement()) {
            int index = slotsByIndex.indexOf(xml.name().toString());
            while (xml.readNextStartElement()) {
                auto attr = xml.attributes();
                auto rgb = attr.value(xml.name() == "sysClr" ? "lastClr" : "val");
                if (index >= 0 && rgb.size() == 6)
                    theme[index] = QColor("#" + rgb.toString());
                xml.skipCurrentElement();
            }
        }
        break;
    }
}

QColor WorkbookColors::slot(int index, double tint) const {
    // Default Office scheme when a producer omitted an optional theme part.
    static const unsigned fallback[] = {0xffffff,0x000000,0xeeece1,0x1f497d,0x4f81bd,0xc0504d,
                                        0x9bbb59,0x8064a2,0x4bacc6,0xf79646,0x0000ff,0x800080};
    QColor color = theme.value(index);
    if (!color.isValid() && index >= 0 && index < 12)
        color = QColor::fromRgb(fallback[index]);
    if (tint && color.isValid()) {
        auto light = color.lightnessF();
        color.setHslF(color.hslHueF(), color.hslSaturationF(),
                      tint < 0 ? light * (1 + tint) : light + (1 - light) * tint);
    }
    return color;
}

QString WorkbookColors::resolve(const QXmlStreamAttributes &attrs) const {
    // Default indexed Colors table in SpreadsheetML, without system colors.
    static const unsigned palette[] = {
        0x000000,0xffffff,0xff0000,0x00ff00,0x0000ff,0xffff00,0xff00ff,0x00ffff,
        0x000000,0xffffff,0xff0000,0x00ff00,0x0000ff,0xffff00,0xff00ff,0x00ffff,
        0x800000,0x008000,0x000080,0x808000,0x800080,0x008080,0xc0c0c0,0x808080,
        0x9999ff,0x993366,0xffffcc,0xccffff,0x660066,0xff8080,0x0066cc,0xccccff,
        0x000080,0xff00ff,0xffff00,0x00ffff,0x800080,0x800000,0x008080,0x0000ff,
        0x00ccff,0xccffff,0xccffcc,0xffff99,0x99ccff,0xff99cc,0xcc99ff,0xffcc99,
        0x3366ff,0x33cccc,0x99cc00,0xffcc00,0xff9900,0xff6600,0x666699,0x969696,
        0x003366,0x339966,0x003300,0x333300,0x993300,0x993366,0x333399,0x333333};
    QColor color;
    bool ok = false;
    auto rgb = attrs.value("rgb");
    if (rgb.size() == 6 || rgb.size() == 8)
        color = QColor("#" + rgb.right(6).toString());
    else if (attrs.hasAttribute("theme")) {
        int index = attrs.value("theme").toInt(&ok);
        if (ok)
            color = slot(index);
    } else {
        int index = attrs.value("indexed").toInt(&ok);
        if (ok && index >= 0 && index < 64)
            color = QColor::fromRgb(palette[index]);
    }
    if (!color.isValid())
        return {};
    auto tint = attrs.value("tint").toDouble(&ok);
    if (ok && std::isfinite(tint) && tint >= -1 && tint <= 1 && tint != 0) {
        auto light = color.lightnessF();
        color.setHslF(color.hslHueF(), color.hslSaturationF(),
                      tint < 0 ? light * (1 + tint) : light + (1 - light) * tint);
    }
    return color.name().mid(1).toUpper();
}

namespace {
bool enabled(const QStringRef &v) { return v != "0" && v != "false" && v != "off"; }

} // namespace

QVector<Obj> differentialStyles(const QByteArray &styles, const WorkbookColors &colors,
                                QVector<Borders::Cell> *edges) {
    QVector<Obj> result;
    QXmlStreamReader xml(styles);
    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement() || xml.name() != "dxfs")
            continue;
        while (xml.readNextStartElement() && result.size() < 4096) {
            if (xml.name() != "dxf") {
                xml.skipCurrentElement();
                continue;
            }
            Obj dxf;
            Borders::Cell lines{};
            while (xml.readNextStartElement()) {
                if (xml.name() == "font") {
                    while (xml.readNextStartElement()) {
                        auto a = xml.attributes();
                        auto v = a.value("val");
                        if (xml.name() == "b")
                            dxf["bold"] = enabled(v);
                        if (xml.name() == "i")
                            dxf["italic"] = enabled(v);
                        if (xml.name() == "u")
                            dxf["underline"] = v != "none" && enabled(v);
                        if (xml.name() == "strike")
                            dxf["strike"] = enabled(v);
                        if (xml.name() == "name" && !v.isEmpty())
                            dxf["family"] = v.toString();
                        if (xml.name() == "sz" && v.toDouble() > 0)
                            dxf["points"] = v.toDouble();
                        if (xml.name() == "color") {
                            auto color = colors.resolve(a);
                            if (!color.isEmpty())
                                dxf["color"] = color;
                        }
                        xml.skipCurrentElement();
                    }
                } else if (edges && xml.name() == "border") {
                    lines = Borders::read(xml, colors);
                } else if (xml.name() == "fill") {
                    while (xml.readNextStartElement()) {
                        if (xml.name() != "patternFill") {
                            xml.skipCurrentElement();
                            continue;
                        }
                        QString fg, bg;
                        while (xml.readNextStartElement()) {
                            if (xml.name() == "fgColor")
                                fg = colors.resolve(xml.attributes());
                            else if (xml.name() == "bgColor")
                                bg = colors.resolve(xml.attributes());
                            xml.skipCurrentElement();
                        }
                        if (!bg.isEmpty() || !fg.isEmpty())
                            dxf["fill"] = fg.isEmpty() ? bg : fg;
                    }
                } else {
                    if (xml.name() == "numFmt" && xml.attributes().hasAttribute("formatCode"))
                        dxf["number_format_code"] = xml.attributes().value("formatCode").toString();
                    xml.skipCurrentElement();
                }
            }
            result.append(dxf);
            if (edges)
                edges->append(lines);
        }
        break;
    }
    return result;
}

namespace {
// A deliberately small grammar. No execution of workbook code, external
// references, or unsupported functions from a conditional-formatting formula.
QJsonValue operand(QString token) {
    token = token.trimmed();
    if (token.size() >= 2 && token.startsWith('"') && token.endsWith('"'))
        return token.mid(1, token.size() - 2).replace("\"\"", "\"");
    if (!token.compare("TRUE", Qt::CaseInsensitive) || !token.compare("FALSE", Qt::CaseInsensitive))
        return token.size() == 4;
    bool ok;
    auto x = token.toDouble(&ok);
    if (ok && std::isfinite(x))
        return x;
    static const QRegularExpression ref("^([$]?)[a-zA-Z]{1,3}([$]?)[1-9][0-9]{0,6}$");
    auto match = ref.match(token);
    auto point = position(token);
    if (!match.hasMatch() || point.x() < 0)
        return QJsonValue::Undefined;
    return Array{point.x(), point.y(), !match.captured(1).isEmpty(), !match.captured(2).isEmpty()};
}

bool compare(const QJsonValue &a, const QString &op, const QJsonValue &b) {
    int diff;
    if (a.isDouble() && b.isDouble())
        diff = (a.toDouble() > b.toDouble()) - (a.toDouble() < b.toDouble());
    else if (a.isString() && b.isString())
        diff = a.toString().compare(b.toString(), Qt::CaseInsensitive);
    else if (a.isBool() && b.isBool())
        diff = int(a.toBool()) - int(b.toBool());
    else
        return false;
    if (op == "equal" || op == "=")
        return diff == 0;
    if (op == "notEqual" || op == "<>")
        return diff != 0;
    if (op == "lessThan" || op == "<")
        return diff < 0;
    if (op == "lessThanOrEqual" || op == "<=")
        return diff <= 0;
    if (op == "greaterThan" || op == ">")
        return diff > 0;
    return (op == "greaterThanOrEqual" || op == ">=") && diff >= 0;
}

// Include the data type in the key: a number and a product code with leading
// zeroes need to remain distinct. Empty strings and blank cells are ignored.
QString countKey(const QJsonValue &value) {
    if (value.isDouble())
        return "n" + QString::number(value.toDouble(), 'g', 15);
    if (value.isBool())
        return value.toBool() ? "b1" : "b0";
    if (value.isString() && !value.toString().isEmpty())
        return "s" + value.toString().toCaseFolded();
    return {};
}

double interpolate(double from, double to, double ratio) {
    return from * (1 - ratio) + to * ratio;
}

QColor blend(const QColor &from, const QColor &to, double ratio) {
    return QColor(qRound(interpolate(from.red(), to.red(), ratio)),
                  qRound(interpolate(from.green(), to.green(), ratio)),
                  qRound(interpolate(from.blue(), to.blue(), ratio)));
}
} // namespace

bool ConditionalFormats::Area::contains(QPoint p) const {
    for (const auto &range : ranges)
        if (range.contains(p))
            return true;
    return false;
}

bool ConditionalFormats::readRule(QXmlStreamReader &xml, Rule &rule, const QVector<Obj> &styles,
                                  const WorkbookColors &colors) {
    const auto attrs = xml.attributes();
    rule.type = attrs.value("type").toString();
    rule.priority = attrs.value("priority").toInt();
    rule.stop = attrs.hasAttribute("stopIfTrue") && enabled(attrs.value("stopIfTrue"));
    rule.text = attrs.value("text").toString();
    rule.op = attrs.value("operator").toString();
    rule.above = enabled(attrs.value("aboveAverage"));
    rule.equal = attrs.hasAttribute("equalAverage") && enabled(attrs.value("equalAverage"));
    bool ok;
    int id = attrs.value("dxfId").toInt(&ok);
    if (ok)
        rule.style = styles.value(id);
    bool valid = rule.priority > 0;
    if (rule.type == "aboveAverage")
        valid &= attrs.value("stdDev").toInt() == 0;
    if (rule.type == "top10") {
        rule.above = !(attrs.hasAttribute("bottom") && enabled(attrs.value("bottom")));
        rule.equal = true;
        rule.percent = attrs.hasAttribute("percent") && enabled(attrs.value("percent"));
        rule.rank = attrs.value("rank").toInt();
        valid &= rule.rank > 0 && rule.rank <= (rule.percent ? 100 : 1000);
    }
    while (xml.readNextStartElement()) {
        if (xml.name() == "formula" && (rule.type == "cellIs" || rule.type == "expression")) {
            auto token = xml.readElementText().trimmed();
            if (token.size() > 8192 || rule.operands.size() > 1) {
                valid = false;
                continue;
            }
            if (token.startsWith('='))
                token.remove(0, 1);
            if (rule.type == "expression") {
                static const QRegularExpression binary(R"(^([^<>="]+?)(<=|>=|<>|=|<|>)(.+)$)");
                auto m = binary.match(token);
                if (m.hasMatch()) {
                    rule.op = m.captured(2);
                    rule.operands.append(operand(m.captured(1)));
                    token = m.captured(3);
                }
            }
            rule.operands.append(operand(token));
        } else if ((xml.name() == "colorScale" && rule.type == "colorScale") ||
                   (xml.name() == "dataBar" && rule.type == "dataBar")) {
            auto bar = xml.attributes();
            rule.hide = !enabled(bar.value("showValue"));
            int lo = bar.value("minLength").toInt(&ok);
            if (ok)
                rule.minLength = qBound(0, lo, 100) / 100.;
            int hi = bar.value("maxLength").toInt(&ok);
            if (ok)
                rule.maxLength = qBound(0, hi, 100) / 100.;
            while (xml.readNextStartElement()) {
                auto a = xml.attributes();
                if (xml.name() == "cfvo" && rule.thresholds.size() < 3) {
                    auto type = a.value("type").toString();
                    double val = a.value("val").toDouble(&ok);
                    if (type != "min" && type != "max" &&
                        (!ok || !std::isfinite(val) || (type != "num" && type != "percent" &&
                          type != "percentile") || (type != "num" && (val < 0 || val > 100))))
                        valid = false;
                    rule.thresholds.append(Threshold{type, val});
                } else if (xml.name() == "color" && rule.colors.size() < 3) {
                    QColor color("#" + colors.resolve(a));
                    rule.colors.append(color);
                    valid &= color.isValid();
                } else
                    valid = false;
                xml.skipCurrentElement();
            }
        } else
            xml.skipCurrentElement();
    }
    if (!valid)
        return false;
    for (const auto &arg : rule.operands)
        if (arg.isUndefined())
            return false;
    if (rule.type == "colorScale")
        return rule.colors.size() == rule.thresholds.size() && rule.colors.size() >= 2;
    if (rule.type == "dataBar")
        return rule.colors.size() == 1 && rule.thresholds.size() == 2 && rule.minLength <= rule.maxLength;
    if (rule.type == "aboveAverage" || rule.type == "top10" ||
        rule.type == "duplicateValues" || rule.type == "uniqueValues")
        return true;
    if (rule.type == "cellIs")
        return rule.operands.size() == ((rule.op == "between" || rule.op == "notBetween") ? 2 : 1);
    if (rule.type == "expression")
        return rule.operands.size() == 2 && !rule.op.isEmpty();
    if (rule.type == "containsText" || rule.type == "notContainsText" ||
        rule.type == "beginsWith" || rule.type == "endsWith")
        return !rule.text.isEmpty();
    return rule.type == "containsBlanks" || rule.type == "notContainsBlanks" ||
           rule.type == "containsErrors" || rule.type == "notContainsErrors";
}

void ConditionalFormats::read(const QByteArray &worksheet, const QByteArray &styles, const WorkbookColors &colors) {
    rules.clear();
    areas.clear();
    summaries = false;
    if (!worksheet.contains("conditionalFormatting"))
        return;
    auto formats = differentialStyles(styles, colors);
    QXmlStreamReader xml(worksheet);
    if (!xml.readNextStartElement() || xml.name() != "worksheet")
        return;
    const auto ns = xml.namespaceUri().toString();
    int total = 0;
    while (xml.readNextStartElement()) {
        auto attr = xml.attributes();
        if (xml.name() != "conditionalFormatting" || xml.namespaceUri() != ns ||
            (attr.hasAttribute("pivot") && enabled(attr.value("pivot"))) ||
            attr.value("sqref").size() > 65536) {
            xml.skipCurrentElement();
            continue;
        }
        static const QRegularExpression space("\\s+");
        Area area;
        for (auto item : attr.value("sqref").toString().split(space, Qt::SkipEmptyParts)) {
            if (++total > 2048) {
                rules.clear();
                summaries = false;
                return;
            }
            auto pair = item.split(':');
            auto a = position(pair.first()), b = position(pair.last());
            if (pair.size() <= 2 && a.x() >= 0 && b.x() >= 0 && b.x() >= a.x() && b.y() >= a.y())
                area.ranges.append(QRect(a, b));
        }
        if (area.ranges.isEmpty()) {
            xml.skipCurrentElement();
            continue;
        }
        while (xml.readNextStartElement()) {
            if (xml.name() != "cfRule" || xml.namespaceUri() != ns) {
                xml.skipCurrentElement();
                continue;
            }
            Rule rule;
            rule.area = areas.size();
            if (readRule(xml, rule, formats, colors)) {
                if (rule.type == "colorScale" || rule.type == "dataBar" ||
                    rule.type == "aboveAverage" || rule.type == "top10")
                    area.aggregate = summaries = true;
                if (rule.type == "duplicateValues" || rule.type == "uniqueValues")
                    area.counts = summaries = true;
                rules.append(rule);
            }
            if (rules.size() >= 512)
                break;
        }
        areas.append(area);
        if (rules.size() >= 512)
            break;
    }
    std::stable_sort(rules.begin(), rules.end(), [](const Rule &a, const Rule &b) {
        return a.priority < b.priority;
    });
}

// Collect bounds only from populated cells. A full-column rule costs one
// rectangle, not a million phantom cells. Never scan every coordinate in sqref.
void ConditionalFormats::summarize(const QByteArray &worksheet, Engine *engine, const QString &sheet) {
    if (!summaries)
        return;
    for (auto &rule : rules)
        rule.limits.clear();
    struct Sample {
        QVector<double> data;
        long double sum = 0;
        QHash<QString, int> frequency;
    };
    QVector<Sample> samples(areas.size());
    QVector<int> groups;
    for (int i = 0; i < areas.size(); ++i) {
        areas[i].frequency.clear();
        if (areas.at(i).aggregate || areas.at(i).counts)
            groups.append(i);
    }
    int reads = 0, remaining = 500000, comparisons = 8000000;
    int countBudget = 100000, textBudget = 4000000;
    bool completeCounts = true;
    // Read each distinct shared string index from the engine at most once.
    // Avoid loading the workbook's entire shared string table just for a rule.
    QHash<int, QJsonValue> shared;
    QVector<int> matches;
    QXmlStreamReader xml(worksheet);
    bool cells = false;
    QString ns;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == "worksheet")
            ns = xml.namespaceUri().toString();
        if (xml.namespaceUri() != ns)
            continue;
        if (xml.name() == "sheetData") {
            if (xml.isEndElement())
                break;
            cells = true;
        }
        if (!cells || !xml.isStartElement() || xml.name() != "c")
            continue;
        auto at = position(xml.attributes().value("r").toString());
        if (at.x() < 0)
            continue;
        matches.clear();
        for (int i : groups) {
            comparisons -= areas.at(i).ranges.size();
            if (comparisons < 0)
                return;
            if (areas.at(i).contains(at))
                matches.append(i);
        }
        if (matches.isEmpty()) {
            xml.skipCurrentElement();
            continue;
        }
        auto type = xml.attributes().value("t").toString();
        bool count = false;
        for (int i : matches)
            count |= areas.at(i).counts;
        count &= completeCounts;
        bool formula = false;
        QString cached;
        while (xml.readNextStartElement()) {
            if (xml.name() == "v")
                cached = xml.readElementText();
            else if (count && xml.name() == "is")
                cached = xml.readElementText(QXmlStreamReader::IncludeChildElements);
            else {
                if (xml.name() == "f")
                    formula = true;
                xml.skipCurrentElement();
            }
        }
        auto readValue = [&] {
            auto rows = engine->request({{"op", "range"}, {"sheet", sheet},
                                         {"at", address(at.y(), at.x())}, {"rows", 1}, {"columns", 1}})
                            .toArray();
            return rows.at(0).toArray().at(0).toObject().value("value");
        };
        // Some producers leave an empty or zero cache. Prefer the same
        // evaluated value that the user sees, with a bounded number of reads.
        QJsonValue value;
        if (formula && engine && ++reads <= 4096) {
            value = readValue();
        } else if (type.isEmpty() || type == "n") {
            bool valid;
            double v = cached.toDouble(&valid);
            if (valid && std::isfinite(v))
                value = v;
        } else if (count && (type == "inlineStr" || type == "str"))
            value = cached;
        else if (count && type == "b")
            value = cached == "1" || cached == "true";
        else if (count && type == "s") {
            bool valid;
            int index = cached.toInt(&valid);
            if (!valid || index < 0 || !engine)
                completeCounts = false;
            else if (shared.contains(index))
                value = shared.value(index);
            else if (shared.size() >= 4096)
                completeCounts = false;
            else {
                value = readValue();
                shared.insert(index, value);
            }
        }
        auto key = count ? countKey(value) : QString();
        for (int index : matches) {
            if (areas.at(index).aggregate && value.isDouble()) {
                if (--remaining < 0)
                    return;
                samples[index].data.append(value.toDouble());
                samples[index].sum += value.toDouble();
            }
            if (areas.at(index).counts && !key.isEmpty() && completeCounts) {
                textBudget -= key.size();
                if (--countBudget < 0 || textBudget < 0)
                    completeCounts = false;
                else
                    ++samples[index].frequency[key];
            }
        }
    }
    if (xml.hasError())
        return;
    for (int i : groups) {
        auto &sample = samples[i];
        if (completeCounts)
            areas[i].frequency = std::move(sample.frequency);
        std::sort(sample.data.begin(), sample.data.end());
    }
    for (auto &rule : rules) {
        const auto &sample = samples.at(rule.area);
        const auto &values = sample.data;
        if (values.isEmpty())
            continue;
        if (rule.type == "aboveAverage")
            rule.limits.append(double(sample.sum / values.size()));
        if (rule.type == "top10") {
            int take = rule.percent ? qCeil(values.size() * (rule.rank / 100.)) : rule.rank;
            take = qBound(1, take, values.size());
            rule.limits.append(values.at(rule.above ? values.size() - take : take - 1));
        }
        for (const auto &t : qAsConst(rule.thresholds)) {
            double limit = t.value;
            if (t.type == "min")
                limit = values.first();
            else if (t.type == "max")
                limit = values.last();
            else if (t.type == "percent")
                limit = interpolate(values.first(), values.last(), t.value / 100.);
            else if (t.type == "percentile") {
                double offset = (values.size() - 1) * (t.value / 100.);
                int left = int(offset);
                int right = qMin(left + 1, values.size() - 1);
                limit = interpolate(values.at(left), values.at(right), offset - left);
            }
            rule.limits.append(limit);
        }
        if (!std::is_sorted(rule.limits.cbegin(), rule.limits.cend()))
            rule.limits.clear();
    }
}

Obj ConditionalFormats::evaluate(int row, int column, const QJsonValue &value, const Lookup &lookup) const {
    Obj result;
    const QPoint at(column, row);
    int references = 0;
    int work = 8192;
    for (const auto &rule : rules) {
        const auto &area = areas.at(rule.area);
        work -= area.ranges.size();
        if (work < 0)
            break;
        if (!area.contains(at))
            continue;
        auto get = [&](int i) -> QJsonValue {
            auto arg = rule.operands.at(i);
            if (!arg.isArray())
                return arg;
            auto ref = arg.toArray();
            auto delta = at - area.ranges.first().topLeft();
            int x = ref.at(0).toInt() + (ref.at(2).toBool() ? 0 : delta.x());
            int y = ref.at(1).toInt() + (ref.at(3).toBool() ? 0 : delta.y());
            if (x == column && y == row)
                return value;
            if (!lookup || x < 0 || y < 0 || x >= Columns || y >= Rows || ++references > 16)
                return QJsonValue::Undefined;
            return lookup(y, x);
        };
        bool applies = false;
        const auto &type = rule.type;
        Obj style = rule.style;
        if (type == "cellIs") {
            if (rule.operands.size() == 1)
                applies = compare(value, rule.op, get(0));
            else {
                auto a = get(0), b = get(1);
                if (value.isDouble() && a.isDouble() && b.isDouble()) {
                    bool inside = value.toDouble() >= qMin(a.toDouble(), b.toDouble()) &&
                                  value.toDouble() <= qMax(a.toDouble(), b.toDouble());
                    applies = rule.op == "between" ? inside : !inside;
                }
            }
        } else if (type == "expression")
            applies = compare(get(0), rule.op, get(1));
        else if (type == "containsBlanks" || type == "notContainsBlanks") {
            bool empty = value.isNull() || (value.isString() && value.toString().trimmed().isEmpty());
            applies = !value.isUndefined() && empty == (type == "containsBlanks");
        } else if (type == "containsErrors" || type == "notContainsErrors") {
            bool error = value.isObject() && value.toObject().contains("error");
            applies = !value.isUndefined() && error == (type == "containsErrors");
        } else if (type == "duplicateValues" || type == "uniqueValues") {
            int occurrences = area.frequency.value(countKey(value));
            applies = type == "duplicateValues" ? occurrences > 1 : occurrences == 1;
        } else if (value.isString()) {
            auto text = value.toString();
            if (type == "containsText" || type == "notContainsText")
                applies = text.contains(rule.text, Qt::CaseInsensitive) == (type == "containsText");
            else if (type == "beginsWith")
                applies = text.startsWith(rule.text, Qt::CaseInsensitive);
            else if (type == "endsWith")
                applies = text.endsWith(rule.text, Qt::CaseInsensitive);
        } else if (value.isDouble() && !rule.limits.isEmpty()) {
            const auto v = value.toDouble();
            const auto &bounds = rule.limits;
            if (type == "aboveAverage" || type == "top10") {
                applies = rule.above ? v > bounds.first() : v < bounds.first();
                if (rule.equal && v == bounds.first())
                    applies = true;
            } else if (type == "colorScale") {
                int i = bounds.size() == 3 && v > bounds.at(1) ? 1 : 0;
                double from = bounds.at(i), to = bounds.at(i + 1);
                double ratio = to == from ? (v < from ? 0. : 1.) : qBound(0., (v - from) / (to - from), 1.);
                auto color = blend(rule.colors.at(i), rule.colors.at(i + 1), ratio);
                style["fill"] = color.name().mid(1).toUpper();
                applies = true;
            } else if (type == "dataBar" && !result.contains("_bar")) {
                double lo = bounds.first(), hi = bounds.last();
                double origin = qBound(lo, 0., hi);
                double scale = hi - lo;
                if (!std::isfinite(scale))
                    continue;
                double axis = scale ? (origin - lo) / scale : (v >= 0 ? 0. : 1.);
                double edge;
                if (lo < 0 && hi > 0) {
                    edge = axis + rule.maxLength * (qBound(lo, v, hi) - origin) / scale;
                } else {
                    double fraction = scale ? std::abs(qBound(lo, v, hi) - origin) / scale : 1.;
                    double size = interpolate(rule.minLength, rule.maxLength, fraction);
                    edge = hi <= 0 && lo < 0 ? 1. - size : size;
                }
                style["_bar"] = rule.colors.first().name();
                style["_start"] = qMin(axis, edge);
                style["_end"] = qMax(axis, edge);
                style["_hide"] = rule.hide;
                applies = true;
            }
        }
        if (!applies)
            continue;
        for (auto it = style.constBegin(); it != style.constEnd(); ++it)
            if (!result.contains(it.key()))
                result.insert(it.key(), it.value());
        if (rule.stop)
            break;
    }
    return result;
}

// Qt's normal item delegate draws the brush before the text, including in
// frozen panes. Normalized coordinates preserve the bar when zooming.
QBrush ConditionalFormats::bar(const Obj &style) {
    double start = qBound(0., style["_start"].toDouble(), 1.);
    double end = qBound(0., style["_end"].toDouble(), 1.);
    QColor base("#" + style["fill"].toString("FFFFFF"));
    if (!(end > start))
        return QBrush(base);
    QColor ink(style["_bar"].toString());
    QLinearGradient g(0, 0, 1, 0);
    g.setCoordinateMode(QGradient::ObjectBoundingMode);
    if (start > 0)
        g.setColorAt(qMax(0., start - .001), base);
    g.setColorAt(start, ink);
    g.setColorAt(end, blend(ink, base, .58));
    if (end < 1)
        g.setColorAt(qMin(1., end + .001), base);
    return QBrush(g);
}
