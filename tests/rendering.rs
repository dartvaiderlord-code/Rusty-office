use rusty_office::{
    Result, Session,
    protocol::{Export, FileRequest, file_command},
    render::{Engine, Revisions, Settings},
};
use serde_json::json;

fn page(doc: &mut Session, index: usize) -> Result<Vec<u8>> {
    doc.export(Export::Png {
        page: index,
        dpi: 72.,
    })
}

#[test]
fn same_layout_for_page_size_preview_and_history() -> Result<()> {
    let mut doc = Session::new_word()?;
    doc.request(
        serde_json::to_string(&json!({"op":"word","edits":[
            {"op":"page","width_mm":210.0,"height_mm":297.0,"margin_mm":25.0},
            {"op":"paragraph","text":"Первая страница"}
        ]}))?
        .as_bytes(),
    )?;
    let original = doc.snapshot();
    let report = doc.rendering()?;
    assert_eq!(report["engine"], "native");
    assert_eq!(report["pages"].as_array().unwrap().len(), 1);
    let png = page(&mut doc, 0)?;
    let pixels = u32::from_be_bytes(png[16..20].try_into().unwrap());
    assert!((pixels as f64 - report["pages"][0]["width_pt"].as_f64().unwrap()).abs() < 1.0);
    assert!(page(&mut doc, 1).is_err());
    assert_eq!(doc.bytes(), &*original);
    doc.request(br#"{"op":"word","edits":[{"op":"paragraph","text":"next","new_page":true}]}"#)?;
    assert_eq!(doc.page_count()?, 2);
    assert_ne!(page(&mut doc, 1)?, png);
    doc.undo()?;
    assert_eq!(doc.page_count()?, 1);
    assert_eq!(page(&mut doc, 0)?, png);
    doc.redo()?;
    assert_eq!(doc.page_count()?, 2);
    Ok(())
}

#[test]
fn invalid_font_does_not_replace_a_valid_view() -> Result<()> {
    let mut doc = Session::new_word()?;
    doc.edit_word(|d| {
        d.try_add_paragraph("Layout")?;
        Ok(())
    })?;
    let before = doc.snapshot();
    doc.configure_rendering(Settings {
        revisions: Revisions::Legal,
        ..Settings::default()
    })?;
    let first = page(&mut doc, 0)?;
    let temp = tempfile::tempdir()?;
    let path = temp.path().join("broken.ttf");
    std::fs::write(&path, b"not a font")?;
    assert!(
        doc.configure_rendering(Settings {
            fonts: vec![path],
            ..Settings::default()
        })
        .is_err()
    );
    assert_eq!(page(&mut doc, 0)?, first);
    assert_eq!(doc.bytes(), &*before);
    assert_eq!(doc.revision(), 1);
    Ok(())
}

#[test]
fn rendering_configuration_is_a_privileged_file_operation() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    assert!(
        doc.request(br#"{"op":"configure_rendering","settings":{"engine":"libreoffice"}}"#)
            .is_err()
    );
    assert!(doc.export(Export::Pdf).is_err());
    let mut session = Some(doc);
    let request: FileRequest = serde_json::from_str(
        r#"{"op":"configure_rendering","settings":{"engine":"libreoffice"}}"#,
    )?;
    assert_eq!(
        file_command(&mut session, request)?["result"]["format"],
        "xlsx"
    );
    Ok(())
}

#[test]
#[ignore = "Requires LibreOffice and Poppler on a desktop host"]
fn office_preview_is_based_on_editable_snapshot() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    doc.request(
        br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"A1","values":[["Hello",42]]}]}"#,
    )?;
    let source = doc.snapshot();
    doc.configure_rendering(Settings {
        engine: Engine::Libreoffice,
        ..Settings::default()
    })?;
    assert_eq!(doc.page_count()?, 1);
    let initial = doc.export(Export::Pdf)?;
    assert!(initial.starts_with(b"%PDF-"));
    assert_eq!(initial, doc.export(Export::Pdf)?);
    let first = page(&mut doc, 0)?;
    assert!(first.starts_with(b"\x89PNG"));
    assert!(page(&mut doc, 1).is_err());
    assert_eq!(doc.bytes(), &*source);
    doc.request(
        br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"A1","values":[["Different"]]}]}"#,
    )?;
    assert_ne!(page(&mut doc, 0)?, first);
    Ok(())
}

#[cfg(unix)]
#[test]
fn cli_supports_alt_launcher_without_retrying_conversion_failures() -> Result<()> {
    use std::{fs, os::unix::fs::PermissionsExt, process::Command};
    let dir = tempfile::tempdir()?;
    let root = dir.path();
    Session::new_excel(&[])?.save(root.join("book.xlsx"))?;
    fs::write(root.join("request.json"), r#"{"format":"pdf"}"#)?;
    fs::write(root.join("print.json"), r#"{"engine":"libreoffice"}"#)?;
    let launcher = |name: &str, body: &str| -> std::io::Result<()> {
        let path = root.join(name);
        fs::write(&path, format!("#!/bin/sh\nset -eu\n{body}\n"))?;
        fs::set_permissions(path, fs::Permissions::from_mode(0o755))
    };
    // Only the child gets a restricted PATH, unaffected by installed office suites.
    let export = || {
        Command::new(env!("CARGO_BIN_EXE_rusty-office"))
            .current_dir(root)
            .env("PATH", root)
            .args(["export", "book.xlsx", "request.json", "print.json"])
            .output()
    };
    launcher(
        "libreoffice",
        r#"for arg do
    if [ "$arg" = "--outdir" ]; then
        printf '%%PDF-test' > "$2/document.pdf"
        exit 0
    fi
    shift
done
exit 2"#,
    )?;
    let out = export()?;
    assert!(
        out.status.success(),
        "{}",
        String::from_utf8_lossy(&out.stderr)
    );
    assert_eq!(out.stdout, b"%PDF-test");

    launcher("soffice", "exit 7")?;
    let out = export()?;
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("soffice exited"));
    Ok(())
}
