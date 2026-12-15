use rusty_office::{
    Error, Result, Session,
    recovery::{Kind, Recovery},
};
use std::fs;

fn add(doc: &mut Session, s: &str) -> Result<()> {
    doc.edit_word(|d| {
        d.try_add_paragraph(s)?;
        Ok(())
    })
}

#[test]
fn first_save_then_delete_then_restore() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let path = dir.path().join("Договор №3.docx");
    let mut doc = Session::new_word()?;
    add(&mut doc, "спасти")?;
    doc.save(&path)?;
    let saved = fs::read(&path)?;
    drop(doc);
    fs::remove_file(&path)?;
    let store = Recovery::for_path(&path)?;
    assert_eq!(store.versions()?[0].kind, Kind::Saved);
    store.latest()?.save(&path)?;
    assert_eq!(fs::read(&path)?, saved);
    Ok(())
}

#[test]
fn lost_edits_and_corrupt_backup() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let path = dir.path().join("Повестка.docx");
    let mut doc = Session::new_word()?;
    add(&mut doc, "первая")?;
    doc.save(&path)?;
    let first = fs::read(&path)?;
    let mut doc = Session::open(&path)?;
    add(&mut doc, "несохранённая")?;
    drop(doc);
    let store = Recovery::for_path(&path)?;
    let draft = store.versions()?[0].clone();
    assert_eq!(draft.kind, Kind::Draft);
    assert!(store.latest()?.word()?.text().contains("несохранённая"));
    assert_eq!(fs::read(&path)?, first);
    fs::write(store.directory().join(&draft.id), b"bad")?;
    assert!(store.recover(&draft.id).is_err());
    assert!(store.recover("../Повестка.docx").is_err());
    assert_eq!(store.latest()?.bytes(), first);
    fs::write(&path, b"broken disk bytes")?;
    assert!(Session::open(&path).is_err());
    store.latest()?.save(&path)?;
    assert_eq!(fs::read(&path)?, first);
    let damaged = store
        .versions()?
        .into_iter()
        .find(|v| v.kind == Kind::Backup)
        .unwrap();
    assert_eq!(
        fs::read(store.directory().join(damaged.id))?,
        b"broken disk bytes"
    );
    Ok(())
}

#[test]
fn excel_preserves_previous_and_new_copy() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let path = dir.path().join("Данные.xlsx");
    let mut doc = Session::new_excel(&[])?;
    doc.save(&path)?;
    let start = doc.snapshot();
    doc.request(br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"A1","values":[[71]]}]}"#)?;
    doc.save(&path)?;
    let store = Recovery::for_path(&path)?;
    let old = store
        .versions()?
        .into_iter()
        .find(|v| v.kind == Kind::Backup)
        .unwrap();
    assert_eq!(store.recover(&old.id)?.bytes(), &*start);
    assert_eq!(store.latest()?.bytes(), doc.bytes());
    Ok(())
}

#[test]
fn concurrent_edit_conflict_preserves_both() -> Result<()> {
    let temp = tempfile::tempdir()?;
    let path = temp.path().join("test.docx");
    let mut a = Session::new_word()?;
    a.save(&path)?;
    let mut b = Session::open(&path)?;
    add(&mut a, "A")?;
    a.save(&path)?;
    add(&mut b, "B")?;
    assert!(matches!(b.save(&path), Err(Error::Conflict)));
    assert_eq!(fs::read(&path)?, a.bytes());
    assert_eq!(Recovery::for_path(&path)?.latest()?.bytes(), b.bytes());
    Ok(())
}

#[test]
fn bounded_history_and_unwritable_drafts() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let store = Recovery::in_directory(dir.path().join("untitled"));
    let mut doc = Session::new_word()?;
    doc.set_recovery(Some(store.clone()));
    for i in 0..12 {
        add(&mut doc, &format!("edit {i}"))?;
    }
    assert_eq!(store.versions()?.len(), 10);
    assert_eq!(store.latest()?.bytes(), doc.bytes());
    let last = doc.snapshot();
    let blocker = dir.path().join("file");
    fs::write(&blocker, b"keep me")?;
    doc.set_recovery(Some(Recovery::in_directory(&blocker)));
    assert!(add(&mut doc, "fail").is_err());
    assert_eq!(doc.bytes(), &*last);
    assert_eq!(fs::read(&blocker)?, b"keep me");
    Ok(())
}

#[cfg(unix)]
#[test]
fn unsafe_destination_is_not_overwritten() -> Result<()> {
    let temp = tempfile::tempdir()?;
    let path = temp.path().join("link.docx");
    let target = temp.path().join("other");
    fs::write(&target, b"keep me")?;
    std::os::unix::fs::symlink(&target, &path)?;
    assert!(Session::new_word()?.save(&path).is_err());
    assert_eq!(fs::read(&target)?, b"keep me");
    Ok(())
}

#[test]
fn recover_untitled_through_host_protocol() -> Result<()> {
    use rusty_office::protocol::{FileRequest, file_command};
    let temp = tempfile::tempdir()?;
    let dir = temp.path().join("draft");
    let mut active = None;
    file_command(&mut active, FileRequest::NewWord)?;
    file_command(
        &mut active,
        FileRequest::Drafts {
            directory: Some(dir.clone()),
        },
    )?;
    add(active.as_mut().unwrap(), "не сохранено")?;
    drop(active);
    let mut reopened = None;
    let versions = file_command(
        &mut reopened,
        FileRequest::DraftVersions {
            directory: dir.clone(),
        },
    )?;
    assert_eq!(versions.as_array().unwrap().len(), 1);
    file_command(
        &mut reopened,
        FileRequest::RecoverDraft {
            directory: dir,
            id: None,
        },
    )?;
    assert!(
        reopened
            .as_mut()
            .unwrap()
            .word()?
            .text()
            .contains("не сохранено")
    );
    Ok(())
}

#[test]
fn separate_backup_survives_loss_of_source_directory() -> Result<()> {
    use rusty_office::protocol::{FileRequest, file_command};
    let temp = tempfile::tempdir()?;
    let work = temp.path().join("Работа");
    fs::create_dir(&work)?;
    let directory = temp.path().join("Резерв");
    let path = work.join("отчёт.xlsx");
    let mut doc = Session::new_excel(&[])?;
    doc.save(&path)?;
    let original = doc.snapshot();
    let store = Recovery::in_directory(&directory);
    let first_id = store.backup(&doc)?;
    doc.request(br#"{"op":"excel","edits":[{"sheet":"Sheet1","at":"A1","values":[[789]]}]}"#)?;
    let edited = doc.snapshot();
    let mut current = Some(doc);
    let result = file_command(&mut current, FileRequest::Backup { directory })?;
    drop(current);
    assert_eq!(fs::read(path)?, &*original);
    fs::remove_dir_all(work)?;
    assert_eq!(store.latest()?.bytes(), &*edited);
    assert_eq!(
        store.recover(result["id"].as_str().unwrap())?.bytes(),
        &*edited
    );
    assert_eq!(store.recover(&first_id)?.bytes(), &*original);
    let dest = temp.path().join("копия.xlsx");
    store.latest()?.save(&dest)?;
    assert_eq!(Session::open(dest)?.bytes(), &*edited);
    Ok(())
}

#[cfg(unix)]
#[test]
fn refuses_redirected_history_directory() -> Result<()> {
    let temp = tempfile::tempdir()?;
    let target = temp.path().join("other");
    fs::create_dir(&target)?;
    std::os::unix::fs::symlink(&target, temp.path().join(".rusty-office"))?;
    let path = temp.path().join("test.docx");
    let mut doc = Session::new_word()?;
    assert!(doc.save(&path).is_err());
    assert!(Recovery::for_path(&path)?.versions().is_err());
    assert!(!path.exists());
    assert_eq!(fs::read_dir(target)?.count(), 0);
    Ok(())
}
