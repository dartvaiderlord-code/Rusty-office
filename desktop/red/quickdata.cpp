#include "quickdata.h"
#include "conversion.h"
#include <zip.h>
#include <freexl.h>

namespace Red {
void Preview::put(int row, int col, const QString &value, int style) {
    if (value.isEmpty())
        return;
    if (row < 0 || row >= 1048576 || col < 0 || col >= 16384 || ++cells > 1000000)
        throw QString("Таблица слишком велика для быстрого просмотра.");
    auto &sheet = sheets.last();
    sheet.rows = qMax(row + 1, sheet.rows);
    sheet.columns = qMax(col + 1, sheet.columns);
    sheet.values.insert(Table::key(row, col), Cell{value, style});
    if (row < 100 && !sheet.widths.contains(col))
        sheet.widths.insert(col, qBound(118, 30 + value.size() * 9, 380));
}
void Preview::addSheet(QString name) {
    if (sheets.size() >= 512)
        throw QString("Больше 512 листов в документе.");
    Table table;
    table.name = name.left(100);
    sheets.append(table);
}
namespace {
void require(bool ok) {
    if (!ok)
        throw QString("Не удалось прочитать содержимое. Попробуйте печатный вид.");
}

QString decode(const QByteArray &data) {
    if (data.startsWith("\xff\xfe") || data.startsWith("\xfe\xff"))
        return QTextCodec::codecForName("UTF-16")->toUnicode(data);
    auto s = QString::fromUtf8(data);
    if (s.contains(QChar::ReplacementCharacter))
        s = QTextCodec::codecForName("Windows-1251")->toUnicode(data);
    require(!s.contains(QChar::Null));
    return s;
}

// Read only named parts in memory. All parts share a decompression budget.
class Archive {
    zip_t *archive = nullptr;
    qint64 budget = 128LL << 20;
    Q_DISABLE_COPY(Archive)
public:
    explicit Archive(const QByteArray &data) {
        auto src = zip_source_buffer_create(data.constData(), data.size(), 0, nullptr);
        require(src);
        archive = zip_open_from_source(src, ZIP_RDONLY, nullptr);
        if (!archive)
            zip_source_free(src);
        require(archive);
    }
    ~Archive() { zip_discard(archive); }
    QByteArray part(const QString &path, bool optional = false) {
        const auto key = path.toUtf8();
        zip_stat_t stat{};
        if (zip_stat(archive, key.constData(), 0, &stat) != 0) {
            if (optional)
                return {};
            require(false);
        }
        require(stat.size <= quint64(budget) && stat.size <= quint64(maxFile));
        budget -= stat.size;
        auto file = zip_fopen(archive, key.constData(), 0);
        require(file);
        QByteArray data(int(stat.size), Qt::Uninitialized);
        auto count = zip_fread(file, data.data(), data.size());
        const int error = zip_fclose(file);
        require(count == data.size() && !error);
        return data;
    }
};

class Xml : public QXmlStreamReader {
public:
    explicit Xml(const QByteArray &data) : QXmlStreamReader(data) { setEntityExpansionLimit(1024); }
    bool next() {
        if (atEnd()) {
            require(!hasError());
            return false;
        }
        readNext();
        require(!hasError() && !isDTD() && !isEntityReference());
        return true;
    }
    QString attr(const QString &name) const {
        for (auto a : attributes())
            if (a.name() == name)
                return a.value().toString();
        return {};
    }
    bool open(const char *n) const { return isStartElement() && name() == QLatin1String(n); }
    bool close(const char *n) const { return isEndElement() && name() == QLatin1String(n); }
};

QHash<QString, QString> relations(Archive &zip, const QString &name, const QString &base) {
    QHash<QString, QString> result;
    Xml rels(zip.part(base + "/_rels/" + name + ".xml.rels"));
    while (rels.next()) {
        if (!rels.open("Relationship") || rels.attr("TargetMode") == "External")
            continue;
        auto path = rels.attr("Target");
        path = QDir::cleanPath(path.startsWith('/') ? path.mid(1) : base + "/" + path);
        if (path.startsWith(base + "/"))
            result.insert(rels.attr("Id"), path);
    }
    return result;
}

QString number(QString value, int style, bool date1904) {
    bool ok;
    const auto n = value.toDouble(&ok);
    if (!ok || !std::isfinite(n))
        return value;
    switch (style) {
    case 1:
        return QString::number(n, 'f', 0);
    case 2:
    case 4:
        return QString::number(n, 'f', 2).replace('.', ',');
    case 9:
    case 10:
        return QString::number(n * 100, 'f', style == 9 ? 0 : 2).replace('.', ',') + " %";
    case 14:
    case 15:
    case 16:
    case 17:
    case 22:
        if (n >= 0 && n < 2957000) {
            const auto start = date1904 ? QDate(1904, 1, 1) : QDate(1899, 12, n < 60 ? 31 : 30);
            auto text = start.addDays(int(n)).toString("dd.MM.yyyy");
            if (style == 22)
                text += " " + QTime(0, 0).addSecs(qRound((n - int(n)) * 86400)).toString("hh:mm");
            return text;
        }
    }
    return value.replace('.', ',');
}

void readXlsx(Preview &out, Archive &zip) {
    auto paths = relations(zip, "workbook", "xl");
    QVector<QString> strings;
    auto shared = zip.part("xl/sharedStrings.xml", true);
    if (!shared.isEmpty()) {
        Xml xml(shared);
        while (xml.next()) {
            if (xml.open("si")) {
                require(strings.size() < 1000000);
                strings.append(QString());
            }
            if (xml.open("t") && !strings.isEmpty())
                strings.last() += xml.readElementText();
        }
    }
    // Keep a single shared style table, as in Green. Do not recalculate formulas.
    QVector<CellStyle> styles, fonts;
    QVector<QString> fills;
    auto styleData = zip.part("xl/styles.xml", true);
    if (!styleData.isEmpty()) {
        Xml xml(styleData);
        bool inFonts = false, inFills = false, inStyles = false;
        QSet<int> dates;
        while (xml.next()) {
            if (xml.open("numFmt")) {
                auto code = xml.attr("formatCode").toLower();
                if (code.contains('y') && code.contains('d'))
                    dates.insert(xml.attr("numFmtId").toInt());
            }
            if (xml.open("fonts"))
                inFonts = true;
            if (xml.close("fonts"))
                inFonts = false;
            if (xml.open("fills"))
                inFills = true;
            if (xml.close("fills"))
                inFills = false;
            if (xml.open("cellXfs"))
                inStyles = true;
            if (xml.close("cellXfs"))
                inStyles = false;
            if (inFonts) {
                if (xml.open("font"))
                    fonts.append(CellStyle{});
                if (fonts.isEmpty())
                    continue;
                if (xml.open("b"))
                    fonts.last().bold = xml.attr("val") != "0";
                if (xml.open("i"))
                    fonts.last().italic = xml.attr("val") != "0";
                if (xml.open("u"))
                    fonts.last().underline = xml.attr("val") != "none";
                if (xml.open("color"))
                    fonts.last().ink = xml.attr("rgb").right(6);
            }
            if (inFills) {
                if (xml.open("fill"))
                    fills.append(QString());
                if (xml.open("fgColor") && !fills.isEmpty())
                    fills.last() = xml.attr("rgb").right(6);
            }
            if (inStyles) {
                if (xml.open("xf")) {
                    CellStyle s = fonts.value(xml.attr("fontId").toInt());
                    s.fill = fills.value(xml.attr("fillId").toInt());
                    s.number = xml.attr("numFmtId").toInt();
                    if (dates.contains(s.number))
                        s.number = 14;
                    styles.append(s);
                }
                if (xml.open("alignment") && !styles.isEmpty())
                    styles.last().alignment = xml.attr("horizontal");
            }
            require(styles.size() + fonts.size() + fills.size() < 300000);
        }
    }
    Xml book(zip.part("xl/workbook.xml"));
    bool date1904 = false;
    while (book.next()) {
        if (book.open("workbookPr"))
            date1904 = book.attr("date1904") == "1" || book.attr("date1904") == "true";
        if (!book.open("sheet") || book.attr("state").contains("hidden", Qt::CaseInsensitive))
            continue;
        auto path = paths.value(book.attr("id"));
        if (!path.contains("/worksheets/"))
            continue;
        out.addSheet(book.attr("name"));
        out.sheets.last().styles = styles;
        Xml sheet(zip.part(path));
        int row = -1, col = -1;
        while (sheet.next()) {
            if (sheet.open("col")) {
                const auto n = sheet.attr("min").toInt(), end = sheet.attr("max").toInt();
                const auto w = sheet.attr("width").toDouble();
                if (n > 0 && end <= 16384 && end - n < 256 && w > 0 && w < 1024)
                    for (int i = n; i <= end; ++i)
                        out.sheets.last().widths[i - 1] = qBound(65, int(w * 8 + 16), 520);
            }
            if (sheet.open("row")) {
                row = sheet.attr("r").isEmpty() ? row + 1 : sheet.attr("r").toInt() - 1;
                col = -1;
            }
            if (!sheet.open("c"))
                continue;
            const auto ref = sheet.attr("r");
            if (!ref.isEmpty()) {
                int n = 0;
                for (auto ch : ref) {
                    if (!ch.isLetter())
                        break;
                    require(ch >= 'A' && ch <= 'Z' && n <= 16384);
                    n = n * 26 + ch.unicode() - 'A' + 1;
                }
                col = n - 1;
            } else
                ++col;
            const auto type = sheet.attr("t");
            int style = sheet.attr("s").toInt();
            QString value, formula;
            while (sheet.next() && !sheet.close("c")) {
                if (sheet.open("v") || sheet.open("t"))
                    value += sheet.readElementText();
                else if (sheet.open("f"))
                    formula = sheet.readElementText();
            }
            if (type == "s") {
                bool ok = false;
                int index = value.toInt(&ok);
                require(ok && index >= 0 && index < strings.size());
                value = strings[index];
            } else if (type == "b")
                value = value == "1" ? "ИСТИНА" : "ЛОЖЬ";
            else if (type.isEmpty() || type == "n")
                value = number(value, styles.value(style).number, date1904);
            if (value.isEmpty() && !formula.isEmpty())
                value = "=" + formula;
            out.put(row, col, value, style);
        }
    }
    require(!out.sheets.isEmpty());
}

void readXls(Preview &out, const QString &input) {
    const void *handle = nullptr;
    const int status = freexl_open(QFile::encodeName(input).constData(), &handle);
    std::unique_ptr<const void, decltype(&freexl_close)> guard(handle, freexl_close);
    require(status == FREEXL_OK);
    unsigned int count = 0;
    require(freexl_get_info(handle, FREEXL_BIFF_SHEET_COUNT, &count) == FREEXL_OK && count > 0 &&
            count <= 512);
    qint64 limit = 12000000;
    for (unsigned int i = 0; i < count; ++i) {
        const char *name = nullptr;
        require(freexl_get_worksheet_name(handle, i, &name) == FREEXL_OK);
        out.addSheet(QString::fromUtf8(name));
        require(freexl_select_active_worksheet(handle, i) == FREEXL_OK);
        unsigned rows = 0;
        unsigned short columns = 0;
        require(freexl_worksheet_dimensions(handle, &rows, &columns) == FREEXL_OK);
        limit -= qint64(rows) * columns;
        require(limit >= 0 && rows <= 65536 && columns <= 256);
        for (unsigned r = 0; r < rows; ++r)
            for (int c = 0; c < columns; ++c) {
                FreeXL_CellValue cell{};
                require(freexl_get_cell_value(handle, r, c, &cell) == FREEXL_OK);
                if (cell.type == FREEXL_CELL_INT)
                    out.put(r, c, QString::number(cell.value.int_value));
                else if (cell.type == FREEXL_CELL_DOUBLE)
                    out.put(r, c, QString::number(cell.value.double_value, 'g', 15).replace('.', ','));
                else if (cell.type >= FREEXL_CELL_TEXT && cell.type <= FREEXL_CELL_TIME)
                    out.put(r, c, QString::fromUtf8(cell.value.text_value));
            }
    }
}

void readCsv(Preview &out, QString text) {
    out.addSheet("CSV");
    const auto head = text.left(65536).section('\n', 0, 0);
    QChar separator = ',';
    for (auto c : QString(";\t"))
        if (head.count(c) > head.count(separator))
            separator = c;
    bool quoted = false;
    int row = 0, col = 0;
    QString cell;
    for (int i = 0; i < text.size(); ++i) {
        QChar c = text[i];
        if (c == '"' && (quoted || cell.isEmpty())) {
            if (quoted && i + 1 < text.size() && text[i + 1] == '"') {
                cell += '"';
                ++i;
            } else
                quoted = !quoted;
        } else if (!quoted && (c == separator || c == '\n' || c == '\r')) {
            out.put(row, col, cell);
            cell.clear();
            if (c == separator)
                ++col;
            else {
                if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
                    ++i;
                ++row;
                col = 0;
            }
        } else
            cell += c;
    }
    require(!quoted);
    out.put(row, col, cell);
}

QString paragraph(Xml &xml) {
    const QString tag = xml.name().toString();
    QString s;
    while (xml.next() && !(xml.isEndElement() && xml.name() == tag)) {
        if (xml.isCharacters())
            s += xml.text();
        if (xml.open("tab"))
            s += '\t';
        if (xml.open("line-break"))
            s += '\n';
        if (xml.open("s"))
            s += QString(qBound(1, xml.attr("c").toInt(), 256), ' ');
        require(s.size() <= 4 << 20);
    }
    return s;
}

void readOds(Preview &out, Archive &zip) {
    Xml xml(zip.part("content.xml"));
    while (xml.next()) {
        if (!xml.open("table"))
            continue;
        out.addSheet(xml.attr("name"));
        int row = 0;
        while (xml.next() && !xml.close("table")) {
            if (!xml.open("table-row"))
                continue;
            const int repeat = qMax(1, xml.attr("number-rows-repeated").toInt());
            require(repeat <= 1048576 - row);
            int col = 0;
            while (xml.next() && !xml.close("table-row")) {
                if (!xml.open("table-cell") && !xml.open("covered-table-cell"))
                    continue;
                const int span = qMax(1, xml.attr("number-columns-repeated").toInt());
                require(span <= 16384 - col);
                QString value, fallback = xml.attr("value");
                while (xml.next() && !xml.close("table-cell") && !xml.close("covered-table-cell")) {
                    if (xml.open("p")) {
                        if (!value.isEmpty())
                            value += '\n';
                        value += paragraph(xml);
                    }
                }
                if (value.isEmpty())
                    value = fallback;
                if (!value.isEmpty()) {
                    require(qint64(repeat) * span <= 1000000);
                    for (int i = 0; i < repeat; ++i)
                        for (int j = 0; j < span; ++j)
                            out.put(row + i, col + j, value);
                }
                col += span;
            }
            row += repeat;
        }
    }
    require(!out.sheets.isEmpty());
}

QString paragraphs(Archive &zip, const QString &path) {
    Xml xml(zip.part(path));
    QString text;
    while (xml.next()) {
        if (xml.open("p") || xml.open("h"))
            text += paragraph(xml) + "\n";
        require(text.size() <= 8 << 20);
    }
    return text;
}
QString slides(Archive &zip) {
    auto paths = relations(zip, "presentation", "ppt");
    Xml xml(zip.part("ppt/presentation.xml"));
    QString result;
    int n = 0;
    while (xml.next()) {
        if (!xml.open("sldId"))
            continue;
        QString id;
        for (auto attr : xml.attributes())
            if (attr.name() == "id" && !attr.prefix().isEmpty())
                id = attr.value().toString();
        auto path = paths.value(id);
        require(path.startsWith("ppt/slides/") && ++n <= 10000);
        const auto text = paragraphs(zip, path).trimmed();
        if (!text.isEmpty())
            result += QString("Слайд %1\n%2\n\n").arg(n).arg(text);
        require(result.size() <= 8 << 20);
    }
    return result;
}

QString extractText(const QString &dir, const QString &ext, const QString &file) {
    QString tool = "/usr/bin/catdoc";
    QStringList args = {"-w", "-d", "utf-8"};
    if (ext == "doc") {
        tool = "/usr/bin/wvWare";
        args = QStringList{"-1", "-x", "/usr/share/wv/wvText.xml", "-c", "utf-8"};
    }
    if (ext == "ppt") {
        tool = "/usr/bin/catppt";
        args = QStringList{"-d", "utf-8"};
    }
    args << file;
    QProcess proc;
    proc.setWorkingDirectory(dir);
    proc.setStandardErrorFile(QProcess::nullDevice());
    proc.setStandardInputFile(QProcess::nullDevice());
    proc.start(tool, args);
    require(proc.waitForStarted(3000));
    QElapsedTimer clock;
    clock.start();
    QByteArray data;
    while (proc.state() != QProcess::NotRunning) {
        proc.waitForReadyRead(100);
        data += proc.readAllStandardOutput();
        if (data.size() > 16 << 20 || clock.elapsed() > 20000) {
            proc.kill();
            proc.waitForFinished(2000);
            require(false);
        }
    }
    data += proc.readAllStandardOutput();
    require(proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0);
    return QString::fromUtf8(data).trimmed();
}
} // namespace

PreviewPtr readQuick(const QString &ext, const QByteArray &bytes) {
    auto result = std::make_shared<Preview>();
    if (ext == "csv")
        readCsv(*result, decode(bytes));
    else if (ext == "txt")
        result->text = decode(bytes);
    else if (ext == "doc" || ext == "ppt" || ext == "rtf" || ext == "xls") {
        if (ext == "rtf")
            require(bytes.trimmed().startsWith("{\\rtf"));
        else
            require(bytes.startsWith(QByteArray::fromHex("d0cf11e0a1b11ae1")));
        QTemporaryDir dir(QDir::tempPath() + "/red-read-XXXXXX");
        const auto file = dir.filePath("source." + ext);
        require(dir.isValid() && writePrivate(file, bytes));
        if (ext == "xls")
            readXls(*result, file);
        else if (ext == "ppt") {
            result->text = readBinarySlides(bytes);
            if (result->text.isEmpty())
                result->text = extractText(dir.path(), ext, file);
        } else
            result->text = extractText(dir.path(), ext, file);
    } else {
        Archive zip(bytes);
        if (ext == "odt")
            result->text = paragraphs(zip, "content.xml");
        else if (ext == "ods")
            readOds(*result, zip);
        else if (ext == "pptx")
            result->text = slides(zip);
        else
            readXlsx(*result, zip);
    }
    if (result->sheets.isEmpty())
        require(!result->text.trimmed().isEmpty() && result->text.size() <= 8 << 20);
    return result;
}
} // namespace Red
