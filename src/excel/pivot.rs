//! Single-measure worksheet PivotTables, including the offline report and source cache.
use super::*;
use crate::namespaces::{R_NORMAL, R_STRICT, SHEET};
use base64::{Engine, engine::general_purpose::STANDARD};
use roxmltree::Document;
use std::fmt::Write as _;

const BOOK: &str = "xl/workbook.xml";
const RELS: &str = "xl/_rels/workbook.xml.rels";
const TYPES: &str = "[Content_Types].xml";

#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Pivot {
    pub sheet: String,
    pub range: String,
    pub target: String,
    /// Absolute one-based source columns.
    pub row: u32,
    pub column: Option<u32>,
    pub value: u32,
    pub function: Function,
}

impl Pivot {
    // A source formula can refer back to a materialized report, directly
    // or via another sheet. Recalculation must not silently invalidate the
    // just-built cache. This also catches changing volatile source values.
    fn verify_source(&self, before: &Workbook, after: &Workbook) -> Result<()> {
        let (first, last) = self
            .range
            .split_once(':')
            .ok_or_else(|| invalid("invalid source"))?;
        let (first, last) = (Address::parse(first)?, Address::parse(last)?);
        for row in first.row..=last.row {
            for col in first.column..=last.column {
                if before.get_formula(&self.sheet, row, col).is_some()
                    && before.get_value(&self.sheet, row, col)
                        != after.get_value(&self.sheet, row, col)
                {
                    return Err(invalid("pivot source changed during calculation"));
                }
            }
        }
        Ok(())
    }
}

#[derive(Debug, Clone, Copy, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Function {
    Sum,
    Count,
    Average,
}

fn escape(s: &str) -> String {
    quick_xml::escape::escape(s)
        .replace('\r', "&#13;")
        .replace('\n', "&#10;")
        .replace('\t', "&#9;")
}

#[derive(Clone)]
enum Item {
    Blank,
    Number(f64),
    Boolean(bool),
    Text(String),
}

impl Item {
    fn read(value: Option<Literal>) -> Result<Self> {
        match value {
            None | Some(Literal::Empty) => Ok(Self::Blank),
            Some(Literal::Text(s)) if s.is_empty() => Ok(Self::Blank),
            Some(Literal::Text(s))
                if s.len() <= 32767
                    && !s
                        .chars()
                        .any(|c| c < ' ' && !matches!(c, '\t' | '\r' | '\n')) =>
            {
                Ok(Self::Text(s))
            }
            Some(Literal::Int(i)) => Ok(Self::Number(i as f64)),
            Some(Literal::Number(n)) if n.is_finite() => Ok(Self::Number(n)),
            Some(Literal::Boolean(b)) => Ok(Self::Boolean(b)),
            _ => Err(invalid("unsupported or erroneous pivot source cell")),
        }
    }

    fn key(&self) -> String {
        match self {
            Self::Text(s) => format!("s{}", s.to_lowercase()),
            Self::Number(n) => format!("n{}", n + 0.0),
            Self::Boolean(b) => format!("b{b}"),
            Self::Blank => String::new(),
        }
    }

    fn cache(&self) -> String {
        match self {
            Self::Text(s) => format!(r#"<s v="{}"/>"#, escape(s)),
            Self::Number(n) => format!(r#"<n v="{n}"/>"#),
            Self::Boolean(b) => format!(r#"<b v="{}"/>"#, u8::from(*b)),
            Self::Blank => "<m/>".to_owned(),
        }
    }

    fn report(&self, out: &mut String, row: usize, column: usize) {
        let at = address(row, column);
        let cell = match self {
            Self::Text(s) => format!(
                r#"t="inlineStr"><is><t xml:space="preserve">{}</t></is>"#,
                escape(s)
            ),
            Self::Number(n) => format!("t=\"n\"><v>{n}</v>"),
            Self::Boolean(b) => format!("t=\"b\"><v>{}</v>", u8::from(*b)),
            Self::Blank => "t=\"inlineStr\"><is><t>(пусто)</t></is>".to_owned(),
        };
        write!(out, r#"<c r="{at}" {cell}</c>"#).unwrap();
    }
}

fn address(row: usize, column: usize) -> String {
    Address {
        row: row as u32,
        column: column as u32,
    }
    .a1()
}

#[derive(Default)]
struct Field {
    name: String,
    items: Vec<Item>,
    keys: HashMap<String, usize>,
}

impl Field {
    fn index(&mut self, item: Item) -> usize {
        *self.keys.entry(item.key()).or_insert_with(|| {
            self.items.push(item);
            self.items.len() - 1
        })
    }

    fn cache(&self, out: &mut String) {
        let mut flags = [false; 4];
        let mut long = false;
        let mut integer = true;
        let mut min = f64::INFINITY;
        let mut max = f64::NEG_INFINITY;
        for v in &self.items {
            match v {
                Item::Text(s) => {
                    flags[0] = true;
                    long |= s.encode_utf16().count() > 255;
                }
                Item::Number(n) => {
                    flags[1] = true;
                    min = min.min(*n);
                    max = max.max(*n);
                    integer &= n.fract() == 0.0;
                }
                Item::Boolean(_) => flags[2] = true,
                Item::Blank => flags[3] = true,
            }
        }
        let [text, number, boolean, blank] = flags;
        let mixed = flags[..3].iter().filter(|&&b| b).count() > 1;
        write!(out, r#"<cacheField name="{}"><sharedItems count="{}" containsString="{}" containsNumber="{number}" containsBlank="{blank}" containsMixedTypes="{mixed}" containsSemiMixedTypes="{}" longText="{long}""#, escape(&self.name),self.items.len(),text || boolean, text || boolean || blank).unwrap();
        if number {
            write!(
                out,
                r#" containsInteger="{integer}" minValue="{min}" maxValue="{max}""#
            )
            .unwrap();
        }
        out.push('>');
        for item in &self.items {
            out.push_str(&item.cache());
        }
        out.push_str("</sharedItems></cacheField>");
    }
}

#[derive(Default, Clone)]
struct Stats {
    present: bool,
    nonempty: u32,
    numbers: u32,
    sum: f64,
}

impl Stats {
    fn add(&mut self, item: &Item) {
        self.present = true;
        self.nonempty += u32::from(!matches!(item, Item::Blank));
        if let Item::Number(n) = item {
            self.numbers += 1;
            self.sum += n;
        }
    }

    fn result(&self, function: Function) -> Result<Option<f64>> {
        if !self.present {
            return Ok(None);
        }
        let n = match function {
            Function::Sum => self.sum,
            Function::Count => f64::from(self.nonempty),
            Function::Average if self.numbers > 0 => self.sum / f64::from(self.numbers),
            Function::Average => return Ok(None),
        };
        if !n.is_finite() {
            return Err(invalid("pivot arithmetic overflow"));
        }
        Ok(Some(n))
    }
}

struct Report {
    fields: Vec<Field>,
    row: usize,
    column: Option<usize>,
    value: usize,
    cells: Vec<Vec<Stats>>,
    reference: String,
    records: String,
    caption: String,
    subtotal: &'static str,
}

impl Report {
    fn build(p: &Pivot, book: &Workbook, ns: &str) -> Result<Self> {
        let (first, last) = p
            .range
            .split_once(':')
            .ok_or_else(|| invalid("expected rectangular source"))?;
        let (a, b) = (Address::parse(first)?, Address::parse(last)?);
        if a.row >= b.row
            || a.column >= b.column
            || b.row - a.row > 10_000
            || b.column - a.column >= 64
            || (b.row - a.row + 1) * (b.column - a.column + 1) > 100_000
        {
            return Err(invalid("invalid or oversized pivot range"));
        }
        let index = |c: u32| {
            if !(a.column..=b.column).contains(&c) {
                return Err(invalid("pivot field outside source"));
            }
            Ok((c - a.column) as usize)
        };
        let row = index(p.row)?;
        let column = p.column.map(index).transpose()?;
        let value = index(p.value)?;
        if row == value || column == Some(value) || column == Some(row) {
            return Err(invalid("expected distinct pivot fields"));
        }
        let mut fields = Vec::new();
        let mut labels = HashSet::new();
        for col in a.column..=b.column {
            let Item::Text(name) = Item::read(book.get_value(&p.sheet, a.row, col))? else {
                return Err(invalid("expected text headers in pivot source"));
            };
            if name.trim().is_empty()
                || name.encode_utf16().count() > 230
                || !labels.insert(name.trim().to_lowercase())
            {
                return Err(invalid("expected short unique nonempty pivot headers"));
            }
            fields.push(Field {
                name,
                ..Field::default()
            });
        }
        let (subtotal, title) = match p.function {
            Function::Sum => ("sum", "Сумма по полю"),
            Function::Count => ("count", "Количество по полю"),
            Function::Average => ("average", "Среднее по полю"),
        };
        let mut caption = format!("{title} {}", fields[value].name);
        while labels.contains(&caption.to_lowercase()) {
            caption.push(' ');
            if caption.encode_utf16().count() > 255 {
                return Err(invalid("ambiguous pivot caption"));
            }
        }
        let count = b.row - a.row;
        let mut records = format!(r#"<pivotCacheRecords xmlns="{ns}" count="{count}">"#);
        let mut keys = Vec::new();
        let mut budget = 4usize << 20;
        for r in a.row + 1..=b.row {
            records.push_str("<r>");
            let mut ids = Vec::with_capacity(fields.len());
            for (i, field) in fields.iter_mut().enumerate() {
                let col = a.column + i as u32;
                let v = book.get_value(&p.sheet, r, col);
                if matches!(v, None | Some(Literal::Empty))
                    && book.get_formula(&p.sheet, r, col).is_some()
                {
                    return Err(invalid("pivot source has an uncalculated formula"));
                }
                let item = Item::read(v)?;
                if let Item::Text(s) = &item {
                    budget = budget
                        .checked_sub(s.len())
                        .ok_or_else(|| invalid("pivot text exceeds 4 MiB"))?;
                }
                let id = field.index(item);
                ids.push(id);
                write!(records, r#"<x v="{id}"/>"#).unwrap();
            }
            records.push_str("</r>");
            keys.push((ids[row], column.map(|i| ids[i]), ids[value]));
        }
        records.push_str("</pivotCacheRecords>");
        let height = fields[row].items.len();
        let width = column.map_or(0, |i| fields[i].items.len());
        let header_rows = if column.is_some() { 2 } else { 1 };
        if width > 250 || (width + 2) * (height + header_rows + 1) > 100_000 {
            return Err(invalid(
                "pivot output exceeds 250 column groups or 100000 cells",
            ));
        }
        let mut cells = vec![vec![Stats::default(); width + 1]; height + 1];
        for (r, c, v) in keys {
            let item = &fields[value].items[v];
            for group in [r, height] {
                if let Some(col) = c {
                    cells[group][col].add(item);
                }
                cells[group][width].add(item);
            }
        }
        let reference = format!("A1:{}", address(height + header_rows + 1, width + 2));
        Ok(Self {
            fields,
            row,
            column,
            value,
            cells,
            reference,
            records,
            caption,
            subtotal,
        })
    }

    fn worksheet(&self, ns: &str, function: Function) -> Result<String> {
        let last = self.cells[0].len() + 1;
        let mut out = format!(
            r#"<worksheet xmlns="{ns}"><dimension ref="{}"/><cols><col min="1" max="1" width="32" customWidth="1"/><col min="2" max="{last}" width="22" customWidth="1"/></cols><sheetData><row r="1">"#,
            self.reference
        );
        let total = Item::Text("Общий итог".to_owned());
        let head = Item::Text(self.caption.clone());
        let row_label = Item::Text(self.fields[self.row].name.clone());
        let headers = if let Some(c) = self.column {
            head.report(&mut out, 1, 1);
            Item::Text(self.fields[c].name.clone()).report(&mut out, 1, 2);
            out.push_str("</row><row r=\"2\">");
            row_label.report(&mut out, 2, 1);
            for (i, label) in self.fields[c].items.iter().enumerate() {
                label.report(&mut out, 2, i + 2);
            }
            total.report(&mut out, 2, last);
            2
        } else {
            row_label.report(&mut out, 1, 1);
            head.report(&mut out, 1, 2);
            1
        };
        out.push_str("</row>");
        for (i, line) in self.cells.iter().enumerate() {
            let row = i + headers + 1;
            write!(out, r#"<row r="{row}">"#).unwrap();
            self.fields[self.row]
                .items
                .get(i)
                .unwrap_or(&total)
                .report(&mut out, row, 1);
            for (j, stats) in line.iter().enumerate() {
                if let Some(x) = stats.result(function)? {
                    Item::Number(x).report(&mut out, row, j + 2);
                }
            }
            out.push_str("</row>");
        }
        out.push_str("</sheetData></worksheet>");
        Ok(out)
    }

    fn definition(&self, p: &Pivot, ns: &str, rel: &str) -> Result<String> {
        let (a, b) = p
            .range
            .split_once(':')
            .ok_or_else(|| invalid("invalid source"))?;
        let (a, b) = (Address::parse(a)?, Address::parse(b)?);
        let mut out = format!(
            r#"<pivotCacheDefinition xmlns="{ns}" xmlns:r="{rel}" r:id="rId1" saveData="1" createdVersion="6" refreshedVersion="6" minRefreshableVersion="3" recordCount="{}"><cacheSource type="worksheet"><worksheetSource ref="{}:{}" sheet="{}"/></cacheSource><cacheFields count="{}">"#,
            b.row - a.row,
            a.a1(),
            b.a1(),
            escape(&p.sheet),
            self.fields.len()
        );
        for field in &self.fields {
            field.cache(&mut out);
        }
        out.push_str("</cacheFields></pivotCacheDefinition>");
        Ok(out)
    }

    fn axis(&self, out: &mut String, axis: &str, index: usize) {
        let count = self.fields[index].items.len();
        write!(out,r#"<{axis}Fields count="1"><field x="{index}"/></{axis}Fields><{axis}Items count="{}">"#,count+1).unwrap();
        for n in 0..count {
            write!(out, r#"<i><x v="{n}"/></i>"#).unwrap();
        }
        write!(out, r#"<i t="grand"><x/></i></{axis}Items>"#).unwrap();
    }

    fn table(&self, ns: &str, id: u32) -> String {
        let mut out = format!(
            r#"<pivotTableDefinition xmlns="{ns}" name="RustyPivot{id}" cacheId="{id}" dataCaption="Значения" grandTotalCaption="Общий итог" updatedVersion="6" minRefreshableVersion="3" createdVersion="6" useAutoFormatting="1" compact="0" compactData="0" outline="0" outlineData="0"><location ref="{}" firstHeaderRow="1" firstDataRow="{}" firstDataCol="1"/><pivotFields count="{}">"#,
            self.reference,
            if self.column.is_some() { 2 } else { 1 },
            self.fields.len()
        );
        for (i, field) in self.fields.iter().enumerate() {
            if i == self.row || Some(i) == self.column {
                let axis = if i == self.row { "axisRow" } else { "axisCol" };
                write!(
                    out,
                    r#"<pivotField axis="{axis}" showAll="0"><items count="{}">"#,
                    field.items.len() + 1
                )
                .unwrap();
                for n in 0..field.items.len() {
                    write!(out, r#"<item x="{n}"/>"#).unwrap();
                }
                out.push_str(r#"<item t="default"/></items></pivotField>"#);
            } else if i == self.value {
                out.push_str(r#"<pivotField dataField="1" showAll="0"/>"#);
            } else {
                out.push_str(r#"<pivotField showAll="0"/>"#);
            }
        }
        out.push_str("</pivotFields>");
        self.axis(&mut out, "row", self.row);
        if let Some(column) = self.column {
            self.axis(&mut out, "col", column);
        } else {
            out.push_str(r#"<colItems count="1"><i t="data"><x/></i></colItems>"#);
        }
        write!(out,r#"<dataFields count="1"><dataField name="{}" fld="{}" subtotal="{}" baseField="0" baseItem="0"/></dataFields><pivotTableStyleInfo name="PivotStyleLight16" showRowHeaders="1" showColHeaders="1" showRowStripes="0" showColStripes="0" showLastColumn="1"/></pivotTableDefinition>"#,escape(&self.caption),self.value,self.subtotal).unwrap();
        out
    }
}

fn append(xml: &str, node: roxmltree::Node<'_, '_>, element: &str) -> Result<String> {
    let source = &xml[node.range()];
    if source.ends_with("/>") {
        let pos = node.range().end - 2;
        return Ok(format!(
            "{}>{element}</{}>{}",
            &xml[..pos],
            node.tag_name().name(),
            &xml[pos + 2..]
        ));
    }
    let pos = source
        .rfind("</")
        .ok_or_else(|| invalid("invalid parent element"))?
        + node.range().start;
    Ok(format!("{}{element}{}", &xml[..pos], &xml[pos..]))
}

fn rel_xml(rel: &str, kind: &str, target: &str) -> String {
    format!(
        r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{rel}/{kind}" Target="{target}"/></Relationships>"#
    )
}

fn sheet_link(path: &str) -> Result<String> {
    let file = path
        .strip_prefix("xl/worksheets/")
        .filter(|s| !s.contains('/'))
        .ok_or_else(|| invalid("expected standard worksheet part"))?;
    Ok(format!("xl/worksheets/_rels/{file}.rels"))
}

struct Parts {
    id: u32,
    table: String,
    cache: String,
    records: String,
    links: [(String, String); 3],
}

impl Parts {
    fn new(id: u32, path: &str, rel: &str) -> Result<Self> {
        let table = format!("xl/pivotTables/pivotTable{id}.xml");
        let cache = format!("xl/pivotCache/pivotCacheDefinition{id}.xml");
        let records = format!("xl/pivotCache/pivotCacheRecords{id}.xml");
        let links = [
            (
                sheet_link(path)?,
                rel_xml(rel, "pivotTable", &format!("../{}", &table[3..])),
            ),
            (
                format!("xl/pivotTables/_rels/pivotTable{id}.xml.rels"),
                rel_xml(rel, "pivotCacheDefinition", &format!("../{}", &cache[3..])),
            ),
            (
                format!("xl/pivotCache/_rels/pivotCacheDefinition{id}.xml.rels"),
                rel_xml(
                    rel,
                    "pivotCacheRecords",
                    &format!("pivotCacheRecords{id}.xml"),
                ),
            ),
        ];
        Ok(Self {
            id,
            table,
            cache,
            records,
            links,
        })
    }

    // A native Excel cache can be shared by multiple PivotTables. Changing just
    // one report in that case would invalidate the other tables' item indexes.
    fn check_ownership(&self, zip: &mut package::Archive<'_>, path: &str, rel: &str) -> Result<()> {
        let workbook = package::xml(zip, BOOK, 8 << 20)?;
        let book = Document::parse(&workbook)?;
        let id = self.id.to_string();
        let key = format!("roPivot{id}");
        let mut caches = book.descendants().filter(|n| {
            n.has_tag_name("pivotCache")
                && (n.attribute("cacheId") == Some(&id) || n.attribute((rel, "id")) == Some(&key))
        });
        if !caches.next().is_some_and(|n| {
            n.attribute("cacheId") == Some(&id) && n.attribute((rel, "id")) == Some(&key)
        }) || caches.next().is_some()
            || sheets(zip)?
                .values()
                .filter(|s| s.eq_ignore_ascii_case(path))
                .count()
                != 1
        {
            return Err(invalid(
                "pivot cache or worksheet is shared or disconnected",
            ));
        }
        let mut owners = vec![
            (path, RELS),
            (self.table.as_str(), self.links[0].0.as_str()),
            (self.cache.as_str(), self.links[1].0.as_str()),
            (self.cache.as_str(), RELS),
            (self.records.as_str(), self.links[2].0.as_str()),
        ];
        for i in 0..zip.len() {
            let file = zip.by_index_raw(i)?.name()?.into_owned();
            if !file.ends_with(".rels") {
                continue;
            }
            let dir = file.rsplit_once("/_rels/").map_or("", |(dir, _)| dir);
            let xml = package::xml(zip, &file, 8 << 20)?;
            let doc = Document::parse(&xml)?;
            for node in doc.root_element().children().filter(|n| {
                n.has_tag_name("Relationship") && n.attribute("TargetMode") != Some("External")
            }) {
                let target = node
                    .attribute("Target")
                    .ok_or_else(|| invalid("missing relationship target"))?;
                let part = charts::resolve(dir, target)?;
                if ![path, &self.table, &self.cache, &self.records]
                    .iter()
                    .any(|p| p.eq_ignore_ascii_case(&part))
                {
                    continue;
                }
                let index = owners
                    .iter()
                    .position(|&(p, from)| p == part && from == file)
                    .ok_or_else(|| invalid("cannot refresh a shared pivot cache or worksheet"))?;
                if file == RELS
                    && part == self.cache
                    && (node.attribute("Id") != Some(&key)
                        || node.attribute("Type")
                            != Some(format!("{rel}/pivotCacheDefinition").as_str()))
                {
                    return Err(invalid("pivot cache relationship changed"));
                }
                owners.swap_remove(index);
            }
        }
        if !owners.is_empty() {
            return Err(invalid("incomplete pivot relationships"));
        }
        Ok(())
    }

    fn allocate(
        zip: &mut package::Archive<'_>,
        path: &str,
        rel: &str,
        changes: &mut HashMap<String, String>,
    ) -> Result<Self> {
        let book = package::xml(zip, BOOK, 8 << 20)?;
        let rels = package::xml(zip, RELS, 8 << 20)?;
        let types = package::xml(zip, TYPES, 4 << 20)?;
        let doc = Document::parse(&book)?;
        let workbook = doc.root_element();
        let rdoc = Document::parse(&rels)?;
        let tdoc = Document::parse(&types)?;
        let mut next = 1u32;
        for node in workbook
            .descendants()
            .filter(|n| n.has_tag_name("pivotCache"))
        {
            let id = node
                .attribute("cacheId")
                .and_then(|s| s.parse::<u32>().ok())
                .ok_or_else(|| invalid("invalid cache ID"))?;
            next = next.max(id.saturating_add(1));
        }
        let parts = loop {
            let part = Self::new(next, path, rel)?;
            let key = format!("roPivot{next}");
            if [
                &part.table,
                &part.cache,
                &part.records,
                &part.links[1].0,
                &part.links[2].0,
            ]
            .iter()
            .all(|s| zip.index_for_name(s).is_none())
                && !rdoc.descendants().any(|n| n.attribute("Id") == Some(&key))
            {
                break part;
            }
            next = next
                .checked_add(1)
                .ok_or_else(|| invalid("no free pivot cache ID"))?;
        };
        let item =
            format!(r#"<pivotCache xmlns:r="{rel}" cacheId="{next}" r:id="roPivot{next}"/>"#);
        let updated =
            if let Some(group) = workbook.children().find(|n| n.has_tag_name("pivotCaches")) {
                append(&book, group, &item)?
            } else {
                let wrap = format!("<pivotCaches>{item}</pivotCaches>");
                if let Some(node) = workbook.children().find(|n| {
                    matches!(
                        n.tag_name().name(),
                        "smartTagPr"
                            | "smartTagTypes"
                            | "webPublishing"
                            | "fileRecoveryPr"
                            | "webPublishObjects"
                            | "extLst"
                    )
                }) {
                    let mut out = book.clone();
                    out.insert_str(node.range().start, &wrap);
                    out
                } else {
                    append(&book, workbook, &wrap)?
                }
            };
        changes.insert(BOOK.to_owned(), updated);
        let link = format!(
            r#"<Relationship Id="roPivot{next}" Type="{rel}/pivotCacheDefinition" Target="{}"/>"#,
            &parts.cache[3..]
        );
        changes.insert(RELS.to_owned(), append(&rels, rdoc.root_element(), &link)?);
        let mut overrides = String::new();
        for (part, kind) in [
            (&parts.table, "pivotTable"),
            (&parts.cache, "pivotCacheDefinition"),
            (&parts.records, "pivotCacheRecords"),
        ] {
            write!(overrides,r#"<Override PartName="/{part}" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.{kind}+xml"/>"#).unwrap();
        }
        changes.insert(
            TYPES.to_owned(),
            append(&types, tdoc.root_element(), &overrides)?,
        );
        Ok(parts)
    }
}

fn sheet_path(zip: &mut package::Archive<'_>, sheet: &str) -> Result<String> {
    let path = sheets(zip)?
        .remove(sheet)
        .ok_or_else(|| invalid("unknown worksheet"))?;
    let xml = package::xml(zip, &path, 32 << 20)?;
    let doc = Document::parse(&xml)?;
    if doc
        .descendants()
        .any(|n| n.has_tag_name("sheetProtection") || n.has_tag_name("protectedRanges"))
    {
        return Err(invalid("protected worksheet"));
    }
    let book = package::xml(zip, BOOK, 8 << 20)?;
    let doc = Document::parse(&book)?;
    if layout::workbook_protected(doc.root_element())
        || doc.descendants().any(|n| {
            n.has_tag_name("sheet")
                && n.attribute("name") == Some(sheet)
                && n.attribute("state").is_some_and(|s| s != "visible")
        })
    {
        return Err(invalid("protected workbook or hidden pivot sheet"));
    }
    Ok(path)
}

fn fingerprint(spec: &str, sheet: &str, table: &str, cache: &str, records: &str) -> String {
    let mut tag = String::from("<!--RustyPivot ");
    tag.push_str(spec);
    for xml in [sheet, table, cache, records] {
        tag.push(' ');
        tag.push_str(&crate::recovery::digest(xml.as_bytes()));
    }
    tag.push_str("-->");
    tag
}

impl crate::Session {
    pub fn pivot_table(&mut self, p: &Pivot) -> Result<Json> {
        self.apply_pivot(p, None)
    }

    /// Refresh only unmodified, private caches from reports created here.
    pub fn refresh_pivot(&mut self, sheet: &str) -> Result<Json> {
        let (p, id) = {
            let mut zip = ZipArchive::new(Cursor::new(self.bytes()))?;
            let path = sheet_path(&mut zip, sheet)?;
            let link = package::xml(&mut zip, &sheet_link(&path)?, 1 << 20)?;
            let doc = Document::parse(&link)?;
            let id = doc
                .descendants()
                .find_map(|n| {
                    n.attribute("Target")?
                        .strip_prefix("../pivotTables/pivotTable")?
                        .strip_suffix(".xml")?
                        .parse::<u32>()
                        .ok()
                })
                .ok_or_else(|| invalid("expected a Rusty Office pivot sheet"))?;
            let rel = if self.strict { R_STRICT } else { R_NORMAL };
            let parts = Parts::new(id, &path, rel)?;
            parts.check_ownership(&mut zip, &path, rel)?;
            for (file, expected) in &parts.links {
                if package::xml(&mut zip, file, 1 << 20)? != *expected {
                    return Err(invalid("pivot relationships have changed"));
                }
            }
            let xml = package::xml(&mut zip, &parts.table, 8 << 20)?;
            let (table, tag) = xml
                .rsplit_once("<!--RustyPivot ")
                .ok_or_else(|| invalid("expected a Rusty Office pivot table"))?;
            let spec = tag
                .split_whitespace()
                .next()
                .ok_or_else(|| invalid("missing pivot settings"))?;
            let dest = package::xml(&mut zip, &path, 32 << 20)?;
            let cache = package::xml(&mut zip, &parts.cache, 32 << 20)?;
            let records = package::xml(&mut zip, &parts.records, 8 << 20)?;
            let expected = fingerprint(spec, &dest, table, &cache, &records);
            if xml[table.len()..] != expected {
                return Err(invalid(
                    "pivot report edited since creation; create a new report",
                ));
            }
            let p: Pivot = serde_json::from_slice(
                &STANDARD
                    .decode(spec)
                    .map_err(|_| invalid("invalid pivot settings"))?,
            )?;
            if p.target != sheet || p.sheet.eq_ignore_ascii_case(sheet) {
                return Err(invalid("changed pivot destination"));
            }
            (p, id)
        };
        self.apply_pivot(&p, Some(id))
    }

    fn apply_pivot(&mut self, p: &Pivot, refresh: Option<u32>) -> Result<Json> {
        if self.format.is_word() || self.read_only || requires_excel_recalc(self.bytes())? {
            return Err(invalid("expected editable, calculated workbook"));
        }
        let (ns, rel) = if self.strict {
            (SHEET.0, R_STRICT)
        } else {
            (SHEET.1, R_NORMAL)
        };
        sheet_path(&mut ZipArchive::new(Cursor::new(self.bytes()))?, &p.sheet)?;
        let report = Report::build(p, self.workbook()?, ns)?;
        let dest = report.worksheet(ns, p.function)?;
        let cache = report.definition(p, ns, rel)?;
        let bytes = if refresh.is_some() {
            self.snapshot()
        } else {
            layout::add_sheet(self.bytes(), &p.target)?.into()
        };
        let mut zip = ZipArchive::new(Cursor::new(&*bytes))?;
        let path = sheet_path(&mut zip, &p.target)?;
        let mut changes = HashMap::new();
        let parts = if let Some(id) = refresh {
            Parts::new(id, &path, rel)?
        } else {
            Parts::allocate(&mut zip, &path, rel, &mut changes)?
        };
        let mut table = report.table(ns, parts.id);
        let spec = STANDARD.encode(serde_json::to_vec(p)?);
        let tag = fingerprint(&spec, &dest, &table, &cache, &report.records);
        table.push_str(&tag);
        changes.insert(path, dest);
        let mut additions = vec![
            (parts.table, table),
            (parts.cache, cache),
            (parts.records, report.records),
        ];
        if refresh.is_some() {
            changes.extend(additions.drain(..));
        } else {
            additions.extend(parts.links);
        }
        let data: Arc<[u8]> = package::patch_with_parts(
            &bytes,
            changes,
            additions
                .iter()
                .map(|(name, xml)| (name.as_str(), xml.as_bytes())),
        )?
        .into();
        if refresh.is_some() && self.bytes() != data.as_ref() {
            // Formulas on other sheets may depend on the materialized totals.
            let model = Box::new(open(self.format, data.clone())?);
            let (model, bytes, calculation) = apply(self.format, &data, model, &[])?;
            if calculation.requires_excel_recalc
                || !calculation.unknown_functions.is_empty()
                || calculation.external_links_used > 0
                || !matches!(
                    calculation.coverage,
                    formualizer::workbook::SourceCalculationCoverage::Complete
                )
            {
                return Err(invalid("pivot refresh requires a complete calculation"));
            }
            p.verify_source(self.workbook()?, &model.workbook)?;
            self.commit(crate::Model::Excel(model), bytes.into())?;
        } else {
            let model = Box::new(open(self.format, data.clone())?);
            p.verify_source(self.workbook()?, &model.workbook)?;
            self.commit(crate::Model::Excel(model), data)?;
        }
        Ok(
            json!({"sheet":p.target,"range":report.reference,"cache_id":parts.id,"name": format!("RustyPivot{}",parts.id),"refreshed":refresh.is_some()}),
        )
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn refresh_must_not_overwrite_cache_shared_by_another_report() -> Result<()> {
        let mut file = rust_xlsxwriter::Workbook::new();
        file.add_worksheet()
            .write(0, 0, "City")?
            .write(0, 1, "Value")?
            .write(1, 0, "London")?
            .write(1, 1, 10)?;
        let mut doc = crate::Session::from_workbook(&mut file)?;
        for target in ["Report1", "Report2"] {
            doc.pivot_table(&Pivot {
                sheet: "Sheet1".into(),
                range: "A1:B2".into(),
                row: 1,
                column: None,
                value: 2,
                function: Function::Count,
                target: target.into(),
            })?;
        }
        let mut zip = ZipArchive::new(Cursor::new(doc.bytes()))?;
        let link = "xl/pivotTables/_rels/pivotTable2.xml.rels";
        let part = package::xml(&mut zip, link, 1 << 20)?.replace("Definition2", "Definition1");
        let bytes = package::patch(doc.bytes(), HashMap::from([(link.to_owned(), part)]))?;
        let mut shared = crate::Session::from_bytes(bytes)?;
        let before = shared.snapshot();
        assert!(shared.refresh_pivot("Report1").is_err());
        assert_eq!(shared.bytes(), &*before);
        Ok(())
    }
}
