use rusty_office::{
    Session,
    protocol::{Export, Request},
    recovery::Recovery,
};
use std::io::{self, Read, Write};

const HELP: &str = r#"rusty-office
  new-word OUTPUT.docx [REQUEST.json]
  new-excel OUTPUT.xlsx [SHEET ...]
  from-template TEMPLATE OUTPUT
  make-template FILE OUTPUT
  import-legacy FILE OUTPUT   (trusted DOC, XLS or XLSB via local LibreOffice)
  info FILE
  query FILE REQUEST.json [RENDER.json]
  edit FILE OUTPUT REQUEST.json
  export FILE EXPORT.json [RENDER.json] > OUTPUT
  versions FILE
  recover FILE OUTPUT [ID]
  backup FILE BACKUP_DIR
  backup-versions BACKUP_DIR
  recover-backup BACKUP_DIR OUTPUT [ID]
Use a separate BACKUP_DIR for each document.
Use - for a JSON request on stdin. The original FILE can be missing for recovery."#;

fn input(path: &str) -> io::Result<Vec<u8>> {
    if path == "-" {
        let mut buf = Vec::new();
        io::stdin().read_to_end(&mut buf)?;
        Ok(buf)
    } else {
        std::fs::read(path)
    }
}
fn viewer(file: &str, render: &[&str]) -> Result<Session, Box<dyn std::error::Error>> {
    let mut session = Session::open(file)?;
    if let Some(path) = render.first() {
        session.configure_rendering(serde_json::from_slice(&input(path)?)?)?;
    }
    Ok(session)
}
fn run() -> Result<(), Box<dyn std::error::Error>> {
    let args: Vec<_> = std::env::args().skip(1).collect();
    let args: Vec<_> = args.iter().map(String::as_str).collect();
    let mut stdout = io::stdout().lock();
    match args.as_slice() {
        [] | ["help" | "--help" | "-h"] => writeln!(stdout, "{HELP}")?,
        ["new-word", out, rest @ ..] if rest.len() <= 1 => {
            let mut session = Session::new_word()?;
            if let Some(req) = rest.first() {
                session.request(&input(req)?)?;
            }
            session.save(out)?;
        }
        ["new-excel", out, names @ ..] => {
            Session::new_excel(&names.iter().map(|s| s.to_string()).collect::<Vec<_>>())?
                .save(out)?;
        }
        [
            op @ ("import-legacy" | "from-template" | "make-template"),
            file,
            out,
        ] => {
            let path = std::path::absolute(out)?;
            if path.try_exists()? {
                return Err("choose a new output file for the converted document".into());
            }
            let session = match *op {
                "from-template" => Session::from_template(file)?,
                "make-template" => Session::open(file)?.as_template()?,
                _ => Session::import_legacy(file)?,
            };
            if !path
                .extension()
                .is_some_and(|s| s.eq_ignore_ascii_case(session.format().extension()))
            {
                return Err(format!("expected .{} output", session.format().extension()).into());
            }
            let mut tmp = tempfile::NamedTempFile::new_in(path.parent().ok_or("invalid path")?)?;
            tmp.write_all(session.bytes())?;
            tmp.as_file().sync_all()?;
            tmp.persist_noclobber(path)?;
        }
        ["info", file] => writeln!(stdout, "{}", Session::open(file)?.execute(Request::Info)?)?,
        ["query", file, request, render @ ..] if render.len() <= 1 => {
            let mut session = viewer(file, render)?;
            session.set_recovery(None);
            let req: Request = serde_json::from_slice(&input(request)?)?;
            if matches!(
                req,
                Request::InsertPictures { .. }
                    | Request::ShiftCells { .. }
                    | Request::ReviewDecision { .. }
                    | Request::TrackChange { .. }
                    | Request::EditChart { .. }
                    | Request::PivotTable { .. }
                    | Request::RefreshPivot { .. }
                    | Request::SortRange { .. }
                    | Request::AddSheet { .. }
                    | Request::RenameSheet { .. }
                    | Request::ChangeLayout { .. }
                    | Request::Word { .. }
                    | Request::Excel { .. }
                    | Request::PasteRange { .. }
                    | Request::PasteTsv { .. }
                    | Request::Undo { .. }
                    | Request::Redo { .. }
            ) {
                return Err("use edit for modifying requests".into());
            }
            writeln!(stdout, "{}", session.execute(req)?)?;
        }
        ["edit", file, out, request] => {
            let mut session = Session::open(file)?;
            if std::path::absolute(file)? != std::path::absolute(out)? {
                session.set_recovery(Some(Recovery::for_path(out)?));
            }
            let result = session.request(&input(request)?)?;
            session.save(out)?;
            stdout.write_all(&result)?;
            writeln!(stdout)?;
        }
        ["export", file, request, render @ ..] if render.len() <= 1 => {
            let format: Export = serde_json::from_slice(&input(request)?)?;
            stdout.write_all(&viewer(file, render)?.export(format)?)?;
        }
        ["backup", file, directory] => {
            let id = Recovery::in_directory(directory).backup(&Session::open(file)?)?;
            writeln!(stdout, "{id}")?;
        }
        [command @ ("versions" | "backup-versions"), location] => {
            let store = if *command == "versions" {
                Recovery::for_path(location)?
            } else {
                Recovery::in_directory(location)
            };
            writeln!(
                stdout,
                "{}",
                serde_json::to_string_pretty(&store.versions()?)?
            )?;
        }
        [
            command @ ("recover" | "recover-backup"),
            location,
            out,
            ids @ ..,
        ] if ids.len() <= 1 => {
            let store = if *command == "recover" {
                Recovery::for_path(location)?
            } else {
                Recovery::in_directory(location)
            };
            let mut doc = if let Some(id) = ids.first() {
                store.recover(id)?
            } else {
                store.latest()?
            };
            doc.save(out)?;
        }
        _ => return Err(HELP.into()),
    }
    Ok(())
}
fn main() {
    if let Err(e) = run() {
        eprintln!("rusty-office: {e}");
        std::process::exit(1);
    }
}
