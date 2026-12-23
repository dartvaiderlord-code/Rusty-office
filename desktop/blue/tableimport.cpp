#include "tableimport.h"
#include "wordstyles.h"

namespace blueTable {
namespace {
constexpr double twipsPerCm = 1440. / 2.54;
constexpr int cellLimit = 100000;

QString attr(const QXmlStreamReader &xml, const char *name) {
    return xml.attributes().value(xml.namespaceUri().toString(), name).toString();
}

bool enabled(const QString &value) {
    return value != "0" && value != "false" && value != "off" && value != "none";
}

// All objects merged here have fixed, shallow shapes that we construct
// ourselves. A layer may override just one side of a border or margin.
Obj overlay(Obj base, const Obj &direct) {
    for (auto it = direct.begin(); it != direct.end(); ++it) {
        auto old = base.value(it.key());
        if (it.value().isObject() && old.isObject() && !it.value().toObject().contains("style"))
            base.insert(it.key(), overlay(old.toObject(), it.value().toObject()));
        else
            base.insert(it.key(), it.value());
    }
    return base;
}

double fromTwips(const QString &value, double maximum = 55.) {
    // Word also accepts universal measures in Strict documents.
    static const QRegularExpression dimension("^(-?[0-9]+(?:[.][0-9]+)?)(mm|cm|in|pt|pc|pi)?$");
    auto match = dimension.match(value);
    if (!match.hasMatch())
        return 0.;
    const auto unit = match.captured(2);
    double amount = match.captured(1).toDouble();
    if (unit == "mm")
        amount /= 10.;
    else if (unit == "in")
        amount *= 2.54;
    else if (unit == "pt")
        amount *= 2.54 / 72.;
    else if (unit == "pc" || unit == "pi")
        amount *= 2.54 / 6.;
    else if (unit != "cm")
        amount /= twipsPerCm;
    return qBound(0., amount, maximum);
}

QString rgb(const QXmlStreamReader &xml, const WordStyles &styles, bool fill) {
    auto fallback = attr(xml, fill ? "fill" : "color");
    auto themed = styles.themeColor(attr(xml, fill ? "themeFill" : "themeColor"));
    QColor color("#" + themed);
    if (themed.size() != 6 || !color.isValid()) {
        if (fallback.size() == 6 && QColor("#" + fallback).isValid())
            return fallback.toUpper();
        return fill ? QString() : QString("000000");
    }
    // Shading and tinting affect luminosity in HSL, not each component.
    bool hasShade = false, hasTint = false;
    auto shade = attr(xml, fill ? "themeFillShade" : "themeShade").toUInt(&hasShade, 16);
    auto tint = attr(xml, fill ? "themeFillTint" : "themeTint").toUInt(&hasTint, 16);
    auto lightness = color.lightnessF();
    if (hasShade && shade <= 255)
        lightness *= shade / 255.;
    if (hasTint && tint <= 255)
        lightness = 1. - (1. - lightness) * tint / 255.;
    color.setHslF(color.hslHueF(), color.hslSaturationF(), lightness);
    return color.name().mid(1).toUpper();
}

Obj line(const QXmlStreamReader &xml, const WordStyles &styles) {
    auto kind = attr(xml, "val");
    if (kind == "nil" || kind == "none" || kind.isEmpty())
        return borderLine("none");
    if (kind == "dashSmallGap" || kind == "dashDotStroked" || kind == "dotDash" || kind == "dotDotDash")
        kind = "dashed";
    else if (kind == "triple" || kind == "doubleWave" || kind.startsWith("thinThick") ||
             kind.startsWith("thickThin"))
        kind = "double";
    else if (kind != "double" && kind != "dotted" && kind != "dashed")
        kind = "single";
    const auto eighths = attr(xml, "sz").toInt();
    return {{"style", kind}, {"color", rgb(xml, styles, false)},
            {"width_pt", eighths > 0 ? qBound(.25, eighths / 8., 6.) : .5}};
}

QString side(QString key) {
    if (key == "insideH")
        return "inside_h";
    if (key == "insideV")
        return "inside_v";
    if (key == "start")
        return "left";
    if (key == "end")
        return "right";
    return key;
}

int look(const QXmlStreamReader &xml) {
    bool ok;
    int mask = attr(xml, "val").toInt(&ok, 16);
    if (!ok)
        mask = 0x04A0;
    int bit = 0x20;
    for (auto key : {"firstRow", "lastRow", "firstColumn", "lastColumn", "noHBand", "noVBand"}) {
        auto flag = attr(xml, key);
        if (!flag.isEmpty())
            mask = enabled(flag) ? mask | bit : mask & ~bit;
        bit <<= 1;
    }
    return mask;
}

struct Cell {
    Obj direct;
    Array paragraphs;
    int column = 0;
    int width = 1, height = 1;
    bool covered = false;
};

struct Row {
    Obj props;
    QVector<Cell> cells;
};

void join(Cell &origin, Cell &next, bool horizontal) {
    if (horizontal)
        origin.width += next.width;
    else
        ++origin.height;
    next.covered = true;
    // Word often stores a merged cell's far border on its continuation.
    const QString key = horizontal ? "right" : "bottom";
    auto borders = next.direct.value("borders").toObject();
    if (borders.contains(key)) {
        auto first = origin.direct.value("borders").toObject();
        first[key] = borders.value(key);
        origin.direct["borders"] = first;
    }
    for (auto item : next.paragraphs)
        if (!item.toObject().value("text").toString().isEmpty())
            origin.paragraphs.append(item);
}

void mergeVertical(QVector<Row> &rows) {
    QMap<int, Cell *> previous;
    for (auto &row : rows) {
        QMap<int, Cell *> active;
        for (auto &cell : row.cells) {
            if (cell.covered || !cell.direct.contains("vMerge"))
                continue;
            auto origin = previous.value(cell.column);
            if (cell.direct.value("vMerge") == "restart")
                active[cell.column] = &cell;
            else if (origin && origin->width == cell.width) {
                join(*origin, cell, false);
                active[cell.column] = origin;
            }
        }
        previous = std::move(active);
    }
}

// Conditional formatting precedence runs from bands to row/column
// emphasis, then to the four corner cells.
Obj region(const Obj &style, const Obj &table, int row, int column, int rows, int columns) {
    const auto conditions = style.value("regions").toObject();
    if (conditions.isEmpty())
        return {};
    Obj result;
    auto add = [&](const char *name) {
        auto part = conditions.value(name);
        if (part.isObject())
            result = overlay(result, part.toObject());
    };
    add("wholeTable");
    int flags = table.value("look").toInt(0x04a0);
    bool top = (flags & 0x20) && !row, bottom = (flags & 0x40) && row + 1 == rows;
    bool left = (flags & 0x80) && !column, right = (flags & 0x100) && column + 1 == columns;
    if (!(flags & 0x400) && !left && !right) {
        int band = (column - int(bool(flags & 0x80))) / qMax(1, table.value("tblStyleColBandSize").toInt());
        add(band % 2 ? "band2Vert" : "band1Vert");
    }
    if (!(flags & 0x200) && !top && !bottom) {
        int band = (row - int(bool(flags & 0x20))) / qMax(1, table.value("tblStyleRowBandSize").toInt());
        add(band % 2 ? "band2Horz" : "band1Horz");
    }
    if (left)
        add("firstCol");
    if (right)
        add("lastCol");
    if (top)
        add("firstRow");
    if (bottom)
        add("lastRow");
    if (top && left)
        add("nwCell");
    if (top && right)
        add("neCell");
    if (bottom && left)
        add("swCell");
    if (bottom && right)
        add("seCell");
    return result;
}

void fitColumns(QVector<double> &widths, const QVector<Row> &rows) {
    // A missing grid is common in generated documents. Use single-cell
    // widths first, then divide any remaining span between unknown columns.
    for (bool span : {false, true}) {
        for (const auto &row : rows) {
            for (const auto &cell : row.cells) {
                if (cell.covered || (cell.width > 1) != span)
                    continue;
                auto value = cell.direct.value("width_cm").toDouble();
                if (value <= 0)
                    continue;
                int missing = 0;
                for (int i = cell.column; i < cell.column + cell.width; ++i) {
                    if (widths.at(i) <= 0)
                        ++missing;
                    else
                        value -= widths.at(i);
                }
                if (value > 0 && missing > 0)
                    for (int i = cell.column; i < cell.column + cell.width; ++i)
                        if (widths.at(i) <= 0)
                            widths[i] = value / missing;
            }
        }
    }
}

Array checkedParagraphs(Array paragraphs, const QJsonValue &text) {
    if (!text.isString())
        return paragraphs;
    QStringList parts;
    for (auto paragraph : paragraphs)
        parts.append(paragraph.toObject().value("text").toString());
    auto plain = text.toString();
    if (parts.join("\n") == plain || parts.join(QString()) == plain)
        return paragraphs;
    // Keep the text supplied by the core if revisions or embedded objects
    // cannot be mapped faithfully to the direct paragraph runs.
    return {Obj{{"text", plain}}};
}

} // namespace

Obj Reader::properties(QXmlStreamReader &xml) const {
    Obj result;
    while (xml.readNextStartElement()) {
        auto key = xml.name().toString();
        auto val = attr(xml, "val");
        if (key == "tblStyle")
            result["styleId"] = val;
        else if (key == "tblLook")
            result["look"] = look(xml);
        else if (key == "tblLayout")
            result["autofit"] = attr(xml, "type") != "fixed";
        else if (key == "tblHeader")
            result["header"] = enabled(val);
        else if (key == "tblInd" || key == "tblCellSpacing") {
            auto type = attr(xml, "type");
            if (type == "dxa" || type.isEmpty()) {
                auto size = attr(xml, "w");
                if (key == "tblInd" && size.startsWith('-'))
                    result[key] = -fromTwips(size.mid(1), 15.);
                else
                    result[key] = fromTwips(size, 15.);
            }
        } else if (key == "jc")
            result["align"] = val == "center" ? "center" : val == "right" || val == "end" ? "right" : "left";
        else if (key == "vAlign" && (val == "top" || val == "bottom" || val == "center"))
            result["valign"] = val;
        else if (key == "shd")
            result["fill"] = rgb(xml, styles, true);
        else if (key == "vMerge" || key == "hMerge")
            result[key] = val.isEmpty() ? "continue" : val;
        else if (key == "gridSpan" || key == "gridBefore" || key == "gridAfter" ||
                 key == "tblStyleRowBandSize" || key == "tblStyleColBandSize")
            result[key] = qBound(0, val.toInt(), cellLimit + 1);
        else if (key == "trHeight") {
            auto rule = attr(xml, "hRule");
            result["height_cm"] = rule == "auto" ? 0. : fromTwips(val);
            result["rule"] = rule == "exact" ? "exact" : "at_least";
        } else if (key == "tblW" || key == "tcW") {
            auto width = attr(xml, "w");
            auto type = attr(xml, "type");
            if (type == "pct") {
                double percent = width.endsWith('%') ? width.chopped(1).toDouble() : width.toDouble() / 50.;
                if (percent > 0.)
                    result["percent"] = qMin(100., percent);
            } else if (type == "dxa" || type.isEmpty()) {
                auto cm = fromTwips(width);
                if (cm > 0.)
                    result["width_cm"] = cm;
            }
        } else if (key == "tblCellMar" || key == "tcMar" || key == "tblBorders" || key == "tcBorders") {
            bool borders = key.endsWith("Borders");
            Obj parts;
            while (xml.readNextStartElement()) {
                auto edge = side(xml.name().toString());
                if (borders && edges.contains(edge))
                    parts[edge] = line(xml, styles);
                else if (!borders && sides.contains(edge))
                    parts[edge] = fromTwips(attr(xml, "w"), 5.);
                xml.skipCurrentElement();
            }
            result[borders ? "borders" : "padding_cm"] = parts;
            continue;
        }
        xml.skipCurrentElement();
    }
    return result;
}

Obj Reader::stylePart(QXmlStreamReader &xml, bool conditional) const {
    Obj part, regions;
    while (xml.readNextStartElement()) {
        auto key = xml.name().toString();
        if (key == "tblPr" || key == "tcPr" || key == "trPr")
            part[key] = properties(xml);
        else if (key == "rPr")
            part["font"] = styles.runProperties(xml);
        else if (key == "pPr")
            part["format"] = styles.paragraphProperties(xml);
        else if (!conditional && key == "tblStylePr") {
            auto name = attr(xml, "type");
            regions[name] = stylePart(xml, true);
        } else {
            if (key == "basedOn")
                part["parent"] = attr(xml, "val");
            xml.skipCurrentElement();
        }
    }
    if (!regions.isEmpty())
        part["regions"] = regions;
    return part;
}

Reader::Reader(const Package &zip, const WordStyles &styles, ReadDrawing draw)
    : styles(styles), readDrawing(std::move(draw)) {
    QByteArray bytes;
    try {
        bytes = zip.part("word/styles.xml", 8 << 20);
    } catch (const QString &) {
        return;
    }
    QXmlStreamReader xml(bytes);
    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement() || xml.name() != "style" || attr(xml, "type") != "table")
            continue;
        auto id = attr(xml, "styleId");
        auto flag = attr(xml, "default");
        if (!flag.isEmpty() && enabled(flag))
            normal = id;
        named.insert(id, stylePart(xml));
    }
}

Obj Reader::resolve(QString id) const {
    if (id.isEmpty())
        id = normal;
    QVector<QString> chain;
    while (named.contains(id) && !chain.contains(id) && chain.size() < 32) {
        chain.append(id);
        id = named.value(id).value("parent").toString();
    }
    Obj result;
    while (!chain.isEmpty())
        result = overlay(result, named.value(chain.takeLast()));
    return result;
}

Obj Reader::read(QXmlStreamReader &xml, const Array &texts, const Obj &style, const Obj &settings) const {
    Obj direct, namedStyle, table;
    QVector<Row> rows;
    QVector<double> widths;
    int count = 0;
    bool complex = false;
    auto checkGrid = [](int rows, int columns) {
        if (qint64(qMax(1, rows)) * qMax(1, columns) > cellLimit)
            throw QString("Сетка таблицы превышает 100 000 ячеек.");
    };
    while (xml.readNextStartElement()) {
        if (xml.name() == "tblPr") {
            direct = properties(xml);
        } else if (xml.name() == "tblGrid") {
            while (xml.readNextStartElement()) {
                if (xml.name() == "gridCol") {
                    checkGrid(rows.size(), widths.size() + 1);
                    widths.append(fromTwips(attr(xml, "w")));
                }
                xml.skipCurrentElement();
            }
            count = qMax(count, widths.size());
        } else if (xml.name() == "tr") {
            if (rows.isEmpty()) {
                namedStyle = resolve(direct.value("styleId").toString());
                table = overlay(namedStyle.value("tblPr").toObject(), direct);
            }
            checkGrid(rows.size() + 1, count);
            Row row;
            int column = 0;
            int horizontal = -1;
            const auto textRow = texts.at(rows.size()).toArray();
            while (xml.readNextStartElement()) {
                if (xml.name() == "trPr") {
                    row.props = properties(xml);
                    column = row.props.value("gridBefore").toInt();
                    complex |= column > 0;
                } else if (xml.name() == "tc") {
                    Cell cell;
                    cell.column = column;
                    auto area = region(namedStyle, table, rows.size(), column, texts.size(),
                                       widths.isEmpty() ? textRow.size() : widths.size());
                    auto font = overlay(namedStyle.value("font").toObject(), area.value("font").toObject());
                    auto format = overlay(namedStyle.value("format").toObject(), area.value("format").toObject());
                    while (xml.readNextStartElement()) {
                        if (xml.name() == "tcPr") {
                            cell.direct = properties(xml);
                        } else if (xml.name() == "p") {
                            Array placements;
                            auto part = styles.read(xml, QString(), [&](QXmlStreamReader &s, int at) {
                                readDrawing(s, at, placements);
                            }, false, true, font, format);
                            if (!placements.isEmpty())
                                part["pictures"] = placements;
                            cell.paragraphs.append(part);
                        } else {
                            complex |= xml.name() == "tbl";
                            xml.skipCurrentElement();
                        }
                    }
                    cell.paragraphs = checkedParagraphs(cell.paragraphs, textRow.at(row.cells.size()));
                    cell.width = qMax(1, cell.direct.value("gridSpan").toInt());
                    column += cell.width;
                    checkGrid(rows.size() + 1, column);
                    complex |= cell.width > 1 || cell.direct.contains("vMerge") || cell.direct.contains("hMerge");
                    auto hMerge = cell.direct.value("hMerge").toString();
                    if (hMerge == "restart")
                        horizontal = row.cells.size();
                    else if (hMerge == "continue" && horizontal >= 0)
                        join(row.cells[horizontal], cell, true);
                    else
                        horizontal = -1;
                    row.cells.append(std::move(cell));
                } else {
                    xml.skipCurrentElement();
                }
            }
            column += row.props.value("gridAfter").toInt();
            count = qMax(count, column);
            checkGrid(rows.size() + 1, count);
            rows.append(std::move(row));
        } else {
            xml.skipCurrentElement();
        }
    }
    if (rows.isEmpty() || count == 0)
        return {};
    mergeVertical(rows);
    widths.resize(count);
    fitColumns(widths, rows);
    const auto id = direct.value("styleId").toString();
    const auto palette = style;
    Properties model(settings);
    auto &root = model.root;
    root["align"] = table.value("align").toString("left");
    root["autofit"] = table.value("autofit").toBool(true);
    // Word's default horizontal cell margin is 108 twips. The vertical
    // margins start at zero, even when the table has no named style.
    root["padding_cm"] = overlay({{"left", .19}, {"right", .19}, {"top", 0}, {"bottom", 0}},
                                 table.value("padding_cm").toObject());
    Obj lines = table.value("borders").toObject();
    const auto gridLine = Obj{{"style", "single"}, {"color", "000000"}, {"width_pt", .5}};
    for (const auto &edge : edges)
        if (!lines.contains(edge))
            lines[edge] = id == "TableGrid" ? gridLine : borderLine("none");
    root["borders"] = lines;
    Array grid;
    for (int i = 0; i < widths.size(); ++i) {
        auto core = root.value("widths_cm").toArray().at(i);
        if (!complex && core.isDouble())
            grid.append(core);
        else if (widths.at(i) > 0)
            grid.append(qBound(.1, widths.at(i), 55.));
        else
            grid.append(QJsonValue::Null);
    }
    root["widths_cm"] = grid;

    Array heights, rules, contents, inheritedFills;
    int headers = 0;
    for (int r = 0; r < rows.size(); ++r) {
        const auto &row = rows.at(r);
        auto tr = overlay(namedStyle.value("trPr").toObject(), row.props);
        if (tr.value("header").toBool() && headers == r)
            ++headers;
        double height = tr.value("height_cm").toDouble();
        auto core = root.value("heights_cm").toArray().at(r);
        if (core.isDouble() && core.toDouble() > 0.)
            height = core.toDouble();
        heights.append(height);
        rules.append(height == 0 ? "auto" : tr.value("rule").toString("at_least"));
        Array out;
        for (const auto &cell : row.cells) {
            if (cell.covered)
                continue;
            const int c = cell.column;
            auto area = region(namedStyle, table, r, c, rows.size(), count);
            auto tc = overlay(namedStyle.value("tcPr").toObject(), area.value("tcPr").toObject());
            // A whole-table style may specify both perimeter and inside
            // borders in tcPr. Map the grid edge before direct overrides.
            auto conditional = tc.value("borders").toObject();
            if (!conditional.isEmpty()) {
                Obj borders;
                for (const auto &key : sides) {
                    const bool middle = (key == "left" && c) || (key == "right" && c + cell.width < count) ||
                                        (key == "top" && r) || (key == "bottom" && r + cell.height < rows.size());
                    QString inside = key == "left" || key == "right" ? "inside_v" : "inside_h";
                    if (middle && conditional.contains(inside))
                        borders[key] = conditional.value(inside);
                    else if (conditional.contains(key))
                        borders[key] = conditional.value(key);
                }
                tc["borders"] = borders;
            }
            tc = overlay(tc, cell.direct);
            auto local = model.cells.value({r, c});
            for (auto key : {"padding_cm", "borders", "valign"})
                if (tc.contains(key))
                    local[key] = tc.value(key);
            if (!local.contains("width_cm") && cell.width == 1 && tc.contains("width_cm") &&
                qAbs(tc.value("width_cm").toDouble() - grid.at(c).toDouble()) > .002)
                local["width_cm"] = qMax(.1, tc.value("width_cm").toDouble());
            auto fill = tc.value("fill").toString(table.value("fill").toString());
            if (!fill.isEmpty() && (palette.isEmpty() || rowColor(palette, r) != QColor("#" + fill))) {
                local["fill"] = fill;
                if (!cell.direct.contains("fill"))
                    inheritedFills.append(Array{r, c, fill});
            }
            if (!local.isEmpty())
                model.cells.insert({r, c}, local);

            Obj item{{"column", c}, {"width", cell.width}, {"height", cell.height},
                     {"paragraphs", cell.paragraphs}};
            out.append(item);
        }
        contents.append(out);
    }
    root["header"] = headers > 0;
    root["heights_cm"] = heights;
    root["height_rules"] = rules;
    Obj layout{{"headers", headers}};
    if (!inheritedFills.isEmpty())
        layout["inherited_fills"] = inheritedFills;
    for (auto key : {"percent", "width_cm", "tblInd", "tblCellSpacing"})
        if (table.contains(key))
            layout[key] = table.value(key);
    return {{"table", contents}, {"columns", count}, {"layout", layout}, {"complex", complex},
            {"table_style", palette}, {"table_properties", model.value()}};
}

namespace {
QTextBlockFormat paragraphFormat(const Obj &fields) {
    QTextBlockFormat format;
    auto align = fields.value("align").toString();
    if (align == "center")
        format.setAlignment(Qt::AlignHCenter);
    else if (align == "right")
        format.setAlignment(Qt::AlignRight);
    else if (align == "justify")
        format.setAlignment(Qt::AlignJustify);
    format.setTopMargin(fields.value("before_pt").toDouble() / .75);
    format.setBottomMargin(fields.value("after_pt").toDouble() / .75);
    format.setTextIndent(fields.value("first_line_pt").toDouble() / .75);
    format.setLeftMargin(fields.value("left_pt").toDouble() / .75);
    format.setRightMargin(fields.value("right_pt").toDouble() / .75);
    if (fields.contains("line_spacing"))
        format.setLineHeight(qBound(50., fields.value("line_spacing").toDouble() * 100., 500.),
                             QTextBlockFormat::ProportionalHeight);
    return format;
}

void insertParagraphs(QTextTableCell cell, const Obj &details) {
    auto cursor = cell.firstCursorPosition();
    const auto paragraphs = details.value("paragraphs").toArray();
    bool first = true;
    double natural = 0.;
    const auto defaultFont = cursor.document()->defaultFont();
    for (auto entry : paragraphs) {
        auto paragraph = entry.toObject();
        const auto fields = paragraph.value("format").toObject();
        auto format = paragraphFormat(fields);
        const auto pictures = paragraph.value("pictures").toArray();
        // Picture indices in cells are not body picture indices. Preserve
        // their original XML on edits outside the cell.
        if (!pictures.isEmpty())
            format.setProperty(paragraph::ComplexProjection, true);
        auto mark = character(fields.value("mark").toObject());
        if (first) {
            cursor.setBlockFormat(format);
            // The very first paragraph mark is Qt's table cell marker.
            // Replacing its character format would erase rowSpan and
            // columnSpan and corrupt subsequent rows during layout.
            if (!mark.isEmpty())
                cursor.mergeBlockCharFormat(mark);
        } else {
            cursor.insertBlock(format, mark);
        }
        double lineHeight = 0.;
        int lines = 1;
        first = false;
        int offset = 0, image = 0;
        auto draw = [&] {
            while (image < pictures.size()) {
                const auto placement = pictures.at(image).toObject();
                if (placement["offset"].toInt() > offset)
                    break;
                auto shape = wordPicture(placement);
                lineHeight = qMax(lineHeight, shape.height());
                cursor.insertImage(shape);
                ++image;
            }
        };
        auto runs = paragraph.value("runs").toArray();
        if (runs.isEmpty()) {
            auto text = paragraph.value("text").toString();
            if (!text.isEmpty())
                cursor.insertText(text.replace('\n', QChar::LineSeparator), mark);
        } else {
            for (auto item : runs) {
                const auto run = item.toObject();
                auto text = run.value("text").toString();
                draw();
                offset += text.size();
                const auto chars = character(run);
                auto font = chars.font().resolve(defaultFont);
                lineHeight = qMax(lineHeight, QFontMetricsF(font).height());
                lines += text.count('\n');
                cursor.insertText(text.replace('\n', QChar::LineSeparator), chars);
            }
        }
        draw();
        if (lineHeight <= 0.)
            lineHeight = QFontMetricsF(mark.font().resolve(defaultFont)).height();
        natural += lineHeight * lines * fields.value("line_spacing").toDouble(1.) +
                   format.topMargin() + format.bottomMargin();
    }
    if (natural > 0.) {
        auto fmt = cell.format();
        fmt.setProperty(CellHeight, natural);
        cell.setFormat(fmt);
    }
}
} // namespace

void insert(QTextCursor &cursor, const Obj &block, int sourceIndex) {
    const auto rows = block.value("table").toArray();
    const int columns = block.value("columns").toInt();
    if (rows.isEmpty() || columns <= 0)
        return;
    auto style = tableStyle();
    style.setProperty(Layout, block.value("layout").toObject());
    // Grid coordinates in a merged table do not address the XML cells.
    // Keep edits to other paragraphs safe, never patch a guessed cell.
    if (!block.value("complex").toBool())
        style.setProperty(paragraph::Source, sourceIndex);
    style.setTopMargin(qMax(0., block.value("above_pt").toDouble() / .75));
    style.setBottomMargin(qMax(0., block.value("below_pt").toDouble() / .75));
    style.setBorder(0);
    style.setBorderStyle(QTextFrameFormat::BorderStyle_None);
    style.setCellPadding(0);
    auto table = cursor.insertTable(rows.size(), columns, style);
    // Merge before inserting the text so Qt does not create orphan blocks
    // from continuation cells and lose the original paragraph formatting.
    if (block.value("complex").toBool()) {
        for (int r = 0; r < rows.size(); ++r) {
            for (auto entry : rows.at(r).toArray()) {
                auto cell = entry.toObject();
                auto width = cell.value("width").toInt(), height = cell.value("height").toInt();
                if (width > 1 || height > 1)
                    table->mergeCells(r, cell.value("column").toInt(), height, width);
            }
        }
    }
    for (int r = 0; r < rows.size(); ++r) {
        for (auto entry : rows.at(r).toArray()) {
            auto details = entry.toObject();
            insertParagraphs(table->cellAt(r, details.value("column").toInt()), details);
        }
    }
    apply(table, block.value("table_style").toObject());
    Properties(block.value("table_properties").toObject()).update(table);
    cursor.setPosition(table->lastPosition() + 1);
}

} // namespace blueTable
