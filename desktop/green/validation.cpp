#include "sheet.h"

QPoint ValidationLists::Reference::resolve(QPoint delta) const {
    return at + QPoint(fixedColumn ? 0 : delta.x(), fixedRow ? 0 : delta.y());
}

bool ValidationLists::Rule::source(QPoint target, QRect &range) const {
    for (const auto &area : targets) {
        if (!area.contains(target))
            continue;
        if (!literals.isEmpty())
            return true;
        auto delta = target - targets.first().topLeft();
        QPoint a = first.resolve(delta), b = last.resolve(delta);
        range = QRect(a, b);
        return range.isValid() && a.x() >= 0 && a.y() >= 0 && b.x() < Columns && b.y() < Rows &&
               (range.height() == 1 || range.width() == 1) &&
               range.width() <= 32767 && range.height() <= 32767;
    }
    return false;
}

const ValidationLists::Rule *ValidationLists::match(QPoint target, QRect &range) const {
    for (const auto &rule : rules)
        if (rule.source(target, range))
            return &rule;
    return nullptr;
}

bool ValidationLists::available(int row, int column) const {
    QRect area;
    return match({column, row}, area) != nullptr;
}

void ValidationLists::read(const QByteArray &worksheet, const Package &zip, const QString &sheet) {
    rules.clear();
    if (!worksheet.contains("dataValidation"))
        return;
    // Resolve only direct sheet references or simple names in this workbook.
    // No INDIRECT, external workbooks, links, or executable list expressions.
    QHash<QString, QString> names, localNames, sheets;
    QXmlStreamReader book(zip.part("xl/workbook.xml", 8 << 20));
    int ordinal = -1, current = -1;
    while (!book.atEnd()) {
        book.readNext();
        if (!book.isStartElement())
            continue;
        const auto a = book.attributes();
        auto name = a.value("name").toString();
        if (book.name() == "sheet") {
            ++ordinal;
            if (name == sheet)
                current = ordinal;
            sheets.insert(name.toCaseFolded(), name);
        } else if (book.name() == "definedName" && names.size() + localNames.size() < 4096) {
            bool local = a.hasAttribute("localSheetId");
            bool ok = false;
            const int index = a.value("localSheetId").toInt(&ok);
            const auto body = book.readElementText().trimmed();
            if (body.size() <= 8192 && (!local || (ok && index == current)))
                (local ? localNames : names).insert(name.toCaseFolded(), body);
        }
    }
    if (book.hasError())
        return;

    static const QRegularExpression source(
        R"(^(?:(?:'((?:[^']|'')+)'|([^'!\s\[\]:]+))!)?(\$?[A-Za-z]{1,3}\$?[1-9][0-9]{0,6})(?::(\$?[A-Za-z]{1,3}\$?[1-9][0-9]{0,6}))?$)");
    static const QRegularExpression space("\\s+");
    auto reference = [](const QString &token) {
        return Reference{position(token), token.lastIndexOf('$') > 0, token.startsWith('$')};
    };
    QXmlStreamReader xml(worksheet);
    if (!xml.readNextStartElement() || xml.name() != "worksheet")
        return;
    const auto ns = xml.namespaceUri().toString();
    int remaining = 4096, formulaBudget = 1 << 20;
    while (xml.readNextStartElement()) {
        if (xml.name() != "dataValidations" || xml.namespaceUri() != ns) {
            xml.skipCurrentElement();
            continue;
        }
        while (xml.readNextStartElement()) {
            const auto attrs = xml.attributes();
            auto hidden = attrs.value("showDropDown");
            // In SpreadsheetML true means that the in-cell arrow is hidden.
            if (xml.name() != "dataValidation" || xml.namespaceUri() != ns ||
                attrs.value("type") != "list" || hidden == "1" || hidden == "true" ||
                attrs.value("sqref").size() > 65536) {
                xml.skipCurrentElement();
                continue;
            }
            Rule rule;
            for (const auto &token : attrs.value("sqref").toString().split(space, Qt::SkipEmptyParts)) {
                if (--remaining < 0)
                    return;
                const auto corners = token.split(':');
                auto a = position(corners.first()), b = position(corners.last());
                if (corners.size() > 2 || a.x() < 0 || !QRect(a, b).isValid()) {
                    rule.targets.clear();
                    break;
                }
                rule.targets.append(QRect(a, b));
            }
            QString formula;
            while (xml.readNextStartElement()) {
                if (xml.name() == "formula1" && xml.namespaceUri() == ns)
                    formula = xml.readElementText().trimmed();
                else
                    xml.skipCurrentElement();
            }
            if (rule.targets.isEmpty() || formula.isEmpty() || formula.size() > 8192)
                continue;
            if (formula.startsWith('='))
                formula.remove(0, 1);
            const auto key = formula.toCaseFolded();
            if (localNames.contains(key))
                formula = localNames.value(key);
            else if (names.contains(key))
                formula = names.value(key);
            if (formula.startsWith('='))
                formula.remove(0, 1);
            formulaBudget -= formula.size();
            if (formulaBudget < 0 || rules.size() >= 1024)
                return;
            if (formula.size() >= 2 && formula.startsWith('"') && formula.endsWith('"')) {
                const auto text = formula.mid(1, formula.size() - 2).replace("\"\"", "\"");
                for (const auto &entry : text.split(','))
                    if (!entry.isEmpty())
                        rule.literals.append(entry);
                if (rule.literals.isEmpty())
                    continue;
            } else {
                auto m = source.match(formula);
                if (!m.hasMatch())
                    continue;
                auto name = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1).replace("''", "'");
                rule.sheet = name.isEmpty() ? sheet : sheets.value(name.toCaseFolded());
                rule.first = reference(m.captured(3));
                rule.last = m.captured(4).isEmpty() ? rule.first : reference(m.captured(4));
                if (rule.sheet.isEmpty() || rule.first.at.x() < 0 || rule.last.at.x() < 0)
                    continue;
            }
            rules.append(std::move(rule));
        }
    }
}

Array ValidationLists::choices(Worker &worker, int row, int column) const {
    QRect area;
    auto rule = match({column, row}, area);
    if (!rule)
        return {};
    if (!rule->literals.isEmpty())
        return rule->literals;
    const auto name = rule->sheet;
    Array result;
    // Always read current values, including formula results and unsaved edits.
    // Bounded batches prevent a range of long strings from exhausting memory.
    worker.run([&](Engine &engine) {
        int remaining = 1 << 20;
        bool vertical = area.width() == 1;
        int length = vertical ? area.height() : area.width();
        for (int i = 0; i < length; i += 128) {
            int n = qMin(128, length - i);
            auto first = address(area.y() + (vertical ? i : 0), area.x() + (vertical ? 0 : i));
            auto rows = engine.request({{"op", "range"}, {"sheet", name}, {"at", first},
                                        {"rows", vertical ? n : 1}, {"columns", vertical ? 1 : n}}).toArray();
            for (auto line : rows)
                for (auto cell : line.toArray()) {
                    auto v = cell.toObject().value("value");
                    if (v.isString()) {
                        auto text = v.toString();
                        if (text.isEmpty())
                            continue;
                        remaining -= text.size();
                        if (remaining < 0)
                            throw QString("Список значений слишком велик для показа.");
                    } else if (!v.isBool() && !v.isDouble())
                        continue;
                    result.append(v);
                }
        }
    });
    return result;
}
