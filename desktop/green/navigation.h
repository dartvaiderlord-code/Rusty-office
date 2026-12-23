#pragma once
#include "sheet.h"
#include "format.h"
#include <algorithm>

// Build the index only on the first jump or search after changing a sheet.
// Scanning the Qt model up to XFD1048576 would fetch millions of empty blocks.
class SheetIndex {
    struct Entry {
        QPoint at;
        QString value, formula;
        bool text = false, number = false, boolean = false;
    };
    QVector<Entry> occupied;
    QPoint last;
    static qint64 key(QPoint p) { return qint64(p.y()) * Columns + p.x(); }
    static QString richText(QXmlStreamReader &xml) {
        QString text;
        while (xml.readNextStartElement()) {
            if (xml.name() == "t")
                text += xml.readElementText();
            else if (xml.name() == "r") {
                while (xml.readNextStartElement()) {
                    if (xml.name() == "t")
                        text += xml.readElementText();
                    else
                        xml.skipCurrentElement();
                }
            } else
                xml.skipCurrentElement();
        }
        return text;
    }

public:
    template <class Visit> void eachOccupied(Visit visit) const {
        for (const auto &entry : occupied)
            visit(entry.at, entry.value, entry.formula, entry.number);
    }
    void read(Engine &engine, const QString &name) {
        Package zip(engine.output("original"));
        const auto part = zip.part(worksheetPath(zip, name));
        QXmlStreamReader xml(part);
        QVector<QString> shared;
        bool stringsRead = false;
        bool inRows = false;
        QString worksheetNamespace;
        while (!xml.atEnd()) {
            if (xml.readNext() == QXmlStreamReader::DTD)
                throw QString("Поиск недоступен для этой разметки листа.");
            if (xml.isStartElement() && xml.name() == "worksheet")
                worksheetNamespace = xml.namespaceUri().toString();
            if (xml.namespaceUri() != worksheetNamespace)
                continue;
            if (xml.name() == "sheetData")
                inRows = xml.isStartElement();
            if (!inRows || !xml.isStartElement() || xml.name() != "c")
                continue;
            const auto type = xml.attributes().value("t").toString();
            const auto at = position(xml.attributes().value("r").toString());
            if (at.x() < 0) {
                xml.skipCurrentElement();
                continue;
            }
            // Text cached by a formula (t="str") is not a literal input.
            Entry entry{at, {}, {}, type == "s" || type == "inlineStr",
                        type.isEmpty() || type == "n", type == "b"};
            while (xml.readNextStartElement()) {
                if (xml.name() == "v")
                    entry.value = xml.readElementText();
                else if (xml.name() == "f") {
                    entry.text = false;
                    entry.formula = "=" + xml.readElementText();
                } else if (xml.name() == "is")
                    entry.value = richText(xml);
                else
                    xml.skipCurrentElement();
            }
            if (type == "s") {
                if (!stringsRead) {
                    const auto data = zip.part("xl/sharedStrings.xml");
                    QXmlStreamReader strings(data);
                    while (!strings.atEnd()) {
                        if (strings.readNext() == QXmlStreamReader::DTD)
                            throw QString("Недопустимая разметка общих строк.");
                        if (strings.isStartElement() && strings.name() == "si")
                            shared.append(richText(strings));
                    }
                    if (strings.hasError())
                        throw QString("Не удалось прочитать общие строки книги.");
                    stringsRead = true;
                }
                bool valid;
                int index = entry.value.toInt(&valid);
                entry.value = valid ? shared.value(index) : QString();
            } else if (type == "b" && !entry.value.isEmpty())
                entry.value = (entry.value == "1" || entry.value == "true") ? "ИСТИНА" : "ЛОЖЬ";
            if (!entry.value.isEmpty() || !entry.formula.isEmpty()) {
                occupied.append(std::move(entry));
                last = {qMax(last.x(), at.x()), qMax(last.y(), at.y())};
            }
        }
        if (xml.hasError())
            throw QString("Не удалось прочитать список ячеек.");
        auto less = [](const Entry &a, const Entry &b) { return key(a.at) < key(b.at); };
        if (!std::is_sorted(occupied.begin(), occupied.end(), less))
            std::sort(occupied.begin(), occupied.end(), less);
    }

    // Bound a single-cell request by completely blank rows and columns.
    // Re-evaluate the boundaries after excluding each neighbouring block.
    QRect region(QPoint origin) const {
        QRect block(0, 0, Columns, Rows);
        if (!block.contains(origin))
            return {};
        for (int pass = 0; pass < 12; ++pass) {
            QBitArray columns(Columns), rows(Rows);
            for (const auto &entry : occupied)
                if (block.contains(entry.at)) {
                    columns.setBit(entry.at.x());
                    rows.setBit(entry.at.y());
                }
            if (!columns.testBit(origin.x()) || !rows.testBit(origin.y()))
                return {};
            int top = origin.y(), bottom = top, left = origin.x(), right = left;
            while (top > 0 && rows.testBit(top - 1))
                --top;
            while (bottom + 1 < Rows && rows.testBit(bottom + 1))
                ++bottom;
            while (left > 0 && columns.testBit(left - 1))
                --left;
            while (right + 1 < Columns && columns.testBit(right + 1))
                ++right;
            const QRect next(QPoint(left, top), QPoint(right, bottom));
            if (next == block)
                return next;
            block = next;
        }
        // Don't guess if the data is too irregular.
        return {};
    }

    // Look for adjacent columns over the same records before sorting.
    // Sorting one field alone would silently separate it from each record.
    QRect expandColumns(QRect area) const {
        if (!area.isValid())
            return {};
        QBitArray used(Columns);
        auto first = std::lower_bound(occupied.cbegin(), occupied.cend(), area.top(),
                                      [](const Entry &e, int row) { return e.at.y() < row; });
        for (auto it = first; it != occupied.cend() && it->at.y() <= area.bottom(); ++it)
            used.setBit(it->at.x());
        while (area.left() > 0 && used.testBit(area.left() - 1))
            area.setLeft(area.left() - 1);
        while (area.right() + 1 < Columns && used.testBit(area.right() + 1))
            area.setRight(area.right() + 1);
        return area;
    }

    QString heading(int row, int column) const {
        const auto id = key({column, row});
        const auto it = std::lower_bound(occupied.cbegin(), occupied.cend(), id,
                                         [](const Entry &e, qint64 k) { return key(e.at) < k; });
        return it != occupied.cend() && key(it->at) == id ? it->value.simplified().left(64) : QString();
    }

    struct Choice {
        QString raw, label;
        bool number = false;
    };

    QVector<Choice> filterChoices(const Sheet &sheet, const QRect &area, int column) const {
        QVector<Choice> result;
        QSet<QString> seen;
        int filled = 0;
        for (const auto &entry : occupied) {
            if (entry.at.y() > area.bottom())
                break;
            if (entry.at.x() != column || entry.at.y() <= area.top() || entry.value.isEmpty())
                continue;
            ++filled;
            QString raw = entry.boolean ? (entry.value == "ИСТИНА" ? "TRUE" : "FALSE") : entry.value;
            auto key = raw.toLower();
            if (seen.contains(key))
                continue;
            if (seen.size() >= 10000)
                throw QString("В столбце больше 10 000 разных значений. Уменьшите диапазон фильтра.");
            seen.insert(key);
            QString label = entry.value;
            if (entry.number) {
                bool valid = false;
                const double number = raw.toDouble(&valid);
                if (valid) {
                    const auto fmt = sheet.displayedFormat(entry.at.y(), column);
                    label = NumberFormat::display(number, fmt, sheet.layout["date1904"].toBool());
                    if (label.isEmpty())
                        label = raw;
                }
            }
            result.append(Choice{raw, label, entry.number});
        }
        QCollator collator{QLocale(QLocale::Russian)};
        collator.setNumericMode(true);
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        std::sort(result.begin(), result.end(), [&](const Choice &a, const Choice &b) {
            return collator.compare(a.label, b.label) < 0;
        });
        if (filled < area.height() - 1)
            result.append(Choice{{}, "(Пустые)"});
        return result;
    }

    QPoint jump(QPoint from, int direction) const {
        if (direction == Qt::Key_End)
            return last;
        const bool horizontal = direction == Qt::Key_Left || direction == Qt::Key_Right;
        const bool forward = direction == Qt::Key_Right || direction == Qt::Key_Down;
        const int start = horizontal ? from.x() : from.y();
        const int step = forward ? 1 : -1;
        int target = start;
        bool started = false, found = false;
        for (int i = 0; i < occupied.size(); ++i) {
            QPoint p = occupied.at(forward ? i : occupied.size() - i - 1).at;
            if ((horizontal ? p.y() != from.y() : p.x() != from.x()))
                continue;
            const int pos = horizontal ? p.x() : p.y();
            if (pos == start) {
                started = true;
                continue;
            }
            if ((pos - start) * step < 0)
                continue;
            if (!started || pos != target + step) {
                if (!found)
                    target = pos;
                break;
            }
            target = pos;
            found = true;
        }
        if (target == start)
            target = forward ? (horizontal ? Columns : Rows) - 1 : 0;
        return horizontal ? QPoint(target, from.y()) : QPoint(from.x(), target);
    }

    QPoint find(QPoint from, const QString &term, bool backwards, bool formulas, bool exact,
                Qt::CaseSensitivity sensitivity, bool textOnly = false, const QBitArray &hidden = {}) const {
        QPoint wrapped(-1, -1);
        for (int i = 0; i < occupied.size(); ++i) {
            const auto &entry = occupied.at(backwards ? occupied.size() - i - 1 : i);
            if ((textOnly && !entry.text) || (!hidden.isEmpty() && hidden.testBit(entry.at.y())))
                continue;
            const auto &text = formulas && !entry.formula.isEmpty() ? entry.formula : entry.value;
            if (exact ? text.compare(term, sensitivity) != 0 : !text.contains(term, sensitivity))
                continue;
            if (backwards ? key(entry.at) < key(from) : key(entry.at) > key(from))
                return entry.at;
            if (wrapped.x() < 0)
                wrapped = entry.at;
        }
        return wrapped;
    }

    // Build sparse edits before changing the workbook. Never round-trip
    // intervening cells or pass replacement strings through formula parsing.
    Array replacements(const QString &sheet, QPoint current, const QString &term, const QString &replacement,
                       bool all, bool exact, Qt::CaseSensitivity sensitivity, const QBitArray &hidden = {}) const {
        Array edits;
        if (term.isEmpty())
            return edits;
        qint64 bytes = 0;
        for (const auto &entry : occupied) {
            if (!entry.text || (!all && entry.at != current) ||
                (!hidden.isEmpty() && hidden.testBit(entry.at.y())))
                continue;
            const auto &text = entry.value;
            if (exact && text.size() != term.size())
                continue;
            int pos = text.indexOf(term, 0, sensitivity);
            if (pos < 0)
                continue;
            int cursor = 0;
            QString result;
            while (pos >= 0) {
                // Check before allocating an expanded value. A short search
                // term can occur thousands of times in a single cell.
                if (qint64(result.size()) + pos - cursor + replacement.size() > 32767)
                    throw QString("После замены текст в %1 превысит 32 767 знаков.")
                        .arg(address(entry.at.y(), entry.at.x()));
                result += text.midRef(cursor, pos - cursor);
                result += replacement;
                cursor = pos + term.size();
                pos = text.indexOf(term, cursor, sensitivity);
            }
            if (qint64(result.size()) + text.size() - cursor > 32767)
                throw QString("После замены текст в %1 превысит 32 767 знаков.")
                    .arg(address(entry.at.y(), entry.at.x()));
            result += text.midRef(cursor);
            if (result == text)
                continue;
            bytes += result.toUtf8().size();
            if (edits.size() >= 10000 || bytes > (4 << 20))
                throw QString("Уточните поиск. Лимит замены — 10 000 ячеек и 4 МиБ нового текста.");
            const QJsonValue value = result.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(result);
            edits.append(Obj{{"sheet", sheet},
                             {"at", address(entry.at.y(), entry.at.x())},
                             {"values", Array{Array{value}}}});
        }
        return edits;
    }
};
