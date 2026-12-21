use rusty_office::{
    Format, Result, Session, excel,
    protocol::{FileRequest, file_command},
};
use std::fs;
use std::path::Path;

#[test]
fn legacy_import_is_explicit_and_transactional() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut previous = Session::new_word()?;
    let before = previous.snapshot();
    let request = br#"{"op":"import_legacy","path":"report.doc"}"#;
    assert!(previous.request(request).is_err());
    let mut active = Some(previous);
    let ordinary = Session::new_excel(&[])?;
    for name in ["file.doc", "file.XLS", "file.xlsb", "file.xlsx"] {
        let path = dir.path().join(name);
        fs::write(&path, ordinary.bytes())?;
        let command = FileRequest::ImportLegacy { path: path.clone() };
        assert!(file_command(&mut active, command).is_err());
        assert_eq!(active.as_ref().unwrap().bytes(), &*before);
        assert_eq!(fs::read(path)?, ordinary.bytes());
    }
    Ok(())
}

#[cfg(unix)]
#[test]
fn cli_uses_private_profile_and_never_clobbers_files() -> Result<()> {
    use std::{os::unix::fs::PermissionsExt, process::Command};

    let dir = tempfile::tempdir()?;
    let root = dir.path();
    // An aligned stream header to exercise the launcher without a real converter.
    let mut bytes = vec![0_u8; 1024];
    bytes[..8].copy_from_slice(b"\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1");
    bytes[26..32].copy_from_slice(&[3, 0, 254, 255, 9, 0]);
    for (index, ch) in b"WordDocument".iter().enumerate() {
        bytes[512 + index * 2] = *ch;
    }
    bytes[576] = 26;
    bytes[578] = 2;
    let input = root.join("Входной файл.DOC");
    fs::write(&input, &bytes)?;
    let launcher = root.join("libreoffice");
    fs::write(
        &launcher,
        r#"#!/bin/sh
set -eu
test "$PWD" != "$PATH"
test -f document.doc
profile=profile/user/registrymodifications.xcu
/bin/grep -q 'DisableMacrosExecution.*true' "$profile"
/bin/grep -q 'DisableActiveContent.*true' "$profile"
/bin/grep -q 'Office.Writer/Content/Update' "$profile"
/bin/grep -q 'Office.Calc/Content/Update' "$profile"
/bin/cp "$PATH/fixture" document.docx
"#,
    )?;
    fs::set_permissions(&launcher, fs::Permissions::from_mode(0o755))?;
    let output = root.join("copy.docx");
    let run = || {
        Command::new(env!("CARGO_BIN_EXE_rusty-office"))
            .env("PATH", root)
            .arg("import-legacy")
            .arg(&input)
            .arg(&output)
            .output()
    };
    fs::write(root.join("fixture"), Session::new_excel(&[])?.bytes())?;
    assert!(!run()?.status.success());
    assert!(!output.exists());
    let doc = Session::new_word()?;
    fs::write(root.join("fixture"), doc.bytes())?;
    let result = run()?;
    assert!(
        result.status.success(),
        "{}",
        String::from_utf8_lossy(&result.stderr)
    );
    assert_eq!(fs::read(&output)?, doc.bytes());
    fs::write(&output, b"existing")?;
    assert!(!run()?.status.success());
    assert_eq!(fs::read(output)?, b"existing");
    assert_eq!(fs::read(input)?, bytes);
    Ok(())
}

#[test]
#[ignore = "Requires LibreOffice Writer and Calc, scripts/fetch_poi.py target/legacy-poi --legacy"]
fn import_edit_and_reopen_real_office_files() -> Result<()> {
    let dir = tempfile::tempdir()?;
    for (name, expected) in [
        ("simple.doc", "Word 97-SR2"),
        ("Simple.xls", "replaceMe"),
        ("Simple.xlsb", "This is an example spreadsheet"),
        ("sample.xlsb", "Lorem"),
    ] {
        let source = Path::new("target/legacy-poi").join(name);
        let original = fs::read(&source)?;
        assert!(Session::open(&source).is_err());
        let mut imported = Session::import_legacy(&source)?;
        assert_eq!(imported.revision(), 0);
        assert!(!imported.can_undo());
        assert!(imported.save(&source).is_err());
        if name.ends_with(".doc") {
            assert_eq!(imported.format(), Format::Docx);
            assert!(imported.word()?.text().contains(expected));
            imported.request(br#"{"op":"word","edits":[{"op":"paragraph","text":"Added"}]}"#)?;
            let out = dir.path().join("import.docx");
            imported.save(&out)?;
            let text = Session::open(out)?.word()?.text();
            assert!(text.contains(expected) && text.contains("Added"));
        } else {
            assert_eq!(imported.format(), Format::Xlsx);
            let start = excel::range(imported.workbook()?, "Sheet1", "A1", 1, 2)?;
            assert!(
                start[0][0]["value"]
                    .as_str()
                    .is_some_and(|s| s.contains(expected)),
                "{name}: {start}"
            );
            imported.request(
                br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"B1","values":[[42]]}]}"#,
            )?;
            let out = dir.path().join(format!("{name}.xlsx"));
            imported.save(&out)?;
            let mut reopened = Session::open(out)?;
            let row = excel::range(reopened.workbook()?, "Sheet1", "A1", 1, 2)?;
            assert!(
                row[0][0]["value"]
                    .as_str()
                    .is_some_and(|s| s.contains(expected)),
                "{name}: {row}"
            );
            assert_eq!(row[0][1]["value"].as_f64(), Some(42.0));
        }
        assert_eq!(fs::read(source)?, original);
    }
    Ok(())
}
