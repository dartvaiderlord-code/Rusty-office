#pragma once
#include "formula_catalog.h"

// Excel stores invariant function names and separators in XLSX. Normalize only
// text entered by a user, never formulas read from an existing package.
inline QString invariantFormula(const QString &input) {
    const auto &names = Functions::translations();
    // These functions require the compatibility prefix in stored formulas.
    // Normalize only call tokens, preserving names, strings and sheet references.
    static const QSet<QString> future{
        "XLOOKUP", "XMATCH", "IFS", "SWITCH", "MAXIFS", "MINIFS", "LET", "TEXTJOIN",
        "CONCAT", "TEXTBEFORE", "TEXTAFTER", "IFNA", "STDEV.S", "VAR.S", "XOR",
        "ISFORMULA", "FORMULATEXT", "DAYS", "ISOWEEKNUM", "UNICHAR", "UNICODE",
        "AGGREGATE", "RANK.EQ", "PERCENTILE.INC"
    };
    QString out;
    out.reserve(input.size());
    QVector<int> decimals;
    bool translated = false, function = false, semicolon = false;
    auto part = [](QChar c) { return c.isLetterOrNumber() || c == '_' || c == '.' || c == '$'; };
    for (int i = 0; i < input.size();) {
        int start = i;
        QChar ch = input.at(i++);
        if (ch == '"' || ch == '\'') {
            while (i < input.size()) {
                if (input.at(i++) != ch)
                    continue;
                if (i == input.size() || input.at(i) != ch)
                    break;
                ++i;
            }
            out += input.mid(start, i - start);
        } else if (ch == '[' || ch == '{') {
            // Leave structured references, workbook names and existing array
            // constants intact, including row separators and quoted strings.
            int depth = 1;
            const QChar end = ch == '[' ? ']' : '}';
            bool literal = false;
            while (depth && i < input.size()) {
                auto c = input.at(i++);
                if (ch == '{' && c == '"')
                    literal = !literal;
                if (ch == '[' && c == '\'' && i < input.size())
                    ++i;
                else if (!literal)
                    depth += int(c == ch) - int(c == end);
            }
            out += input.mid(start, i - start);
        } else if (ch.isLetter() || ch == '_' || ch == '$') {
            while (i < input.size() && part(input.at(i)))
                ++i;
            auto token = input.mid(start, i - start);
            auto key = token.toUpper();
            bool call = i < input.size() && input.at(i) == '(';
            bool boolean = (key == "ИСТИНА" || key == "ЛОЖЬ") &&
                           (i == input.size() || (input.at(i) != '!' && input.at(i) != '['));
            function |= call;
            if ((call || boolean) && names.contains(key)) {
                translated = true;
                const auto canonical = names.value(key);
                if (future.contains(canonical))
                    out += "_xlfn.";
                out += canonical;
            } else if (call && future.contains(key)) {
                out += "_xlfn." + key;
            } else {
                out += token;
            }
        } else if (ch == ';') {
            semicolon = true;
            out += ',';
        } else if (ch.isDigit()) {
            while (i < input.size() && input.at(i).isDigit())
                ++i;
            out += input.mid(start, i - start);
            if (i + 1 < input.size() && input.at(i) == ',' && input.at(i + 1).isDigit() &&
                (start == 0 || !part(input.at(start - 1))))
                decimals.append(out.size());
        } else {
            out += ch;
        }
    }
    if (semicolon || translated || !function)
        for (int index : decimals)
            out[index] = '.';
    return out;
}
