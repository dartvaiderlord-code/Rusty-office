//! Optional local printing and import for trusted documents. This invokes applications
//! under the user's account. A fresh profile is not a security sandbox.
mod xlsb;

use crate::{Format, Result, invalid, package};
use serde::Serialize;
use std::fs;
use std::io::Cursor;
use std::path::Path;
use std::process::{Command, Stdio};
use std::time::{Duration, Instant};
use zip::ZipArchive;

#[derive(Serialize)]
pub(super) struct Page {
    number: usize,
    width_pt: f64,
    height_pt: f64,
}

pub(super) struct Document {
    work: tempfile::TempDir,
    geometry: Option<Vec<Page>>,
}

fn check_active_content(bytes: &[u8]) -> Result<()> {
    let mut zip = ZipArchive::new(Cursor::new(bytes))?;
    for i in 0..zip.len() {
        let name = zip.by_index_raw(i)?.name()?.into_owned();
        let lower = name.to_ascii_lowercase();
        if lower.ends_with("vbaproject.bin")
            || lower.contains("/activex/")
            || lower.contains("/macrosheets/")
            || lower.contains("/externallinks/")
            || lower.ends_with("/connections.xml")
            || lower.ends_with("/connections.bin")
        {
            return Err(invalid(
                "active content or data connections are not supported for conversion",
            ));
        }
        if lower.ends_with(".rels") {
            let xml = package::xml(&mut zip, &name, 4 << 20)?;
            let doc = roxmltree::Document::parse(&xml)?;
            for rel in doc
                .root_element()
                .children()
                .filter(|n| n.has_tag_name("Relationship"))
            {
                let kind = rel.attribute("Type").unwrap_or("");
                if kind.ends_with("/vbaProject")
                    || (rel
                        .attribute("TargetMode")
                        .is_some_and(|s| s.eq_ignore_ascii_case("external"))
                        && !kind.ends_with("/hyperlink"))
                {
                    return Err(invalid("active or externally linked part in conversion"));
                }
            }
        }
    }
    Ok(())
}

fn file_url(path: &Path) -> Result<String> {
    let path = path
        .to_str()
        .ok_or_else(|| invalid("non-UTF8 temporary directory"))?;
    #[cfg(windows)]
    let path = path.replace('\\', "/");
    let mut uri = String::from("file://");
    if !path.starts_with('/') {
        uri.push('/');
    }
    for b in path.bytes() {
        if b.is_ascii_alphanumeric() || b"/:._~-".contains(&b) {
            uri.push(b as char);
        } else {
            uri.push_str(&format!("%{b:02X}"));
        }
    }
    Ok(uri)
}

fn spawn(command: &mut Command) -> std::io::Result<std::process::Child> {
    #[cfg(unix)]
    {
        use std::os::unix::process::CommandExt;
        command.process_group(0);
    }
    command.stdin(Stdio::null()).stderr(Stdio::null()).spawn()
}

fn run(name: &str, command: &mut Command, seconds: u64) -> Result<()> {
    // ALT Workstation 10.4 installs only the libreoffice wrapper in PATH.
    // Retry only when the launcher is absent, never after a conversion error.
    let (name, mut child) = match spawn(command) {
        Ok(child) => (name, child),
        Err(e) if name == "soffice" && e.kind() == std::io::ErrorKind::NotFound => {
            let mut alt = Command::new("libreoffice");
            alt.args(command.get_args()).stdout(Stdio::null());
            if let Some(dir) = command.get_current_dir() {
                alt.current_dir(dir);
            }
            let child = spawn(&mut alt).map_err(|e| {
                invalid(format!("soffice not found, cannot start libreoffice: {e}"))
            })?;
            ("libreoffice", child)
        }
        Err(e) => return Err(invalid(format!("cannot start {name}: {e}"))),
    };
    let start = Instant::now();
    loop {
        if let Some(status) = child.try_wait()? {
            return if status.success() {
                Ok(())
            } else {
                Err(invalid(format!("{name} exited with {status}")))
            };
        }
        if start.elapsed() > Duration::from_secs(seconds) {
            #[cfg(unix)]
            // SAFETY: this live, unreaped child leads a private process group.
            unsafe {
                libc::kill(-(child.id() as i32), libc::SIGKILL);
            }
            let _ = child.kill();
            let _ = child.wait();
            return Err(invalid(format!("{name} exceeded its time limit")));
        }
        std::thread::sleep(Duration::from_millis(20));
    }
}

fn geometry(info: &str) -> Result<Vec<Page>> {
    let count = info
        .lines()
        .find_map(|s| s.strip_prefix("Pages:"))
        .and_then(|v| v.trim().parse::<usize>().ok())
        .filter(|n| (1..=10000).contains(n))
        .ok_or_else(|| invalid("invalid PDF page count or more than 10000 pages"))?;
    let mut pages = Vec::new();
    for line in info.lines() {
        let mut words = line.split_ascii_whitespace();
        if words.next() != Some("Page") {
            continue;
        }
        let Some(n) = words.next().and_then(|v| v.parse::<usize>().ok()) else {
            continue;
        };
        if words.next() != Some("size:") {
            continue;
        }
        let dimension = |s: Option<&str>| {
            s.and_then(|v| v.parse::<f64>().ok())
                .filter(|v| v.is_finite() && *v > 0.)
                .ok_or_else(|| invalid("invalid PDF dimension"))
        };
        let width_pt = dimension(words.next())?;
        if words.next() != Some("x") || n != pages.len() + 1 {
            return Err(invalid("invalid PDF geometry"));
        }
        let height_pt = dimension(words.next())?;
        pages.push(Page {
            number: n,
            width_pt,
            height_pt,
        });
    }
    if pages.len() != count {
        return Err(invalid("incomplete PDF geometry from pdfinfo"));
    }
    Ok(pages)
}

// Registry values for "never update links" differ between Writer and Calc.
// Keep the profile, launcher working directory and files private to this call.
fn convert(extension: &str, bytes: &[u8], filter: &str) -> Result<tempfile::TempDir> {
    let mut builder = tempfile::Builder::new();
    builder.prefix("rusty-office-");
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        builder.permissions(fs::Permissions::from_mode(0o700));
    }
    let work = builder.tempdir()?;
    let root = std::path::absolute(work.path())?;
    let profile = root.join("profile");
    fs::create_dir_all(profile.join("user"))?;
    fs::write(
        profile.join("user/registrymodifications.xcu"),
        r#"<?xml version="1.0" encoding="UTF-8"?>
<oor:items xmlns:oor="http://openoffice.org/2001/registry">
<item oor:path="/org.openoffice.Office.Common/Security/Scripting">
<prop oor:name="MacroSecurityLevel" oor:op="fuse"><value>3</value></prop>
<prop oor:name="DisableMacrosExecution" oor:op="fuse"><value>true</value></prop>
<prop oor:name="DisableActiveContent" oor:op="fuse"><value>true</value></prop>
</item>
<item oor:path="/org.openoffice.Office.Writer/Content/Update">
<prop oor:name="Link" oor:op="fuse"><value>2</value></prop>
<prop oor:name="Field" oor:op="fuse"><value>false</value></prop>
</item>
<item oor:path="/org.openoffice.Office.Calc/Content/Update">
<prop oor:name="Link" oor:op="fuse"><value>1</value></prop>
</item>
</oor:items>"#,
    )?;
    let input = root.join(format!("document.{extension}"));
    fs::write(&input, bytes)?;
    let mut command = Command::new("soffice");
    command
        .current_dir(&root)
        .arg(format!("-env:UserInstallation={}", file_url(&profile)?))
        .args([
            "--headless",
            "--nologo",
            "--norestore",
            "--nodefault",
            "--convert-to",
            filter,
            "--outdir",
        ])
        .arg(&root)
        .arg(&input)
        .stdout(Stdio::null());
    run("soffice", &mut command, 180)?;
    fs::remove_file(input)?;
    Ok(work)
}

// Basic signature and stream-name preflight. Directory entries are aligned
// on 128-byte boundaries. LibreOffice performs the actual compound file parse.
fn check_compound(bytes: &[u8], word: bool) -> Result<()> {
    if bytes.len() < 512
        || !bytes.starts_with(b"\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1")
        || !matches!(
            &bytes[26..32],
            [3, 0, 254, 255, 9, 0] | [4, 0, 254, 255, 12, 0]
        )
    {
        return Err(invalid("expected a binary DOC or XLS compound file"));
    }
    let stream = |name: &str| {
        let encoded: Vec<_> = name
            .encode_utf16()
            .chain([0])
            .flat_map(u16::to_le_bytes)
            .collect();
        bytes[512..].as_chunks::<128>().0.iter().any(|entry| {
            entry[66] == 2
                && u16::from_le_bytes([entry[64], entry[65]]) as usize == encoded.len()
                && entry[..encoded.len()].eq_ignore_ascii_case(&encoded)
        })
    };
    let found = if word {
        stream("WordDocument")
    } else {
        stream("Workbook") || stream("Book")
    };
    if !found || stream("EncryptedPackage") {
        return Err(invalid("encrypted or mismatched legacy Office document"));
    }
    Ok(())
}

pub(super) fn import_legacy(path: &Path) -> Result<crate::Session> {
    let extension = path
        .extension()
        .and_then(|ext| ext.to_str())
        .unwrap_or_default()
        .to_ascii_lowercase();
    let (format, filter) = match extension.as_str() {
        "doc" => (Format::Docx, "docx:Office Open XML Text"),
        "xls" | "xlsb" => (Format::Xlsx, "xlsx:Calc Office Open XML"),
        _ => return Err(invalid("expected a .doc, .xls or .xlsb file")),
    };
    if !path.is_file() {
        return Err(invalid("legacy input must be a regular file"));
    }
    let bytes = package::read_file(path)?;
    let binary = if extension == "xlsb" {
        package::check_xlsb(&bytes)?;
        check_active_content(&bytes)?;
        Some(xlsb::Source::read(&bytes)?)
    } else {
        check_compound(&bytes, format.is_word())?;
        None
    };
    let input = binary
        .as_ref()
        .and_then(|b| b.normalized.as_deref())
        .unwrap_or(&bytes);
    let work = convert(&extension, input, filter)?;
    let output = work.path().join(format!("document.{}", format.extension()));
    if !output.symlink_metadata().is_ok_and(|m| m.is_file()) {
        return Err(invalid("LibreOffice could not convert this Office file"));
    }
    let converted = package::read_file(&output)?;
    let (actual, signed, _) = package::inspect(&converted)?;
    if actual != format || signed {
        return Err(invalid("unexpected LibreOffice output format"));
    }
    check_active_content(&converted)?;
    let mut session = crate::Session::from_bytes(converted)?;
    if let Some(binary) = binary {
        binary.verify(&bytes, session.workbook()?)?;
    }
    Ok(session)
}

impl Document {
    pub fn open(format: Format, bytes: &[u8]) -> Result<Self> {
        if !matches!(format, Format::Docx | Format::Xlsx) {
            return Err(invalid("LibreOffice preview is limited to DOCX and XLSX"));
        }
        check_active_content(bytes)?;
        let filter = if format.is_word() {
            "pdf:writer_pdf_Export"
        } else {
            "pdf:calc_pdf_Export"
        };
        let work = convert(format.extension(), bytes, filter)?;
        let root = work.path();
        let pdf = root.join("document.pdf");
        if !pdf.is_file() || fs::metadata(&pdf)?.len() < 5 {
            return Err(invalid("LibreOffice did not produce a PDF"));
        }
        package::check_size(fs::metadata(&pdf)?.len() as usize)?;
        Ok(Self {
            work,
            geometry: None,
        })
    }

    pub fn pdf(&self) -> Result<Vec<u8>> {
        let bytes = package::read_file(&self.work.path().join("document.pdf"))?;
        if !bytes.starts_with(b"%PDF-") {
            return Err(invalid("invalid print output"));
        }
        Ok(bytes)
    }

    pub fn pages(&mut self) -> Result<&[Page]> {
        if self.geometry.is_none() {
            let root = self.work.path();
            let info = root.join("geometry.txt");
            let mut command = Command::new("pdfinfo");
            command
                .env("LC_ALL", "C")
                .args(["-f", "1", "-l", "10000"])
                .arg(root.join("document.pdf"))
                .stdout(fs::File::create(&info)?);
            run("pdfinfo", &mut command, 20)?;
            self.geometry = Some(geometry(&fs::read_to_string(info)?)?);
        }
        Ok(self.geometry.as_deref().unwrap())
    }

    pub fn png(&mut self, page: usize, dpi: f64) -> Result<Vec<u8>> {
        let p = self
            .pages()?
            .get(page)
            .ok_or_else(|| invalid("unknown page"))?;
        super::check_pixels(p.width_pt, p.height_pt, dpi)?;
        let number = p.number.to_string();
        let root = self.work.path();
        let tmp = tempfile::tempdir_in(root)?;
        let mut command = Command::new("pdftoppm");
        command
            .env("LC_ALL", "C")
            .args([
                "-f",
                &number,
                "-l",
                &number,
                "-r",
                &dpi.to_string(),
                "-singlefile",
                "-png",
            ])
            .arg(root.join("document.pdf"))
            .arg(tmp.path().join("page"))
            .stdout(Stdio::null());
        run("pdftoppm", &mut command, 30)?;
        let data = package::read_file(&tmp.path().join("page.png"))?;
        if !data.starts_with(b"\x89PNG\r\n\x1a\n") {
            return Err(invalid("invalid page image"));
        }
        Ok(data)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn mixed_page_sizes_and_bad_inputs() {
        let pages =
            geometry("Pages: 2\nPage 1 size: 612 x 792 pts\nPage 2 size: 842 x 595.5 pts").unwrap();
        assert_eq!(pages[1].height_pt, 595.5);
        assert!(geometry("Pages: 2\nPage 1 size: 612 x 792 pts").is_err());
        assert!(geometry("Pages: 1\nPage 1 size: NaN x 792 pts").is_err());
        assert!(geometry("Pages: 1\nPage 2 size: 612 x 792 pts").is_err());
        assert!(super::super::check_pixels(5000., 5000., 300.).is_err());
    }
}
