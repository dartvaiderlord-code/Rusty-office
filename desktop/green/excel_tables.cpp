#include "sheet.h"
#include <algorithm>

namespace ExcelTables {
namespace {
QString rgb(QColor c) { return c.name().mid(1).toUpper(); }

// Built-ins are identifiers, not DXFs in styles.xml. The seven columns of
// the gallery follow the neutral color and six accents of this workbook.
Style builtin(const QString &name, const WorkbookColors &colors) {
    using namespace Borders;
    static const QRegularExpression names("^TableStyle(Light|Medium|Dark)([1-9][0-9]?)$",
                                          QRegularExpression::CaseInsensitiveOption);
    const auto match = names.match(name);
    Style style{};
    const auto family = match.captured(1).toLower();
    const int number = match.captured(2).toInt();
    const bool light = family == "light", dark = family == "dark";
    if (!match.hasMatch() || number > (light ? 21 : dark ? 11 : 28))
        return style;
    const int group = (number - 1) / 7, index = (number - 1) % 7;
    const bool neutral = index == 0;
    const int accent = neutral ? 1 : (dark && group ? 2 + 2 * index : 3 + index);
    const auto ink = colors.slot(1), paper = colors.slot(0), key = colors.slot(accent);
    const auto pale = neutral ? colors.slot(0, -.15) : colors.slot(accent, .8);
    const auto band = neutral ? colors.slot(0, -.35) : colors.slot(accent, .6);
    auto text = [&](Region region, QColor color, bool bold = true) {
        style[region].values["color"] = rgb(color);
        if (bold)
            style[region].values["bold"] = true;
    };
    auto fill = [&](Region region, QColor color) { style[region].values["fill"] = rgb(color); };
    auto stripes = [&](QColor color) { fill(FirstRow, color); fill(FirstCol, color); };
    auto rule = [&](Region region, Edge edge, QColor color, Pattern pattern = Thin) {
        style[region].lines[edge] = {pattern, color.rgb()};
    };
    auto grid = [&](QColor color, bool vertical, bool horizontal) {
        for (auto side : {Left, Top, Right, Bottom})
            rule(Whole, side, color);
        if (vertical)
            rule(Whole, InsideV, color);
        if (horizontal)
            rule(Whole, InsideH, color);
    };
    const auto base = light && !group && !neutral ? colors.slot(accent, -.25) : ink;
    text(Whole, base, false);
    for (auto region : {Header, Total, First, Last})
        text(region, base);
    if (light) {
        if (group == 0) {
            stripes(pale);
            rule(Whole, Top, key);
            rule(Whole, Bottom, key);
            rule(Header, Bottom, key);
            rule(Total, Top, key);
        } else {
            grid(key, group == 2, group == 2);
            rule(Total, Top, key, Double);
            if (group == 1) {
                fill(Header, key);
                text(Header, paper);
                for (auto stripe : {FirstRow, SecondRow})
                    rule(stripe, Top, key);
                for (auto stripe : {FirstCol, SecondCol})
                    rule(stripe, Left, key);
            } else {
                stripes(pale);
                rule(Header, Bottom, key, Medium);
            }
        }
    } else if (dark) {
        text(Header, paper);
        if (!group) {
            text(Whole, paper, false);
            fill(Whole, neutral ? colors.slot(1, .45) : key);
            fill(Header, ink);
            rule(Header, Bottom, paper, Medium);
            text(Total, paper);
            fill(Total, colors.slot(accent, neutral ? .15 : -.5));
            rule(Total, Top, paper, Medium);
            const auto shade = colors.slot(accent, neutral ? .25 : -.25);
            stripes(shade);
            for (auto region : {First, Last}) {
                text(region, paper);
                fill(region, shade);
                rule(region, region == First ? Right : Left, paper, Medium);
            }
        } else {
            fill(Whole, pale);
            stripes(band);
            fill(Header, neutral ? ink : colors.slot(accent + 1));
            style[Header].values.remove("bold");
            rule(Total, Top, ink, Double);
        }
    } else {
        const auto edge = neutral ? ink : colors.slot(accent, .4);
        if (group != 3) {
            fill(Header, key);
            text(Header, paper);
        }
        if (group == 0) {
            grid(edge, false, true);
            stripes(pale);
            rule(Total, Top, key, Double);
        } else if (group == 1) {
            fill(Whole, pale);
            stripes(band);
            for (auto region : {Total, First, Last}) {
                fill(region, key);
                text(region, paper);
            }
            rule(Whole, InsideH, paper);
            rule(Whole, InsideV, paper);
            rule(Header, Bottom, paper, Thick);
            rule(Total, Top, paper, Thick);
        } else if (group == 2) {
            if (neutral)
                grid(ink, true, true);
            for (auto region : {First, Last}) {
                fill(region, key);
                text(region, paper);
            }
            style[Total].values = {};
            stripes(colors.slot(0, -.15));
            rule(Whole, Top, ink, Medium);
            rule(Whole, Bottom, ink, Medium);
            rule(Header, Bottom, ink, Medium);
            rule(Total, Top, ink, Double);
        } else {
            fill(Whole, pale);
            stripes(band);
            grid(edge, true, true);
            rule(Total, Top, key, Medium);
        }
    }
    return style;
}

void overlay(Part &result, const Part &part, QRect area, int r, int c) {
    using namespace Borders;
    for (auto i = part.values.constBegin(); i != part.values.constEnd(); ++i)
        result.values.insert(i.key(), i.value());
    auto put = [&](Edge edge, Edge from) {
        if (part.lines[from])
            result.lines[edge] = part.lines[from];
    };
    put(Left, c == area.left() ? Left : InsideV);
    put(Right, c == area.right() ? Right : InsideV);
    put(Top, r == area.top() ? Top : InsideH);
    put(Bottom, r == area.bottom() ? Bottom : InsideH);
    put(Up, Up);
    put(Down, Down);
}
} // namespace

Part Table::appearance(int row, int column) const {
    // Layer each region separately. E.g. a bold first column need not
    // replace its banded fill, while the corner can override the header.
    Part result;
    const bool heading = header() && row == area.top();
    const bool footer = totals() && row == area.bottom();
    QRect data = area.adjusted(0, int(header()), 0, -int(totals()));
    const QRect across(area.left(), row, area.width(), 1);
    const QRect down(column, area.top(), 1, area.height());
    auto use = [&](Region region, QRect regionArea) { overlay(result, style[region], regionArea, row, column); };
    use(Whole, area);
    if (!heading && !footer) {
        auto stripe = [&](Region a, Region b, int offset, bool rows) {
            const int pos = offset % (style[a].size + style[b].size);
            const auto region = pos < style[a].size ? a : b;
            const int start = offset - pos + (region == b ? style[a].size : 0);
            auto band = data;
            if (rows) {
                band.setTop(data.top() + start);
                band.setHeight(qMin(style[region].size, data.bottom() - band.top() + 1));
            } else {
                band.setLeft(data.left() + start);
                band.setWidth(qMin(style[region].size, data.right() - band.left() + 1));
            }
            use(region, band);
        };
        if (info["column_stripes"].toBool())
            stripe(FirstCol, SecondCol, column - area.left(), false);
        if (info["row_stripes"].toBool()) {
            // Alternation restarts on consecutive visible records after filtering.
            auto first = std::lower_bound(hiddenRows.cbegin(), hiddenRows.cend(), data.top());
            const int skipped = std::lower_bound(first, hiddenRows.cend(), row) - first;
            data.adjust(0, skipped, 0, 0);
            stripe(FirstRow, SecondRow, row - data.top(), true);
        }
    }
    if (column == area.right() && info["last_column"].toBool())
        use(Last, down);
    if (column == area.left() && info["first_column"].toBool())
        use(First, down);
    if (heading || footer) {
        use(heading ? Header : Total, across);
        const QRect cell(column, row, 1, 1);
        if (column == area.right())
            use(heading ? LastHeader : LastTotal, cell);
        if (column == area.left())
            use(heading ? FirstHeader : FirstTotal, cell);
    }
    return result;
}

Style Collection::style(const QString &name) const {
    auto item = custom.constFind(name.toCaseFolded());
    return item != custom.cend() ? item.value() : builtin(name, palette);
}

void Collection::read(const Array &items, const QByteArray &styles, const WorkbookColors &colors,
                      const Array &rows) {
    objects.clear();
    custom.clear();
    dxfs.clear();
    if (items.isEmpty())
        return;
    palette = colors;
    QVector<Borders::Cell> lines;
    auto values = differentialStyles(styles, colors, &lines);
    for (int i = 0; i < values.size(); ++i)
        dxfs.append(Part{values[i], lines[i]});
    static const QStringList regions{
        "wholeTable", "firstRowStripe", "secondRowStripe", "firstColumnStripe", "secondColumnStripe",
        "lastColumn", "firstColumn", "headerRow", "totalRow",
        "firstHeaderCell", "lastHeaderCell", "firstTotalCell", "lastTotalCell"};
    QXmlStreamReader xml(styles);
    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement() || xml.name() != "tableStyles")
            continue;
        while (xml.readNextStartElement() && custom.size() < 1024) {
            const auto attrs = xml.attributes();
            if (xml.name() != "tableStyle" || attrs.value("table") == "0" || attrs.value("table") == "false") {
                xml.skipCurrentElement();
                continue;
            }
            const auto name = attrs.value("name").toString().toCaseFolded();
            Style profile{};
            while (xml.readNextStartElement()) {
                const auto a = xml.attributes();
                int region = regions.indexOf(a.value("type").toString());
                bool valid;
                int id = a.value("dxfId").toInt(&valid);
                if (xml.name() == "tableStyleElement" && region >= 0) {
                    if (valid && id >= 0 && id < dxfs.size())
                        profile[region] = dxfs.at(id);
                    profile[region].size = qBound(1, a.value("size").toInt(), Rows);
                }
                xml.skipCurrentElement();
            }
            if (!name.isEmpty())
                custom.insert(name, profile);
        }
        break;
    }
    // Keep a single sparse, implicitly shared row list for all filtered tables.
    QVector<int> hiddenRows;
    for (const auto value : rows) {
        const auto row = value.toObject();
        const auto hidden = row["hidden"].toString();
        if (hidden == "1" || hidden == "true")
            hiddenRows.append(row["row"].toString().toInt() - 1);
    }
    std::sort(hiddenRows.begin(), hiddenRows.end());
    hiddenRows.erase(std::unique(hiddenRows.begin(), hiddenRows.end()), hiddenRows.end());
    for (const auto item : items) {
        Table table;
        table.info = item.toObject();
        auto range = table.info["range"].toString().split(':');
        if (range.size() != 2)
            continue;
        table.area = QRect(position(range.first()), position(range.last()));
        if (!table.area.isValid() || table.area.x() < 0 || table.area.y() < 0)
            continue;
        table.style = style(table.title());
        if (table.info["filtered"].toBool())
            table.hiddenRows = hiddenRows;
        objects.append(std::move(table));
    }
}

const Table *Collection::at(int row, int column) const {
    for (const auto &table : objects)
        if (table.contains(row, column))
            return &table;
    return nullptr;
}

Part Collection::appearance(const Table &table, int row, int column) const {
    auto result = table.appearance(row, column);
    const bool header = table.header() && row == table.area.top();
    const bool totals = table.totals() && row == table.area.bottom();
    const QString key = header ? "headerRow" : totals ? "totalRow" : "data";
    auto apply = [&](const Obj &mapping, QRect area) {
        int id = mapping.value(key).toInt(-1);
        if (id >= 0 && id < dxfs.size())
            overlay(result, dxfs[id], area, row, column);
    };
    auto area = table.area;
    if (header || totals) {
        area.setTop(row);
        area.setBottom(row);
    } else
        area.adjust(0, int(table.header()), 0, -int(table.totals()));
    apply(table.info["formats"].toObject(), area);
    area.setLeft(column);
    area.setRight(column);
    const auto columns = table.info["column_formats"].toObject();
    apply(columns.value(QString::number(column - table.area.left())).toObject(), area);
    return result;
}
} // namespace ExcelTables

Obj Sheet::displayedFormat(int row, int column) const {
    auto direct = format(row, column);
    const auto table = tables.at(row, column);
    if (!table)
        return direct;
    const auto style = tables.appearance(*table, row, column).values;
    // A numeric-only XF still references the workbook's normal font.
    // That font must not turn a white table heading back into black text.
    const Obj normal = formats.value(0);
    for (auto it = style.constBegin(); it != style.constEnd(); ++it) {
        const auto key = it.key();
        if (key == "color" && explicitInk.contains(styleId(row, column)))
            continue;
        if (key == "number_format_code" && (direct.contains(key) || direct["number_format"].toInt()))
            continue;
        if (!direct.contains(key) || (key != "fill" && direct.value(key) == normal.value(key)))
            direct.insert(key, it.value());
    }
    return direct;
}

Borders::Cell Sheet::displayedBorder(int row, int column) const {
    auto direct = border(row, column);
    if (const auto table = tables.at(row, column)) {
        const auto inherited = tables.appearance(*table, row, column).lines;
        for (int i = 0; i < Borders::EdgeCount; ++i)
            if (!direct[i])
                direct[i] = inherited[i];
    }
    return direct;
}
