#include "formula_input.h"
#include "sheet.h"
#include "clipboard.h"
#include "format.h"

QString columnName(int col) {
    QString name;
    for (int n = col + 1; n; n = (n - 1) / 26)
        name.prepend(QChar('A' + (n - 1) % 26));
    return name;
}
QString address(int r, int c) { return columnName(c) + QString::number(r + 1); }
QPoint position(QString input) {
    static const QRegularExpression pattern("^([A-Z]{1,3})([1-9][0-9]{0,6})$");
    auto match = pattern.match(input.trimmed().remove('$').toUpper());
    if (!match.hasMatch())
        return {-1, -1};
    int c = 0;
    for (auto ch : match.captured(1))
        c = c * 26 + ch.unicode() - 'A' + 1;
    auto r = match.captured(2).toInt();
    return c <= Columns && r <= Rows ? QPoint(c - 1, r - 1) : QPoint(-1, -1);
}

QJsonValue parseValue(QString text) {
    if (text.isEmpty())
        return QJsonValue::Null;
    if (text.startsWith('\''))
        return text.mid(1);
    if (text.startsWith('='))
        return Obj{{"formula", invariantFormula(text)}};
    if (text.toUpper() == "TRUE" || text.toUpper() == "ИСТИНА")
        return true;
    if (text.toUpper() == "FALSE" || text.toUpper() == "ЛОЖЬ")
        return false;
    static const QRegularExpression number("^[+-]?(?:0|[1-9][0-9]*)(?:[.,][0-9]+)?(?:[eE][+-]?[0-9]+)?$");
    if (number.match(text).hasMatch()) {
        bool ok;
        auto value = QString(text).replace(',', '.').toDouble(&ok);
        if (ok && std::isfinite(value) && text.size() <= 15)
            return value;
    }
    return text;
}

QString worksheetPath(const Package &zip, const QString &sheet) {
    QXmlStreamReader book(zip.part("xl/workbook.xml", 8 << 20));
    QString id;
    while (!book.atEnd()) {
        book.readNext();
        if (book.isStartElement() && book.name() == "sheet" && book.attributes().value("name") == sheet)
            for (auto attr : book.attributes())
                if (attr.name() == "id")
                    id = attr.value().toString();
    }
    QXmlStreamReader rels(zip.part("xl/_rels/workbook.xml.rels", 8 << 20));
    while (!rels.atEnd() && !id.isEmpty()) {
        rels.readNext();
        auto attrs = rels.attributes();
        if (rels.isStartElement() && attrs.value("Id") == id && attrs.value("TargetMode") != "External") {
            auto path = attrs.value("Target").toString();
            return QDir::cleanPath(path.startsWith('/') ? path.mid(1) : "xl/" + path);
        }
    }
    return {};
}

// Keep a direct style separate from conditional paint overrides.
static QVector<Obj> cellStyles(const QByteArray &xml, const WorkbookColors &colors,
                               QVector<Borders::Cell> &borders, QSet<int> &explicitInk) {
    QVector<Obj> fonts, styles;
    QVector<Borders::Cell> definitions;
    QVector<int> baseBorders;
    bool hasLines = false;
    borders.clear();
    explicitInk.clear();
    QSet<int> coloredFonts;
    QVector<QString> fills;
    QHash<int, QString> numberFormats;
    QXmlStreamReader reader(xml);
    QString section;
    while (!reader.atEnd()) {
        reader.readNext();
        auto name = reader.name();
        if (reader.isEndElement() && name == section)
            section.clear();
        if (!reader.isStartElement())
            continue;
        auto attrs = reader.attributes();
        auto color = (name == "color" || name == "fgColor") ? colors.resolve(attrs) : QString();
        if (name == "fonts" || name == "fills" || name == "cellXfs" || name == "numFmts" ||
            name == "borders" || name == "cellStyleXfs")
            section = name.toString();
        if (section == "numFmts" && name == "numFmt") {
            bool ok;
            auto id = attrs.value("numFmtId").toInt(&ok);
            if (ok && attrs.hasAttribute("formatCode"))
                numberFormats.insert(id, attrs.value("formatCode").toString());
        } else if (section == "fonts") {
            if (name == "font")
                fonts.push_back(Obj{});
            if (fonts.isEmpty())
                continue;
            auto &font = fonts.last();
            if (name == "b")
                font["bold"] = attrs.value("val") != "0";
            if (name == "i")
                font["italic"] = attrs.value("val") != "0";
            if (name == "u")
                font["underline"] = attrs.value("val") != "none";
            if (name == "strike")
                font["strike"] = attrs.value("val") != "0";
            if (name == "name")
                font["family"] = attrs.value("val").toString();
            if (name == "sz")
                font["points"] = attrs.value("val").toDouble();
            if (name == "color" && color.size() == 6) {
                font["color"] = color;
                if (attrs.hasAttribute("rgb") || attrs.hasAttribute("indexed"))
                    coloredFonts.insert(fonts.size() - 1);
            }
        } else if (section == "fills") {
            if (name == "fill")
                fills.push_back(QString());
            if (name == "fgColor" && !fills.isEmpty() && color.size() == 6)
                fills.last() = color;
        } else if (section == "borders" && name == "border") {
            definitions.append(Borders::read(reader, colors));
        } else if (section == "cellStyleXfs" && name == "xf") {
            baseBorders.append(attrs.value("borderId").toInt());
        } else if (section == "cellXfs") {
            if (name == "xf") {
                int border = baseBorders.value(attrs.value("xfId").toInt());
                const auto apply = attrs.value("applyBorder");
                if (attrs.hasAttribute("borderId") && apply != "0" && apply != "false")
                    border = attrs.value("borderId").toInt();
                const auto lines = definitions.value(border);
                borders.append(lines);
                for (auto line : lines)
                    hasLines |= bool(line);
                const int fontId = attrs.value("fontId").toInt();
                Obj fmt = fonts.value(fontId);
                if (fontId > 0 && coloredFonts.contains(fontId))
                    explicitInk.insert(styles.size());
                auto fill = fills.value(attrs.value("fillId").toInt());
                if (!fill.isEmpty())
                    fmt["fill"] = fill;
                int num = attrs.value("numFmtId").toInt();
                if (numberFormats.contains(num))
                    fmt["number_format_code"] = numberFormats.value(num);
                else if (num >= 0 && num < 164)
                    fmt["number_format"] = num;
                styles.append(fmt);
            }
            if (name == "alignment" && !styles.isEmpty()) {
                styles.last()["wrap"] = attrs.value("wrapText") == "1";
                for (QString key : {"horizontal", "vertical"})
                    if (attrs.hasAttribute(key))
                        styles.last()[key] = attrs.value(key).toString();
                int angle = attrs.value("textRotation").toInt();
                if (angle > 0 && angle <= 180)
                    styles.last()["rotation"] = angle > 90 ? 90 - angle : angle;
            }
        }
    }
    if (!hasLines)
        borders.clear();
    return styles;
}

static quint64 key(int r, int c) { return quint64(r) * Columns + c; }

void Sheet::read(Engine &engine, const QString &sheet) {
    name = sheet;
    layout = engine.request({{"op", "layout"}, {"sheet", sheet}}).toObject();
    Package zip(engine.output("original"));
    auto styles = zip.part("xl/styles.xml", 16 << 20);
    QByteArray theme;
    try {
        theme = zip.part("xl/theme/theme1.xml", 2 << 20);
    } catch (const QString &) {
        // An optional theme should not prevent editing a worksheet.
    }
    const WorkbookColors palette(theme);
    styleDigest = QString::fromLatin1(QCryptographicHash::hash(styles, QCryptographicHash::Sha256).toHex());
    formats = cellStyles(styles, palette, borders, explicitInk);
    tables.read(layout["tables"].toArray(), styles, palette, layout["rows"].toArray());
    ids.clear();
    rowStyles.clear();
    columnStyles.clear();
    auto worksheet = zip.part(worksheetPath(zip, sheet), 128 << 20);
    pictures.clear();
    incompletePictures = false;
    if (worksheet.contains("drawing"))
        readPictures(engine, zip);
    lists.read(worksheet, zip, name);
    conditions.read(worksheet, styles, palette);
    try {
        conditions.summarize(worksheet, &engine, name);
    } catch (const QString &) {
        conditions.summarize({}, nullptr, name);
    }
    if (formats.size() < 2)
        return;
    QXmlStreamReader cells(worksheet);
    while (!cells.atEnd()) {
        cells.readNext();
        if (!cells.isStartElement())
            continue;
        const auto element = cells.name();
        if (element != "row" && element != "col" && element != "c")
            continue;
        const auto attrs = cells.attributes();
        if (element == "col") {
            if (!attrs.hasAttribute("style"))
                continue;
            const int first = attrs.value("min").toInt(), last = attrs.value("max").toInt();
            const int id = attrs.value("style").toInt();
            if (first < 1 || last < first || last > Columns || id < 0 || id >= formats.size())
                continue;
            if (columnStyles.isEmpty())
                columnStyles.fill(0, Columns);
            std::fill(columnStyles.begin() + first - 1, columnStyles.begin() + last, id);
            continue;
        }
        if (!attrs.hasAttribute("s"))
            continue;
        const int id = attrs.value("s").toInt();
        if (id < 0 || id >= formats.size())
            continue;
        if (element == "row") {
            const int r = attrs.value("r").toInt();
            const auto custom = attrs.value("customFormat");
            if (r >= 1 && r <= Rows && custom != "0" && custom != "false")
                rowStyles.insert(r - 1, id);
        } else {
            auto pos = position(attrs.value("r").toString());
            if (pos.x() >= 0)
                ids.insert(key(pos.y(), pos.x()), id);
        }
    }
}
void Sheet::refreshScales(Engine &engine) {
    if (!conditions.needsSummary())
        return;
    try {
        Package zip(engine.output("original"));
        conditions.summarize(zip.part(worksheetPath(zip, name), 128 << 20), &engine, name);
    } catch (const QString &) {
        conditions.summarize({}, nullptr, name);
    }
}

int Sheet::styleId(int r, int c) const {
    auto cell = ids.constFind(key(r, c));
    if (cell != ids.cend())
        return cell.value();
    return rowStyles.value(r, columnStyles.value(c));
}

Obj Sheet::format(int r, int c) const { return formats.value(styleId(r, c)); }

Obj Sheet::stylePreset(int r, int c) const {
    // Presets are local settings and have to work across workbooks. Store
    // resolved colors and patterns, never workbook-specific border IDs.
    Obj result = format(r, c);
    const auto &lines = border(r, c);
    Obj edges;
    for (auto side : {Borders::Left, Borders::Right, Borders::Top, Borders::Bottom, Borders::Up, Borders::Down})
        if (lines[side])
            edges[Borders::key(side)] = lines[side].json();
    if (!edges.isEmpty())
        result["edges"] = edges;
    return result;
}

const Borders::Cell &Sheet::border(int r, int c) const {
    static const Borders::Cell none{};
    if (borders.isEmpty() || r < 0 || c < 0 || c >= Columns || r >= Rows)
        return none;
    const int style = styleId(r, c);
    return style >= 0 && style < borders.size() ? borders.at(style) : none;
}

Obj Cells::cell(int r, int c) const {
    if (r < 0 || c < 0 || r >= Rows || c >= Columns || sheet.name.isEmpty())
        return {};
    constexpr int height = 48, width = 12;
    int top = r - r % height, left = c - c % width;
    auto id = key(top, left);
    auto block = cache.object(id);
    if (!block) {
        if (worker.busy() || readError)
            return {};
        Array rows;
        const Obj args{{"op", "range"},
                       {"sheet", sheet.name},
                       {"at", address(top, left)},
                       {"rows", qMin(height, Rows - top)},
                       {"columns", qMin(width, Columns - left)}};
        try {
            worker.run([&](Engine &e) { rows = e.request(args).toArray(); }, false);
        } catch (const QString &error) {
            readError = true;
            report(error);
            return {};
        }
        block = new Array(rows);
        cache.insert(id, block);
    }
    return block->at(r - top).toArray().at(c - left).toObject();
}

static QString display(QJsonValue v, const Obj &style = {}, bool date1904 = false) {
    if (v.isBool())
        return v.toBool() ? "ИСТИНА" : "ЛОЖЬ";
    if (v.isObject())
        return v.toObject()["error"].toString();
    if (!v.isDouble())
        return v.toString();
    return NumberFormat::display(v.toDouble(), style, date1904);
}
QVariant Cells::headerData(int section, Qt::Orientation orientation, int role) const {
    if (role != Qt::DisplayRole)
        return {};
    return orientation == Qt::Vertical ? QString::number(section + 1) : columnName(section);
}
QVariant Cells::data(const QModelIndex &idx, int role) const {
    if (!idx.isValid())
        return {};
    auto fmt = sheet.displayedFormat(idx.row(), idx.column());
    if (!sheet.conditions.empty() &&
        (role == Qt::FontRole || role == Qt::ForegroundRole || role == Qt::BackgroundRole ||
         role == Qt::DisplayRole)) {
        auto id = key(idx.row(), idx.column());
        auto overrides = conditionalCache.object(id);
        if (!overrides && !worker.busy() && !readError) {
            auto value = cell(idx.row(), idx.column()).value("value");
            auto changes = sheet.conditions.evaluate(idx.row(), idx.column(), value, [this](int r, int c) {
                return cell(r, c).value("value");
            });
            overrides = new Obj(std::move(changes));
            conditionalCache.insert(id, overrides);
        }
        if (overrides)
            for (auto it = overrides->constBegin(); it != overrides->constEnd(); ++it)
                fmt.insert(it.key(), it.value());
    }
    if (role == Qt::FontRole)
        return displayFont(fmt, zoom);
    if (role == Qt::BackgroundRole && fmt.contains("_bar"))
        return ConditionalFormats::bar(fmt);
    if (role == Qt::BackgroundRole && fmt.contains("fill"))
        return QColor("#" + fmt["fill"].toString());
    if (role == Qt::ForegroundRole && fmt.contains("color"))
        return QColor("#" + fmt["color"].toString());
    if (role != Qt::DisplayRole && role != Qt::EditRole && role != Qt::TextAlignmentRole &&
        role != Qt::ToolTipRole)
        return {};
    auto item = cell(idx.row(), idx.column());
    auto value = item["value"];
    if (role == Qt::TextAlignmentRole) {
        auto h = fmt["horizontal"], v = fmt["vertical"];
        auto horizontal = h == "center"                      ? Qt::AlignHCenter
                          : h == "left"                      ? Qt::AlignLeft
                          : h == "right" || value.isDouble() ? Qt::AlignRight
                                                             : Qt::AlignLeft;
        auto vertical = v == "top" ? Qt::AlignTop : v == "bottom" ? Qt::AlignBottom : Qt::AlignVCenter;
        return int(horizontal | vertical);
    }
    if (role == Qt::ToolTipRole)
        return item["formula"].toString();
    if (role == Qt::EditRole) {
        if (item["formula"].isString())
            return item["formula"].toString();
        if (value.isString() && parseValue(value.toString()) != value)
            return "'" + value.toString();
        return display(value);
    }
    if (showFormulas && item["formula"].isString())
        return item["formula"].toString();
    if (fmt["_hide"].toBool())
        return QString();
    return display(value, fmt, sheet.layout["date1904"].toBool());
}
Qt::ItemFlags Cells::flags(const QModelIndex &idx) const {
    auto result = QAbstractTableModel::flags(idx);
    if (idx.isValid() && !locked && !readError)
        result |= Qt::ItemIsEditable;
    return result;
}
QFont Cells::displayFont(const Obj &fmt, int zoom) {
    QFont font(fmt["family"].toString("Liberation Sans"));
    font.setStrikeOut(fmt["strike"].toBool());
    font.setPointSizeF(qBound(4., fmt["points"].toDouble(11) * zoom / 100., 200.));
    font.setBold(fmt["bold"].toBool());
    font.setItalic(fmt["italic"].toBool());
    font.setUnderline(fmt["underline"].toBool());
    return font;
}
QJsonValue Cells::inputValue(const QModelIndex &idx, const QString &text) const {
    const auto style = sheet.displayedFormat(idx.row(), idx.column());
    auto parsed = NumberFormat::parseInput(text, style, sheet.layout["date1904"].toBool());
    if (parsed.isUndefined()) {
        if (style["number_format"].toInt() == 49 && !text.isEmpty())
            parsed = text.startsWith('\'') ? text.mid(1) : text;
        else
            parsed = parseValue(text);
    }
    return parsed;
}
bool Cells::setData(const QModelIndex &idx, const QVariant &v, int role) {
    if (role != Qt::EditRole || !(flags(idx) & Qt::ItemIsEditable))
        return false;
    if (v.toString() == data(idx, role).toString())
        return true;
    const auto parsed = inputValue(idx, v.toString());
    return write(idx.row(), idx.column(), Array{Array{parsed}});
}
void Cells::invalidate() {
    cache.clear();
    conditionalCache.clear();
    readError = false;
    emit dataChanged(index(0, 0), index(Rows - 1, Columns - 1));
}

// One rectangular HTML table. Only direct formatting is mapped. A string
// beginning with '=' in HTML never becomes an executable formula.
Obj htmlCells(const QString &html, bool textOnly, bool omitFormatting) {
    if (!html.contains("<table", Qt::CaseInsensitive))
        return {};
    ClipboardDocument document;
    if (!document.load(html))
        return {};
    auto frames = document.rootFrame()->childFrames();
    if (frames.size() != 1)
        return {};
    auto table = qobject_cast<QTextTable *>(frames.first());
    if (!table || !table->childFrames().isEmpty() || qint64(table->rows()) * table->columns() > 100000)
        return {};
    Array values, ids;
    Obj palette;
    QHash<QByteArray, int> styles;
    for (int r = 0; r < table->rows(); ++r) {
        Array row, formats;
        for (int c = 0; c < table->columns(); ++c) {
            auto cell = table->cellAt(r, c);
            if (cell.rowSpan() != 1 || cell.columnSpan() != 1)
                return {};
            auto text = cell.firstCursorPosition();
            auto first = text.block().begin();
            auto font = first.atEnd() ? text.charFormat() : first.fragment().charFormat();
            auto align = text.blockFormat().alignment();
            text.setPosition(cell.lastPosition(), QTextCursor::KeepAnchor);
            auto plain = text.selectedText()
                             .replace(QChar::ParagraphSeparator, '\n')
                             .replace(QChar::LineSeparator, '\n')
                             .remove(QChar::ObjectReplacementCharacter);
            auto value = parseValue(plain);
            if (!plain.isEmpty() && (textOnly || value.isObject() || value.isString()))
                value = plain;
            row.append(value);
            if (omitFormatting)
                continue;
            Obj style{{"bold", font.fontWeight() >= QFont::Bold},
                      {"italic", font.fontItalic()},
                      {"underline", font.fontUnderline()},
                      {"strike", font.fontStrikeOut()}};
            if (!font.fontFamily().isEmpty() && font.fontFamily().size() <= 100)
                style["family"] = font.fontFamily();
            double points = font.fontPointSize();
            if (points <= 0)
                points = font.intProperty(QTextFormat::FontPixelSize) * .75;
            if (points >= 1 && points <= 409)
                style["points"] = points;
            if (font.foreground().style() == Qt::SolidPattern)
                style["color"] = font.foreground().color().name().mid(1);
            auto fill = cell.format().background();
            if (fill.style() != Qt::SolidPattern)
                fill = font.background();
            if (fill.style() == Qt::SolidPattern)
                style["fill"] = fill.color().name().mid(1);
            if (align & Qt::AlignHCenter)
                style["horizontal"] = "center";
            if (align & Qt::AlignRight)
                style["horizontal"] = "right";
            auto key = QJsonDocument(style).toJson(QJsonDocument::Compact);
            if (!styles.contains(key)) {
                if (styles.size() >= 128)
                    return {};
                int id = styles.size();
                styles.insert(key, id);
                palette[QString::number(id)] = style;
            }
            formats.append(styles.value(key));
        }
        values.append(row);
        ids.append(formats);
    }
    if (omitFormatting)
        return {{"values", values}};
    return {{"values", values}, {"formatting", Obj{{"ids", ids}, {"digest", "html"}, {"palette", palette}}}};
}
