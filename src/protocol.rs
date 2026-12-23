//! Version 1 JSON requests shared by the native library and the command line.
//! File operations are intentionally separate from untrusted document content.
use crate::excel::layout::clipboard::{Clip, Mode};
use crate::{Error, Result, Session, excel, invalid, recovery::Recovery, word};
use serde::Deserialize;
use serde_json::{Value, json};
use std::path::PathBuf;

#[derive(Debug, Deserialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
pub enum Request {
    Info,
    Compatibility,
    ReviewChanges,
    WordStories,
    ReviewDecision {
        revision: Option<u64>,
        id: Option<i64>,
        accept: bool,
    },
    TrackChange {
        revision: Option<u64>,
        change: crate::review::TrackedEdit,
    },
    ShiftCells {
        revision: Option<u64>,
        sheet: String,
        axis: excel::structure::Axis,
        index: u32,
        count: u32,
        delete: bool,
    },
    SheetPictures {
        sheet: String,
    },
    EditSheetPicture {
        revision: Option<u64>,
        sheet: String,
        picture: excel::pictures::PictureEdit,
    },
    EditChart {
        revision: Option<u64>,
        sheet: String,
        chart: excel::charts::ChartEdit,
    },
    PivotTable {
        revision: Option<u64>,
        pivot: excel::pivot::Pivot,
    },
    RefreshPivot {
        revision: Option<u64>,
        sheet: String,
    },
    SortRange {
        revision: Option<u64>,
        sheet: String,
        range: String,
        column: u32,
        header: bool,
        descending: bool,
        #[serde(default)]
        then_by: Vec<excel::sort::SortLevel>,
        #[serde(default)]
        case_sensitive: bool,
    },
    RenameSheet {
        revision: Option<u64>,
        sheet: String,
        name: String,
    },
    AddSheet {
        revision: Option<u64>,
        name: String,
    },
    Layout {
        sheet: String,
    },
    ChangeLayout {
        revision: Option<u64>,
        sheet: String,
        changes: Vec<excel::layout::Change>,
    },
    Text,
    Paragraphs {
        start: usize,
        count: usize,
    },
    Table {
        index: usize,
    },
    TableStyles,
    TableProperties,
    Comments,
    Pages,
    InsertPictures {
        revision: Option<u64>,
        pictures: Vec<word::pictures::Picture>,
    },
    EquationPreview {
        latex: String,
    },
    Sections,
    CopyWord {
        range: word::clipboard::Selection,
    },
    Rendering,
    Word {
        revision: Option<u64>,
        edits: Vec<word::Edit>,
    },
    Excel {
        revision: Option<u64>,
        edits: Vec<excel::Edit>,
    },
    CopyRange {
        sheet: String,
        at: String,
        rows: usize,
        columns: usize,
    },
    PasteRange {
        revision: Option<u64>,
        sheet: String,
        at: String,
        content: Clip,
        mode: Mode,
    },
    PasteTsv {
        revision: Option<u64>,
        sheet: String,
        at: String,
        text: String,
    },
    Range {
        sheet: String,
        at: String,
        rows: usize,
        columns: usize,
    },
    Undo {
        revision: Option<u64>,
    },
    Redo {
        revision: Option<u64>,
    },
}

#[derive(Debug, Deserialize)]
#[serde(tag = "format", rename_all = "snake_case", deny_unknown_fields)]
pub enum Export {
    Original,
    Pdf,
    Html,
    Markdown,
    Png { page: usize, dpi: f64 },
    Txt,
    Odt,
    Rtf,
}

impl Session {
    fn check(&self, revision: Option<u64>) -> Result<()> {
        if revision.is_some_and(|r| r != self.revision()) {
            return Err(Error::Conflict);
        }
        Ok(())
    }

    pub fn execute(&mut self, req: Request) -> Result<Value> {
        let result = match req {
            Request::Compatibility => self.compatibility_report()?,
            Request::ReviewChanges => self.review_changes()?,
            Request::WordStories => {
                self.word()?;
                word::word_stories(self.bytes(), self.is_strict())?
            }
            Request::ReviewDecision {
                revision,
                id,
                accept,
            } => {
                self.check(revision)?;
                self.review_decision(id, accept)?
            }
            Request::TrackChange { revision, change } => {
                self.check(revision)?;
                self.track_change(&change)?
            }
            Request::ShiftCells {
                revision,
                sheet,
                axis,
                index,
                count,
                delete,
            } => {
                self.check(revision)?;
                json!(self.shift_cells(&sheet, axis, index, count, delete)?)
            }
            Request::SheetPictures { sheet } => self.sheet_pictures(&sheet)?,
            Request::EditSheetPicture {
                revision,
                sheet,
                picture,
            } => {
                self.check(revision)?;
                self.edit_sheet_picture(&sheet, &picture)?
            }
            Request::EditChart {
                revision,
                sheet,
                chart,
            } => {
                self.check(revision)?;
                self.edit_chart(&sheet, &chart)?
            }
            Request::PivotTable { revision, pivot } => {
                self.check(revision)?;
                self.pivot_table(&pivot)?
            }
            Request::RefreshPivot { revision, sheet } => {
                self.check(revision)?;
                self.refresh_pivot(&sheet)?
            }
            Request::Layout { sheet } => excel::layout::inspect(self.bytes(), &sheet)?,
            Request::ChangeLayout {
                revision,
                sheet,
                changes,
            } => {
                self.check(revision)?;
                self.change_layout(&sheet, &changes)?;
                Value::Null
            }
            Request::SortRange {
                revision,
                sheet,
                range,
                column,
                header,
                descending,
                mut then_by,
                case_sensitive,
            } => {
                self.check(revision)?;
                then_by.insert(0, excel::sort::SortLevel { column, descending });
                json!(self.sort_range_by(&sheet, &range, &then_by, header, case_sensitive)?)
            }
            Request::RenameSheet {
                revision,
                sheet,
                name,
            } => {
                self.check(revision)?;
                self.rename_sheet(&sheet, &name)?;
                json!(self.workbook()?.sheet_names())
            }
            Request::AddSheet { revision, name } => {
                self.check(revision)?;
                self.add_sheet(&name)?;
                json!(self.workbook()?.sheet_names())
            }
            Request::Info => {
                let mut info = json!({"format":self.format(),"strict":self.is_strict(),"read_only":self.is_read_only(),
                    "can_undo":self.can_undo(),"can_redo":self.can_redo(),"bytes":self.bytes().len()});
                if self.format().is_word() {
                    let doc = self.word()?;
                    info["paragraphs"] = json!(doc.paragraph_count());
                    info["tables"] = json!(doc.table_count());
                    info["comments"] = json!(doc.comments().len());
                    info["revisions"] = json!(doc.revisions().len());
                    info["header"] = json!(doc.header_text());
                    info["footer"] = json!(doc.footer_text());
                } else {
                    info["sheets"] = json!(self.workbook()?.sheet_names());
                    let chart_sheets = excel::chart_sheets(self.bytes())?;
                    if !chart_sheets.is_empty() {
                        info["chart_sheets"] = json!(chart_sheets);
                    }
                    info["requires_excel_recalc"] =
                        json!(excel::requires_excel_recalc(self.bytes())?);
                }
                info
            }
            Request::Text => json!(self.word()?.text()),
            Request::InsertPictures { revision, pictures } => {
                self.check(revision)?;
                self.insert_pictures(&pictures)?;
                json!(pictures.len())
            }
            Request::EquationPreview { latex } => word::equations::preview(&latex)?,
            Request::Paragraphs { start, count } => word::paragraphs(self.word()?, start, count)?,
            Request::Table { index } => word::table(self.word()?, index)?,
            Request::TableProperties => {
                if !self.format().is_word() {
                    return Err(invalid("expected a Word document"));
                }
                word::table_properties(self.bytes(), self.is_strict())?
            }
            Request::TableStyles => {
                if !self.format().is_word() {
                    return Err(invalid("expected a Word document"));
                }
                word::table_styles(self.bytes(), self.is_strict())?
            }
            Request::Comments => Value::Array(
                self.word()?
                    .comments()
                    .iter()
                    .map(|c| {
                        json!({
                            "id":c.id(),"author":c.author(),"text":c.text(),"date":c.date()
                        })
                    })
                    .collect(),
            ),
            Request::CopyWord { range } => json!(word::clipboard::copy(self.word()?, range)?),
            Request::Sections => word::pages::inspect(self.word()?),
            Request::Pages => json!(self.page_count()?),
            Request::Rendering => self.rendering()?,
            Request::Word { revision, edits } => {
                self.check(revision)?;
                Value::Array(self.edit_paragraphs(&edits)?)
            }
            Request::Excel { revision, edits } => {
                self.check(revision)?;
                json!(self.edit_excel(&edits)?)
            }
            Request::CopyRange {
                sheet,
                at,
                rows,
                columns,
            } => json!(self.copy_range(&sheet, &at, rows, columns)?),
            Request::PasteRange {
                revision,
                sheet,
                at,
                content,
                mode,
            } => {
                self.check(revision)?;
                json!(self.paste_range(&sheet, &at, content, mode)?)
            }
            Request::PasteTsv {
                revision,
                sheet,
                at,
                text,
            } => {
                self.check(revision)?;
                json!(self.paste_range(&sheet, &at, Clip::from_tsv(&text)?, Mode::Values)?)
            }
            Request::Range {
                sheet,
                at,
                rows,
                columns,
            } => self.sheet_range(&sheet, &at, rows, columns)?,
            Request::Undo { revision } => {
                self.check(revision)?;
                self.undo()?;
                Value::Null
            }
            Request::Redo { revision } => {
                self.check(revision)?;
                self.redo()?;
                Value::Null
            }
        };
        Ok(json!({"revision":self.revision(),"result":result}))
    }

    pub fn request(&mut self, request: &[u8]) -> Result<Vec<u8>> {
        let req = serde_json::from_slice(request)?;
        Ok(serde_json::to_vec(&self.execute(req)?)?)
    }

    pub fn export(&mut self, format: Export) -> Result<Vec<u8>> {
        Ok(match format {
            Export::Original => self.bytes().to_vec(),
            Export::Txt => self.word()?.text().into_bytes(),
            Export::Pdf => self.print_pdf()?,
            Export::Html => self.word()?.to_html().into_bytes(),
            Export::Markdown => self.word()?.to_markdown().into_bytes(),
            Export::Rtf => self.word()?.to_rtf_bytes()?.bytes,
            Export::Odt => self.word()?.to_odt_bytes()?.bytes,
            Export::Png { page, dpi } => self.preview(page, dpi)?,
        })
    }
}

/// File commands for trusted host applications. A path argument locates a
/// sibling recovery store, even when the original document has been deleted.
#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
pub enum FileRequest {
    NewWord,
    FromTemplate {
        path: PathBuf,
    },
    SaveTemplate {
        path: PathBuf,
    },
    ConfigureRendering {
        settings: crate::render::Settings,
    },
    NewExcel {
        #[serde(default)]
        sheets: Vec<String>,
    },
    ImportLegacy {
        path: PathBuf,
    },
    Open {
        path: PathBuf,
    },
    Save {
        path: PathBuf,
    },
    Backup {
        directory: PathBuf,
    },
    Drafts {
        directory: Option<PathBuf>,
    },
    DraftVersions {
        directory: PathBuf,
    },
    RecoverDraft {
        directory: PathBuf,
        id: Option<String>,
    },
    Versions {
        path: PathBuf,
    },
    Recover {
        path: PathBuf,
        id: Option<String>,
    },
}

pub fn file_command(session: &mut Option<Session>, req: FileRequest) -> Result<Value> {
    match req {
        FileRequest::ConfigureRendering { settings } => {
            active(session)?.configure_rendering(settings)?
        }
        FileRequest::FromTemplate { path } => *session = Some(Session::from_template(path)?),
        FileRequest::SaveTemplate { path } => active(session)?.as_template()?.save(path)?,
        FileRequest::NewWord => *session = Some(Session::new_word()?),
        FileRequest::NewExcel { sheets } => *session = Some(Session::new_excel(&sheets)?),
        FileRequest::ImportLegacy { path } => *session = Some(Session::import_legacy(path)?),
        FileRequest::Open { path } => *session = Some(Session::open(path)?),
        FileRequest::Save { path } => active(session)?.save(path)?,
        FileRequest::Backup { directory } => {
            let id = Recovery::in_directory(directory).backup(active(session)?)?;
            return Ok(json!({"id": id}));
        }
        FileRequest::Drafts { directory } => {
            active(session)?.set_recovery(directory.map(Recovery::in_directory))
        }
        FileRequest::DraftVersions { directory } => {
            return Ok(json!(Recovery::in_directory(directory).versions()?));
        }
        FileRequest::RecoverDraft { directory, id } => {
            let store = Recovery::in_directory(directory);
            let mut draft = match id {
                Some(id) => store.recover(&id)?,
                None => store.latest()?,
            };
            draft.set_recovery(Some(store));
            *session = Some(draft);
        }
        FileRequest::Versions { path } => return Ok(json!(Recovery::for_path(path)?.versions()?)),
        FileRequest::Recover { path, id } => {
            let store = Recovery::for_path(path)?;
            *session = Some(match id {
                Some(id) => store.recover(&id)?,
                None => store.latest()?,
            });
        }
    }
    active(session)?.execute(Request::Info)
}

pub(crate) fn active(session: &mut Option<Session>) -> Result<&mut Session> {
    session
        .as_mut()
        .ok_or_else(|| invalid("no active document"))
}
