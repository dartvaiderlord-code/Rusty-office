//! Rusty-office — local, transactional document sessions for desktop and mobile.
//! See the examples for the high-level edit protocol and native model API.
mod compatibility;
pub mod excel;
mod ffi;
mod namespaces;
mod package;
pub mod paper;
pub mod protocol;
pub mod recovery;
pub mod render;
pub mod review;
mod templates;
pub mod word;

use recovery::Recovery;
use serde::{Deserialize, Serialize};
use std::collections::VecDeque;
use std::path::{Path, PathBuf};
use std::sync::Arc;
pub use {formualizer, rdocx, rust_xlsxwriter};

#[derive(Debug, thiserror::Error)]
pub enum Error {
    #[error("I/O: {0}")]
    Io(#[from] std::io::Error),
    #[error("ZIP: {0}")]
    Zip(#[from] zip::result::ZipError),
    #[error("XML: {0}")]
    Xml(#[from] roxmltree::Error),
    #[error("Word: {0}")]
    Word(#[from] rdocx::Error),
    #[error("Excel: {0}")]
    Excel(#[from] formualizer::workbook::IoError),
    #[error("XLSX writer: {0}")]
    Writer(#[from] rust_xlsxwriter::XlsxError),
    #[error("JSON: {0}")]
    Json(#[from] serde_json::Error),
    #[error("{0}")]
    Invalid(String),
    #[error("document changed since it was read")]
    Conflict,
}
pub type Result<T> = std::result::Result<T, Error>;
fn invalid(message: impl Into<String>) -> Error {
    Error::Invalid(message.into())
}

#[derive(Clone, Copy, PartialEq, Eq, Debug, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Format {
    Docx,
    Docm,
    Dotx,
    Dotm,
    Xlsx,
    Xlsm,
    Xltx,
    Xltm,
}

impl Format {
    pub fn is_word(self) -> bool {
        matches!(self, Self::Docx | Self::Dotx | Self::Docm | Self::Dotm)
    }
    pub fn extension(self) -> &'static str {
        match self {
            Self::Docx => "docx",
            Self::Docm => "docm",
            Self::Dotx => "dotx",
            Self::Dotm => "dotm",
            Self::Xlsx => "xlsx",
            Self::Xlsm => "xlsm",
            Self::Xltx => "xltx",
            Self::Xltm => "xltm",
        }
    }
}

enum Model {
    Word(Box<rdocx::Document>),
    Excel(Box<excel::Book>),
}
impl Model {
    fn load(format: Format, strict: bool, bytes: Arc<[u8]>) -> Result<Self> {
        if format.is_word() {
            Ok(Self::Word(Box::new(word::open(&bytes, strict)?)))
        } else {
            Ok(Self::Excel(Box::new(excel::open(format, bytes)?)))
        }
    }
}

#[derive(Default)]
struct History {
    items: VecDeque<Arc<[u8]>>,
    size: usize,
}
impl History {
    fn push(&mut self, data: Arc<[u8]>) {
        self.size += data.len();
        self.items.push_back(data);
        while self.size > 64 << 20 || self.items.len() > 64 {
            self.size -= self.items.pop_front().unwrap().len();
        }
    }
    fn pop(&mut self) -> Option<Arc<[u8]>> {
        let data = self.items.pop_back()?;
        self.size -= data.len();
        Some(data)
    }
}

/// One session per open document. Keep it on a single worker thread. Queries
/// share the decoded model. Commits retain bounded compressed history.
pub struct Session {
    format: Format,
    read_only: bool,
    strict: bool,
    data: Arc<[u8]>,
    model: Option<Model>,
    revision: u64,
    undo: History,
    redo: History,
    origin: Option<(PathBuf, String)>,
    drafts: Option<Recovery>,
    renderer: render::Renderer,
}

impl Session {
    /// File sessions automatically checkpoint successful transactions.
    pub fn open(path: impl AsRef<Path>) -> Result<Self> {
        let path = std::path::absolute(path)?;
        let mut session = Self::from_bytes(package::read_file(&path)?)?;
        session.drafts = Some(Recovery::for_path(&path)?);
        session.origin = Some((path, recovery::digest(&session.data)));
        Ok(session)
    }

    /// Byte sessions never access the filesystem unless explicitly bound.
    pub fn from_bytes(data: impl Into<Arc<[u8]>>) -> Result<Self> {
        let data = data.into();
        let (format, signed, strict) = package::inspect(&data)?;
        let model = Some(Model::load(format, strict, data.clone())?);
        let protected = matches!(&model,Some(Model::Word(d)) if d.document_protection().is_some_and(|p|p.enforcement==Some(true)));
        Ok(Self {
            format,
            read_only: signed || protected,
            strict,
            data,
            model,
            revision: 0,
            undo: History::default(),
            redo: History::default(),
            origin: None,
            drafts: None,
            renderer: render::Renderer::default(),
        })
    }

    pub fn new_word() -> Result<Self> {
        use rdocx::{Document, WordCreationProfile, WordPackageClass};
        Self::from_bytes(
            Document::new_with_profile(WordCreationProfile::WordCompatible(
                WordPackageClass::Document,
            ))
            .to_bytes()?,
        )
    }

    pub fn new_excel(names: &[String]) -> Result<Self> {
        let mut book = rust_xlsxwriter::Workbook::new();
        if names.is_empty() {
            book.add_worksheet();
        }
        for name in names {
            book.add_worksheet().set_name(name)?;
        }
        Self::from_workbook(&mut book)
    }

    /// Ingest styled workbooks with charts, validation, conditional formatting,
    /// print settings, panes, etc. using the native authoring API.
    pub fn from_workbook(book: &mut rust_xlsxwriter::Workbook) -> Result<Self> {
        let mut session = Self::from_bytes(book.save_to_buffer()?)?;
        // A newly authored workbook may have placeholder caches from the writer.
        // Materialize the first calculation, keeping opened files byte-exact.
        if session.format == Format::Xlsx
            && !session.is_read_only()
            && let Some(Model::Excel(book)) = &session.model
        {
            let bytes = book.authored_bytes(&session.data)?;
            package::check_size(bytes.len())?;
            session.data = bytes.into();
        }
        Ok(session)
    }

    pub fn format(&self) -> Format {
        self.format
    }
    pub fn revision(&self) -> u64 {
        self.revision
    }
    /// True for the Strict main document relationship.
    pub fn is_strict(&self) -> bool {
        self.strict
    }
    pub fn is_read_only(&self) -> bool {
        self.read_only
    }
    pub fn can_undo(&self) -> bool {
        !self.undo.items.is_empty()
    }
    pub fn can_redo(&self) -> bool {
        !self.redo.items.is_empty()
    }
    pub fn bytes(&self) -> &[u8] {
        &self.data
    }
    pub fn snapshot(&self) -> Arc<[u8]> {
        self.data.clone()
    }

    /// Choose a private per-document draft directory, including for untitled documents.
    pub fn set_recovery(&mut self, recovery: Option<Recovery>) {
        self.drafts = recovery;
    }

    /// Destination must match the package class. An existing version is backed up first.
    pub fn save(&mut self, path: impl AsRef<Path>) -> Result<()> {
        let path = std::path::absolute(path)?;
        if !path
            .extension()
            .is_some_and(|s| s.eq_ignore_ascii_case(self.format.extension()))
        {
            return Err(invalid(format!(
                "expected .{} destination",
                self.format.extension()
            )));
        }
        let expected = self
            .origin
            .as_ref()
            .filter(|(p, _)| p == &path)
            .map(|(_, hash)| hash.as_str());
        let store = Recovery::for_path(&path)?;
        store.publish(&path, &self.data, expected)?;
        self.drafts = Some(store);
        self.origin = Some((path, recovery::digest(&self.data)));
        Ok(())
    }

    fn ensure_model(&mut self) -> Result<()> {
        if self.model.is_none() {
            self.model = Some(Model::load(self.format, self.strict, self.data.clone())?);
        }
        Ok(())
    }
    pub fn word(&mut self) -> Result<&rdocx::Document> {
        self.ensure_model()?;
        match &self.model {
            Some(Model::Word(doc)) => Ok(doc),
            _ => Err(invalid("expected a Word document")),
        }
    }
    pub fn workbook(&mut self) -> Result<&formualizer::Workbook> {
        self.ensure_model()?;
        match &self.model {
            Some(Model::Excel(book)) => Ok(&book.workbook),
            _ => Err(invalid("expected an Excel workbook")),
        }
    }
    fn begin(&mut self) -> Result<Model> {
        if self.read_only {
            return Err(invalid("signed or protected packages are read-only"));
        }
        self.ensure_model()?;
        // Taking the cache means a failed edit drops only the uncommitted
        // working model. The exact previous package remains authoritative.
        Ok(self.model.take().unwrap())
    }
    fn checkpoint(&self, data: &[u8]) -> Result<()> {
        if let Some(store) = &self.drafts {
            store.checkpoint(data)?;
        }
        Ok(())
    }
    fn commit(&mut self, model: Model, data: Arc<[u8]>) -> Result<()> {
        if data != self.data {
            if package::inspect(&data)? != (self.format, false, self.strict) {
                return Err(invalid("package class changed"));
            }
            self.checkpoint(&data)?;
            self.undo.push(std::mem::replace(&mut self.data, data));
            self.redo = History::default();
            self.renderer.invalidate();
            self.revision += 1;
        }
        self.model = Some(model);
        Ok(())
    }

    /// Patch existing text or append plain paragraphs without rebuilding
    /// unrelated XML. Other edits use the rich Word model.
    pub fn edit_paragraphs(&mut self, edits: &[word::Edit]) -> Result<Vec<serde_json::Value>> {
        if edits.is_empty() {
            self.word()?;
            return Ok(Vec::new());
        }
        if edits.iter().any(word::is_patch) {
            if !self.format.is_word() || self.read_only {
                return Err(invalid("expected editable Word document"));
            }
            let data: Arc<[u8]> = word::patch_text(&self.data, self.strict, edits)?.into();
            let model = Model::load(self.format, self.strict, data.clone())?;
            self.commit(model, data)?;
            return Ok(vec![serde_json::Value::Null; edits.len()]);
        }
        if self.format.is_word()
            && !self.read_only
            && edits
                .iter()
                .all(|edit| matches!(edit, word::Edit::Paragraph { .. }))
            && let Some(data) = word::append(&self.data, self.strict, edits)?
        {
            let data: Arc<[u8]> = data.into();
            let model = Model::load(self.format, self.strict, data.clone())?;
            self.commit(model, data)?;
            return Ok(vec![serde_json::Value::Null; edits.len()]);
        }
        self.word_transaction(|d| word::apply(d, edits), edits)
    }
    /// Apply native Word operations as a single transaction and undo unit.
    pub fn edit_word<T>(
        &mut self,
        edit: impl FnOnce(&mut rdocx::Document) -> Result<T>,
    ) -> Result<T> {
        self.word_transaction(edit, &[])
    }
    fn word_transaction<T>(
        &mut self,
        edit: impl FnOnce(&mut rdocx::Document) -> Result<T>,
        inputs: &[word::Edit],
    ) -> Result<T> {
        if self.format.is_word() && self.strict {
            return Err(invalid(
                "Strict Word editing supports appending plain paragraphs and patching selected text and formatting",
            ));
        }
        let Model::Word(mut doc) = self.begin()? else {
            return Err(invalid("expected a Word document"));
        };
        let result = edit(&mut doc)?;
        let mut data = doc.to_bytes()?;
        if let Some(normalized) = word::controls(&data, inputs)? {
            *doc = word::open(&normalized, false)?;
            data = normalized;
        }
        self.commit(Model::Word(doc), data.into())?;
        Ok(result)
    }
    /// Recalculate the entire batch before committing. No partial edits are published on error.
    pub fn edit_excel(&mut self, edits: &[excel::Edit]) -> Result<excel::Calculation> {
        let Model::Excel(book) = self.begin()? else {
            return Err(invalid("expected an Excel workbook"));
        };
        let (book, data, report) = excel::apply(self.format, &self.data, book, edits)?;
        self.commit(Model::Excel(book), data.into())?;
        Ok(report)
    }
    pub fn copy_range(
        &mut self,
        sheet: &str,
        at: &str,
        rows: usize,
        columns: usize,
    ) -> Result<excel::layout::clipboard::Clip> {
        let bytes = self.snapshot();
        excel::layout::clipboard::copy(self.workbook()?, &bytes, sheet, at, rows, columns)
    }

    /// Format and value changes share one commit, including after a recalculation.
    pub fn paste_range(
        &mut self,
        sheet: &str,
        at: &str,
        clip: excel::layout::clipboard::Clip,
        mode: excel::layout::clipboard::Mode,
    ) -> Result<Option<excel::Calculation>> {
        use excel::layout::clipboard::{self, Mode};
        let mut clip = clip;
        let (rows, cols) = clip.prepare(at, mode)?;
        let Model::Excel(book) = self.begin()? else {
            return Err(invalid("expected an Excel workbook"));
        };
        let (data, report) = if mode == Mode::Formats {
            (self.snapshot(), None)
        } else {
            let edit = excel::Edit {
                sheet: sheet.to_owned(),
                at: at.to_owned(),
                values: clip.values,
            };
            let (book, data, report) = excel::apply(self.format, &self.data, book, &[edit])?;
            if matches!(mode, Mode::Values | Mode::Formulas)
                || (matches!(mode, Mode::All | Mode::Move) && clip.formatting.is_none())
            {
                self.commit(Model::Excel(book), data.into())?;
                return Ok(Some(report));
            }
            (data.into(), Some(report))
        };
        let formatting = clip
            .formatting
            .as_ref()
            .ok_or_else(|| invalid("no source formats"))?;
        let data: Arc<[u8]> = clipboard::apply(&data, sheet, at, rows, cols, formatting)?.into();
        let model = Model::load(self.format, self.strict, data.clone())?;
        self.commit(model, data)?;
        Ok(report)
    }
    /// Append a worksheet without renumbering existing sheets.
    pub fn add_sheet(&mut self, name: &str) -> Result<()> {
        if self.format.is_word() || self.read_only {
            return Err(invalid("expected editable workbook"));
        }
        let data: Arc<[u8]> = excel::layout::add_sheet(&self.data, name)?.into();
        let model = Model::load(self.format, self.strict, data.clone())?;
        self.commit(model, data)
    }
    /// Rename a worksheet and its internal references as one undoable edit.
    pub fn rename_sheet(&mut self, sheet: &str, name: &str) -> Result<()> {
        if self.format.is_word() || self.read_only {
            return Err(invalid("expected editable workbook"));
        }
        let data: Arc<[u8]> = excel::layout::rename::rename_sheet(&self.data, sheet, name)?.into();
        let model = Model::load(self.format, self.strict, data.clone())?;
        self.commit(model, data)
    }
    /// Apply worksheet layout changes and revalidate the resulting package.
    pub fn change_layout(&mut self, sheet: &str, changes: &[excel::layout::Change]) -> Result<()> {
        if self.format.is_word() || self.read_only {
            return Err(invalid("expected editable workbook"));
        }
        let mut data: Arc<[u8]> = excel::layout::apply(&self.data, sheet, changes)?.into();
        let model = Model::load(self.format, self.strict, data.clone())?;
        if changes
            .iter()
            .any(|change| matches!(change, excel::layout::Change::AutoFilter { .. }))
        {
            self.ensure_model()?;
            if let (Some(Model::Excel(before)), Model::Excel(book)) = (&self.model, &model) {
                data = book.filter_caches(before, data)?;
            }
        }
        self.commit(model, data)
    }
    pub fn undo(&mut self) -> Result<()> {
        self.travel(false)
    }
    pub fn redo(&mut self) -> Result<()> {
        self.travel(true)
    }
    fn travel(&mut self, forward: bool) -> Result<()> {
        let source = if forward { &self.redo } else { &self.undo };
        let next = source
            .items
            .back()
            .ok_or_else(|| invalid("history is empty"))?;
        self.checkpoint(next)?;
        let (from, to) = if forward {
            (&mut self.redo, &mut self.undo)
        } else {
            (&mut self.undo, &mut self.redo)
        };
        to.push(std::mem::replace(&mut self.data, from.pop().unwrap()));
        self.model = None;
        self.renderer.invalidate();
        self.revision += 1;
        Ok(())
    }
}
