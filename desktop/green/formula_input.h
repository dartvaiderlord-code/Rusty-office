#pragma once
#include <QtCore>

// Excel stores invariant function names and separators in XLSX. Normalize only
// text entered by a user, never formulas read from an existing package.
inline QString invariantFormula(const QString &input) {
    static const QHash<QString, QString> names{
        {"СУММ", "SUM"}, {"СРЗНАЧ", "AVERAGE"}, {"МИН", "MIN"}, {"МАКС", "MAX"},
        {"СЧЁТ", "COUNT"}, {"СЧЕТ", "COUNT"}, {"СЧЁТЗ", "COUNTA"}, {"СЧЕТЗ", "COUNTA"},
        {"СЧИТАТЬПУСТОТЫ", "COUNTBLANK"}, {"СЧЁТЕСЛИ", "COUNTIF"}, {"СЧЕТЕСЛИ", "COUNTIF"},
        {"СЧЁТЕСЛИМН", "COUNTIFS"}, {"СЧЕТЕСЛИМН", "COUNTIFS"}, {"СУММЕСЛИ", "SUMIF"},
        {"СУММЕСЛИМН", "SUMIFS"}, {"СРЗНАЧЕСЛИ", "AVERAGEIF"}, {"СРЗНАЧЕСЛИМН", "AVERAGEIFS"},
        {"СУММПРОИЗВ", "SUMPRODUCT"}, {"ПРОИЗВЕД", "PRODUCT"}, {"ПРОМЕЖУТОЧНЫЕ.ИТОГИ", "SUBTOTAL"},
        {"ЕСЛИ", "IF"}, {"ЕСЛИОШИБКА", "IFERROR"}, {"И", "AND"}, {"ИЛИ", "OR"}, {"НЕ", "NOT"},
        {"ИСТИНА", "TRUE"}, {"ЛОЖЬ", "FALSE"}, {"ЕПУСТО", "ISBLANK"}, {"ЕЧИСЛО", "ISNUMBER"},
        {"ЕТЕКСТ", "ISTEXT"}, {"ЕОШИБКА", "ISERROR"}, {"ЕНД", "ISNA"}, {"НД", "NA"},
        {"ВПР", "VLOOKUP"}, {"ГПР", "HLOOKUP"}, {"ПРОСМОТР", "LOOKUP"}, {"ИНДЕКС", "INDEX"},
        {"ПОИСКПОЗ", "MATCH"}, {"ВЫБОР", "CHOOSE"}, {"АДРЕС", "ADDRESS"}, {"СМЕЩ", "OFFSET"},
        {"ДВССЫЛ", "INDIRECT"}, {"СТРОКА", "ROW"}, {"СТОЛБЕЦ", "COLUMN"}, {"ЧСТРОК", "ROWS"},
        {"ЧИСЛСТОЛБ", "COLUMNS"}, {"ТРАНСП", "TRANSPOSE"}, {"ОКРУГЛ", "ROUND"},
        {"ОКРУГЛВВЕРХ", "ROUNDUP"}, {"ОКРУГЛВНИЗ", "ROUNDDOWN"}, {"ЦЕЛОЕ", "INT"},
        {"ОТБР", "TRUNC"}, {"ОСТАТ", "MOD"}, {"КОРЕНЬ", "SQRT"}, {"СТЕПЕНЬ", "POWER"},
        {"ЗНАК", "SIGN"}, {"ПИ", "PI"}, {"СЛЧИС", "RAND"}, {"СЛУЧМЕЖДУ", "RANDBETWEEN"},
        {"МЕДИАНА", "MEDIAN"}, {"НАИБОЛЬШИЙ", "LARGE"}, {"НАИМЕНЬШИЙ", "SMALL"},
        {"РАНГ", "RANK"}, {"СТАНДОТКЛОН", "STDEV"}, {"ДИСП", "VAR"},
        {"СЕГОДНЯ", "TODAY"}, {"ТДАТА", "NOW"}, {"ДАТА", "DATE"}, {"ВРЕМЯ", "TIME"},
        {"ГОД", "YEAR"}, {"МЕСЯЦ", "MONTH"}, {"ДЕНЬ", "DAY"}, {"ДЕНЬНЕД", "WEEKDAY"},
        {"ЧАС", "HOUR"}, {"МИНУТЫ", "MINUTE"}, {"СЕКУНДЫ", "SECOND"}, {"ДАТАЗНАЧ", "DATEVALUE"},
        {"КОНМЕСЯЦА", "EOMONTH"}, {"ДАТАМЕС", "EDATE"}, {"ЧИСТРАБДНИ", "NETWORKDAYS"},
        {"РАБДЕНЬ", "WORKDAY"}, {"ТЕКСТ", "TEXT"}, {"ДЛСТР", "LEN"}, {"ЛЕВСИМВ", "LEFT"},
        {"ПРАВСИМВ", "RIGHT"}, {"ПСТР", "MID"}, {"СЦЕПИТЬ", "CONCATENATE"}, {"ПОИСК", "SEARCH"},
        {"НАЙТИ", "FIND"}, {"ПРОПИСН", "UPPER"}, {"СТРОЧН", "LOWER"}, {"ПРОПНАЧ", "PROPER"},
        {"ПОДСТАВИТЬ", "SUBSTITUTE"}, {"ЗАМЕНИТЬ", "REPLACE"}, {"СЖПРОБЕЛЫ", "TRIM"},
        {"ЗНАЧЕН", "VALUE"}, {"ПОВТОР", "REPT"}, {"СОВПАД", "EXACT"}, {"СИМВОЛ", "CHAR"},
        {"ПЛТ", "PMT"}, {"БС", "FV"}, {"ПС", "PV"}, {"ЧПС", "NPV"}, {"ВСД", "IRR"},
        {"КПЕР", "NPER"}, {"СТАВКА", "RATE"}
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
                out += names.value(key);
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
