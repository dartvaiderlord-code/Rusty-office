#pragma once
#include "sheet.h"
#include <algorithm>

// Build the index only on the first jump or search after changing a sheet.
// Scanning the Qt model up to XFD1048576 would fetch millions of empty blocks.
class SheetIndex {
    struct Entry {
        QPoint at;
        QString value, formula;
        bool text = false;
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
            Entry entry{at, {}, {}, type == "s" || type == "inlineStr"};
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
            } else if (type == "b")
                entry.value = entry.value == "1" ? "ИСТИНА" : "ЛОЖЬ";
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
                Qt::CaseSensitivity sensitivity, bool textOnly = false) const {
        QPoint wrapped(-1, -1);
        for (int i = 0; i < occupied.size(); ++i) {
            const auto &entry = occupied.at(backwards ? occupied.size() - i - 1 : i);
            if (textOnly && !entry.text)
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
                       bool all, bool exact, Qt::CaseSensitivity sensitivity) const {
        Array edits;
        if (term.isEmpty())
            return edits;
        qint64 bytes = 0;
        for (const auto &entry : occupied) {
            if (!entry.text || (!all && entry.at != current))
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
