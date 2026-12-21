#include "format.h"
#include <algorithm>
#include <cmath>

namespace NumberFormat {
static const QLocale ru(QLocale::Russian);

// Localized defaults. A numFmt from the workbook takes precedence over built-ins.
static QString codeFor(const QJsonObject &style) {
    auto code = style["number_format_code"].toString();
    if (!code.isEmpty())
        return code;
    static const QHash<int, QString> codes{
        {1, "0"}, {2, "0.00"}, {3, "#,##0"}, {4, "#,##0.00"},
        {5, "#,##0 ₽;(#,##0 ₽)"}, {6, "#,##0 ₽;(#,##0 ₽)"},
        {7, "#,##0.00 ₽;(#,##0.00 ₽)"}, {8, "#,##0.00 ₽;(#,##0.00 ₽)"},
        {9, "0 %"}, {10, "0.00 %"}, {11, "0.00E+00"}, {12, "# ?/?"}, {13, "# ?\?/??"},
        {14, "dd.mm.yyyy"}, {15, "d-mmm-yy"}, {16, "d-mmm"}, {17, "mmm-yy"},
        {18, "h:mm AM/PM"}, {19, "h:mm:ss AM/PM"}, {20, "h:mm"}, {21, "h:mm:ss"},
        {22, "dd.mm.yyyy h:mm"}, {37, "#,##0;(#,##0)"}, {38, "#,##0;(#,##0)"},
        {39, "#,##0.00;(#,##0.00)"}, {40, "#,##0.00;(#,##0.00)"},
        {41, "#,##0;(#,##0);\"-\""}, {42, "#,##0 ₽;(#,##0 ₽);\"- ₽\""},
        {43, "#,##0.00;(#,##0.00);\"-\""}, {44, "#,##0.00 ₽;(#,##0.00 ₽);\"- ₽\""},
        {45, "mm:ss"}, {46, "[h]:mm:ss"}, {47, "mm:ss.0"}
    };
    return codes.value(style["number_format"].toInt());
}

// Split only at real section boundaries, keeping quoted and escaped text intact.
static QStringList sections(const QString &code) {
    QStringList out;
    int start = 0;
    bool quoted = false;
    for (int i = 0; i < code.size(); ++i) {
        auto c = code.at(i);
        if (c == '"')
            quoted = !quoted;
        else if (!quoted && (c == '\\' || c == '_' || c == '*'))
            ++i;
        else if (c == ';' && !quoted) {
            out << code.mid(start, i - start);
            start = i + 1;
        }
    }
    out << code.mid(start);
    return out;
}

// Shared lexical pass for dates and numbers. Unknown conditional expressions
// deliberately fall back to General, rather than picking the wrong section.
static QStringList tokens(const QString &code) {
    // The same column format is normally painted on every visible row.
    static thread_local QCache<QString, QStringList> cache(128);
    if (auto found = cache.object(code))
        return *found;
    static const QRegularExpression token(
        R"re("[^"]*"|[\\_*].|\[[^\]]+\]|am/pm|a/p|y+|m+|d+|h+|s+|[#0,]+(?:\.[0#]+)?(?:e[+-]0+)?|.)re",
        QRegularExpression::CaseInsensitiveOption);
    QStringList list;
    auto it = token.globalMatch(code);
    while (it.hasNext()) {
        auto text = it.next().captured();
        if (text.startsWith('[')) {
            static const QRegularExpression color(
                R"(^\[(?:black|blue|cyan|green|magenta|red|white|yellow|color\s*\d+)\]$)",
                QRegularExpression::CaseInsensitiveOption);
            if (color.match(text).hasMatch())
                continue;
            if (text.startsWith("[$")) {
                auto currency = text.mid(2, text.size() - 3).section('-', 0, 0);
                if (!currency.isEmpty())
                    list << '"' + currency + '"';
                continue;
            }
            if (!QStringList{"[h]", "[hh]", "[m]", "[mm]", "[s]", "[ss]"}.contains(text.toLower()))
                return {};
        }
        if (text.startsWith('_') || text.startsWith('*'))
            continue;
        if (text.size() == 1 && text.at(0).isLetter() && !QString("ymdhs").contains(text, Qt::CaseInsensitive))
            return {};
        list << text;
    }
    cache.insert(code, new QStringList(list));
    return list;
}

static QString literal(const QString &text) {
    if (text.startsWith('"'))
        return text.mid(1, text.size() - 2);
    return text.startsWith('\\') ? text.mid(1) : text;
}

static bool dateToken(const QString &token) {
    return !token.isEmpty() && QString("ymdhs[").contains(token.front(), Qt::CaseInsensitive);
}

static QString dateText(double value, const QStringList &parts, bool date1904) {
    if (value < 0 || value >= (date1904 ? 2957004 : 2958466))
        return "########";
    const bool ampm = parts.contains("am/pm", Qt::CaseInsensitive) ||
                      parts.contains("a/p", Qt::CaseInsensitive);
    const auto millis = qRound64(value * 86400000.);
    const auto seconds = millis / 1000;
    const auto serial = millis / 86400000;
    // Excel reserves 60 for the fictitious leap day of 1900. Its weekday
    // convention is also offset by one day before 1 March 1900.
    const bool leap = !date1904 && serial == 60;
    const bool zero = !date1904 && serial == 0;
    const auto date = date1904 ? QDate(1904, 1, 1).addDays(serial)
                               : QDate(1899, 12, 30).addDays(serial + (serial < 60 ? 1 : 0));
    const auto weekday = !date1904 && serial < 60 ? date.addDays(-1).dayOfWeek() : date.dayOfWeek();
    const int month = zero ? 1 : date.month();
    const int year = zero ? 1900 : date.year();
    const int day = zero ? 0 : leap ? 29 : date.day();
    QString out, prev;
    for (int i = 0; i < parts.size(); ++i) {
        const auto token = parts[i].toLower();
        const int width = token.size();
        const auto digits = [width](qint64 number) {
            return QString::number(number).rightJustified(width, '0');
        };
        if (token == "am/pm" || token == "a/p") {
            out += QString(seconds / 3600 % 24 >= 12 ? "PM" : "AM").left(width == 3 ? 1 : 2);
        } else if (token.startsWith('[')) {
            const auto unit = token.at(1);
            out += QString::number(seconds / (unit == 'h' ? 3600 : unit == 'm' ? 60 : 1))
                       .rightJustified(width - 2, '0');
        } else if (token.startsWith('y')) {
            out += digits(width <= 2 ? year % 100 : year);
        } else if (token.startsWith('d')) {
            out += width <= 2 ? digits(day) : ru.dayName(weekday, width == 3 ? QLocale::ShortFormat
                                                                            : QLocale::LongFormat);
        } else if (token.startsWith('m')) {
            // In h:mm and mm:ss, m denotes minutes. In dates it denotes months.
            int next = i + 1;
            while (next < parts.size() && !dateToken(parts[next]))
                ++next;
            const bool minute = prev.startsWith('h') || prev.startsWith("[h") ||
                                parts.value(next).startsWith('s', Qt::CaseInsensitive);
            if (width <= 2)
                out += digits(minute ? seconds / 60 % 60 : month);
            else if (width == 5)
                out += ru.monthName(month).left(1);
            else
                out += ru.monthName(month, width == 3 ? QLocale::ShortFormat : QLocale::LongFormat);
        } else if (token.startsWith('h')) {
            auto hour = seconds / 3600 % 24;
            out += digits(ampm ? (hour + 11) % 12 + 1 : hour);
        } else if (token.startsWith('s')) {
            out += digits(seconds % 60);
            auto frac = parts.value(i + 2);
            if (parts.value(i + 1) == "." && !frac.isEmpty() && frac.size() <= 3 &&
                frac == QString(frac.size(), '0')) {
                out += "," + QString::number(millis % 1000).rightJustified(3, '0').left(frac.size());
                i += 2;
            }
        } else {
            if (token.startsWith('0') || token.startsWith('#'))
                return {};
            out += literal(parts[i]);
        }
        if (dateToken(token))
            prev = token;
    }
    return out;
}

static QString fractionText(double value, int limit) {
    auto whole = std::floor(std::abs(value));
    const auto fraction = std::abs(value) - whole;
    int numerator = 0, denominator = 1;
    double best = 1;
    for (int d = 1; d <= limit; ++d) {
        int n = qRound(fraction * d);
        auto diff = std::abs(fraction - double(n) / d);
        if (diff < best) {
            numerator = n;
            denominator = d;
            best = diff;
        }
    }
    if (numerator == denominator) {
        ++whole;
        numerator = 0;
    }
    QString out = value < 0 && (whole || numerator) ? "-" : "";
    if (whole || !numerator)
        out += QString::number(whole, 'f', 0);
    if (numerator) {
        if (whole)
            out += " ";
        out += QString::number(numerator) + "/" + QString::number(denominator);
    }
    return out;
}

static QString numericText(double value, const QStringList &parts, bool signedNumber) {
    const auto magnitude = std::abs(value) * (parts.contains("%") ? 100. : 1.);
    if (!std::isfinite(magnitude))
        return {};
    QString out = signedNumber && value < 0 ? "-" : "";
    bool numberSeen = false;
    for (const auto &token : parts) {
        if (!token.startsWith('#') && !token.startsWith('0')) {
            if (token == "?" || token == "@" || token == "/")
                return {};
            out += literal(token);
            continue;
        }
        if (numberSeen)
            return {};
        numberSeen = true;
        QString mask = token.toUpper();
        const bool scientific = mask.contains('E');
        if (scientific)
            mask = mask.section('E', 0, 0);
        double scaled = magnitude;
        while (mask.endsWith(',')) {
            scaled /= 1000.;
            mask.chop(1);
        }
        auto decimals = mask.section('.', 1, 1);
        auto integral = mask.section('.', 0, 0);
        if (decimals.size() > 15)
            return {};
        if (scientific) {
            out += QString::number(scaled, 'E', decimals.size()).replace('.', ',');
            continue;
        }
        auto text = integral.contains(',') ? ru.toString(scaled, 'f', decimals.size())
                                          : QString::number(scaled, 'f', decimals.size()).replace('.', ',');
        auto whole = text.section(',', 0, 0);
        auto fraction = text.section(',', 1, 1);
        while (fraction.endsWith('0') && decimals.endsWith('#')) {
            fraction.chop(1);
            decimals.chop(1);
        }
        if (whole == "0" && !integral.contains('0'))
            whole.clear();
        out += whole.rightJustified(integral.count('0'), '0');
        if (!fraction.isEmpty())
            out += "," + fraction;
    }
    return out;
}

QString display(double value, const QJsonObject &style, bool date1904) {
    auto code = codeFor(style);
    if (code == "# ?/?" || code == "# ?\?/??")
        return fractionText(value, code.size() == 5 ? 9 : 99);
    if (!code.isEmpty() && code.size() < 255 && code.compare("General", Qt::CaseInsensitive)) {
        const auto choices = sections(code);
        const int index = value < 0 && choices.size() >= 2 ? 1 : value == 0 && choices.size() >= 3 ? 2 : 0;
        if (choices.at(index).isEmpty())
            return "";
        const auto parts = tokens(choices.at(index));
        if (!parts.isEmpty()) {
            auto text = std::any_of(parts.begin(), parts.end(), dateToken)
                            ? dateText(value, parts, date1904)
                            : numericText(value, parts, index == 0);
            if (!text.isNull())
                return text;
        }
    }
    return QString::number(value, 'g', 15).replace('.', ',');
}

// Recognize explicit percent, date and time input in preformatted cells.
// Use the workbook's own epoch and leave unrecognized input to normal parsing.
QJsonValue parseInput(const QString &text, const QJsonObject &style, bool date1904) {
    auto code = codeFor(style);
    if (code.isEmpty() || code.size() >= 255)
        return QJsonValue::Undefined;
    const auto parts = tokens(sections(code).first());
    if (parts.contains("%") && text.endsWith('%')) {
        bool ok;
        auto value = text.left(text.size() - 1).trimmed().replace(',', '.').toDouble(&ok);
        if (ok && std::isfinite(value))
            return value / 100.;
    }
    if (!std::any_of(parts.begin(), parts.end(), dateToken))
        return QJsonValue::Undefined;
    static const QRegularExpression pattern(
        R"(^(?:(?:(\d{1,2})\.(\d{1,2})\.(\d{4})|(\d{4})-(\d\d)-(\d\d))(?:[ T](?=\d)|$))?)"
        R"((?:(\d{1,6}):(\d\d)(?::(\d\d)(?:[.,](\d{1,3}))?)?)?$)");
    const auto m = pattern.match(text);
    if (!m.hasMatch() || text.isEmpty())
        return QJsonValue::Undefined;
    auto field = [&](int n) { return m.captured(n).toInt(); };
    int days = 0;
    const bool hasDate = m.capturedStart(1) >= 0 || m.capturedStart(4) >= 0;
    if (hasDate) {
        const bool iso = m.capturedStart(4) >= 0;
        int y = field(iso ? 4 : 3), mon = field(iso ? 5 : 2), d = field(iso ? 6 : 1);
        const QDate date(y, mon, d);
        if (!date1904 && y == 1900 && mon == 2 && d == 29)
            days = 60;
        else if (date.isValid() && date >= QDate(date1904 ? 1904 : 1900, 1, 1))
            days = date1904 ? QDate(1904, 1, 1).daysTo(date)
                            : QDate(1899, 12, 31).daysTo(date) + (date >= QDate(1900, 3, 1));
        else
            return QJsonValue::Undefined;
    }
    const bool elapsed = parts.contains("[h]", Qt::CaseInsensitive) ||
                         parts.contains("[hh]", Qt::CaseInsensitive);
    if (field(8) > 59 || field(9) > 59 || (field(7) > 23 && (hasDate || !elapsed)))
        return QJsonValue::Undefined;
    double seconds = field(7) * 3600. + field(8) * 60. + field(9) +
                     m.captured(10).leftJustified(3, '0').toInt() / 1000.;
    return days + seconds / 86400.;
}
} // namespace NumberFormat
