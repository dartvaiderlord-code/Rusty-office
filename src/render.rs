//! One immutable layout for page geometry, preview, diagnostics and printing.
//! Only the trusted host may provide font paths or enable external tools.
mod office;
mod spacing;

use crate::{Result, Session, invalid, package};
use rdocx_layout::WordLayoutResult;
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::{BTreeMap, BTreeSet};
use std::path::PathBuf;
use std::sync::Arc;

// A renamed DejaVu Sans derivative with matching vertical metrics. The real
// family, embedded in a document or supplied by the host, wins over an alias.
const SUBSTITUTE: &str = "Rusty Sans";
const SUBSTITUTE_FACES: [&[u8]; 4] = [
    include_bytes!("../assets/fonts/RustySans-Regular.ttf"),
    include_bytes!("../assets/fonts/RustySans-Bold.ttf"),
    include_bytes!("../assets/fonts/RustySans-Italic.ttf"),
    include_bytes!("../assets/fonts/RustySans-BoldItalic.ttf"),
];

#[derive(Clone, Copy, Default, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Engine {
    #[default]
    Native,
    Libreoffice,
}

#[derive(Clone, Copy, Default, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Revisions {
    #[default]
    Accepted,
    Tracked,
    Legal,
}

#[derive(Default, Deserialize)]
#[serde(default, deny_unknown_fields)]
pub struct Settings {
    pub engine: Engine,
    pub fonts: Vec<PathBuf>,
    pub aliases: BTreeMap<String, String>,
    pub revisions: Revisions,
}

#[derive(Default)]
pub(crate) struct Renderer {
    settings: Settings,
    faces: Vec<(String, Vec<u8>)>,
    layout: Option<Arc<WordLayoutResult>>,
    contextual_paragraphs: usize,
    office: Option<office::Document>,
}

impl Renderer {
    pub(crate) fn invalidate(&mut self) {
        self.layout = None;
        self.contextual_paragraphs = 0;
        self.office = None;
    }
}

fn family(bytes: &[u8]) -> Result<String> {
    let face = ttf_parser::Face::parse(bytes, 0).map_err(|_| invalid("invalid TTF/OTF font"))?;
    if ttf_parser::fonts_in_collection(bytes).is_some()
        || face.permissions() == Some(ttf_parser::Permissions::Restricted)
        || !face.is_subsetting_allowed()
        || !face.is_outline_embedding_allowed()
    {
        return Err(invalid("expected a single font permitting PDF subsetting"));
    }
    use ttf_parser::name_id::{FAMILY, TYPOGRAPHIC_FAMILY};
    [TYPOGRAPHIC_FAMILY, FAMILY]
        .into_iter()
        .find_map(|id| {
            face.names()
                .into_iter()
                .filter(|n| n.name_id == id)
                .filter_map(|n| n.to_string())
                .find(|name| !name.trim().is_empty())
        })
        .ok_or_else(|| invalid("font has no family name"))
}

fn check_pixels(width: f64, height: f64, dpi: f64) -> Result<()> {
    let w = (width * dpi / 72.).ceil();
    let h = (height * dpi / 72.).ceil();
    if !(1.0..=32768.).contains(&w) || !(1.0..=32768.).contains(&h) || w * h > 32_000_000. {
        return Err(invalid(
            "invalid page dimensions or raster exceeds 32 megapixels",
        ));
    }
    Ok(())
}

impl Session {
    /// Convert a trusted DOC, XLS or XLSB via local LibreOffice into a new
    /// DOCX/XLSX session. No path, draft history or renderer is inherited.
    /// The caller must explicitly opt in to running an external program.
    pub fn import_legacy(path: impl AsRef<std::path::Path>) -> Result<Self> {
        office::import_legacy(path.as_ref())
    }

    /// Apply only after all faces validate. This changes presentation, not OOXML
    /// or undo history. Multiple styles may belong to one family.
    pub fn configure_rendering(&mut self, settings: Settings) -> Result<()> {
        if settings.engine == Engine::Libreoffice
            && (!settings.fonts.is_empty()
                || !settings.aliases.is_empty()
                || settings.revisions != Revisions::Accepted)
        {
            return Err(invalid(
                "LibreOffice uses its own font and revision settings",
            ));
        }
        if settings.fonts.len() > 64
            || settings.aliases.len() > 128
            || settings
                .aliases
                .iter()
                .any(|(a, b)| a.trim().is_empty() || b.trim().is_empty())
        {
            return Err(invalid("invalid rendering configuration"));
        }
        let mut faces = Vec::new();
        let mut size = 0;
        for path in &settings.fonts {
            if !path.is_file() {
                return Err(invalid(format!("font file not found: {}", path.display())));
            }
            let bytes = package::read_file(path)?;
            size += bytes.len();
            if size > 64 << 20 {
                return Err(invalid("font inventory exceeds 64 MiB"));
            }
            faces.push((family(&bytes)?, bytes));
        }
        self.renderer = Renderer {
            settings,
            faces,
            ..Renderer::default()
        };
        Ok(())
    }

    fn print_layout(&mut self) -> Result<&WordLayoutResult> {
        if self.renderer.layout.is_none() {
            if !self.format.is_word() {
                return Err(invalid(
                    "workbook printing requires the libreoffice renderer",
                ));
            }
            self.ensure_model()?;
            let Some(crate::Model::Word(doc)) = &self.model else {
                return Err(invalid("expected Word document"));
            };
            let projection = spacing::project(&self.data, self.strict)?;
            let projected;
            let doc = if let Some((data, count)) = projection.copy {
                projected = crate::word::open(&data, self.strict)?;
                self.renderer.contextual_paragraphs = count;
                &projected
            } else {
                doc.as_ref()
            };
            let settings = &self.renderer.settings;
            let mut options = rdocx::RenderOptions::default();
            if settings.revisions != Revisions::Accepted {
                options.revision_view = rdocx::RevisionView::Tracked;
                if settings.revisions == Revisions::Legal {
                    options.revision_style = rdocx::RevisionStyle::Legal;
                }
            }
            let substitute = projection.mentions_verdana
                && !settings
                    .aliases
                    .keys()
                    .any(|k| k.eq_ignore_ascii_case("Verdana"))
                && !self
                    .renderer
                    .faces
                    .iter()
                    .any(|(f, _)| f.eq_ignore_ascii_case("Verdana"));
            let result =
                if self.renderer.faces.is_empty() && settings.aliases.is_empty() && !substitute {
                    doc.layout_deterministic_with_options(options)?
                } else {
                    let mut fonts: Vec<_> = self
                        .renderer
                        .faces
                        .iter()
                        .map(|(family, data)| (family.as_str(), data.as_slice()))
                        .collect();
                    let mut aliases: Vec<_> = settings
                        .aliases
                        .iter()
                        .map(|(a, b)| (a.as_str(), b.as_str()))
                        .collect();
                    if substitute {
                        if !fonts
                            .iter()
                            .any(|(f, _)| f.eq_ignore_ascii_case(SUBSTITUTE))
                        {
                            fonts.extend(SUBSTITUTE_FACES.map(|data| (SUBSTITUTE, data)));
                        }
                        aliases.push(("Verdana", SUBSTITUTE));
                    }
                    Arc::new(
                        doc.layout_with_fonts_aliases_and_bundled_fallback_and_options(
                            &fonts, &aliases, options,
                        )?,
                    )
                };
            self.renderer.layout = Some(result);
        }
        Ok(self.renderer.layout.as_deref().unwrap())
    }

    fn office_document(&mut self) -> Result<&mut office::Document> {
        if self.renderer.office.is_none() {
            self.renderer.office = Some(office::Document::open(self.format, &self.data)?);
        }
        Ok(self.renderer.office.as_mut().unwrap())
    }

    pub fn page_count(&mut self) -> Result<usize> {
        match self.renderer.settings.engine {
            Engine::Native => Ok(self.print_layout()?.layout.pages.len()),
            Engine::Libreoffice => Ok(self.office_document()?.pages()?.len()),
        }
    }

    /// The diagnostics report layout approximations, never a compatibility score.
    pub fn rendering(&mut self) -> Result<Value> {
        if self.renderer.settings.engine == Engine::Libreoffice {
            return Ok(json!({"engine":"libreoffice","pages":self.office_document()?.pages()?}));
        }
        let configured: BTreeSet<_> = self.renderer.faces.iter().map(|(s, _)| s.clone()).collect();
        self.print_layout()?;
        let contextual = self.renderer.contextual_paragraphs;
        let layout = &self.print_layout()?.layout;
        let pages: Vec<_> = layout
            .pages
            .iter()
            .map(|p| {
                json!({
                    "number":p.page_number, "display":p.displayed_page_number,
                    "width_pt":p.width, "height_pt":p.height
                })
            })
            .collect();
        let fonts: Vec<_> = layout
            .fonts
            .iter()
            .map(|f| {
                json!({
                    "family":f.family, "bold":f.bold,"italic":f.italic,
                    "synthetic_bold":f.synthetic_bold, "synthetic_italic":f.synthetic_italic
                })
            })
            .collect();
        let warnings: BTreeSet<_> = layout
            .diagnostics
            .iter()
            .map(|d| d.message.as_str())
            .collect();
        Ok(json!({"engine":"native","pages":pages,"fonts":fonts,
            "contextual_paragraphs":contextual,"configured_families":configured,"diagnostics":warnings}))
    }

    pub(crate) fn print_pdf(&mut self) -> Result<Vec<u8>> {
        match self.renderer.settings.engine {
            Engine::Native => oxml_pdf::render_to_pdf_checked(&self.print_layout()?.layout)
                .map_err(|e| invalid(e.to_string())),
            Engine::Libreoffice => self.office_document()?.pdf(),
        }
    }

    pub(crate) fn preview(&mut self, page: usize, dpi: f64) -> Result<Vec<u8>> {
        if !(24.0..=300.0).contains(&dpi) {
            return Err(invalid("expected 24 to 300 DPI"));
        }
        if self.renderer.settings.engine == Engine::Libreoffice {
            return self.office_document()?.png(page, dpi);
        }
        let layout = &self.print_layout()?.layout;
        let frame = layout
            .pages
            .get(page)
            .ok_or_else(|| invalid("unknown page"))?;
        check_pixels(frame.width, frame.height, dpi)?;
        oxml_pdf::render_page_to_png(layout, page, dpi)
            .ok_or_else(|| invalid("page could not be rendered"))
    }
}

#[cfg(test)]
mod tests;
