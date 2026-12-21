use rusty_office::{
    Format, Result, Session,
    protocol::{FileRequest, Request, file_command},
};
use serde_json::json;
use std::fs;

#[test]
fn template_instances_keep_their_own_contents_and_history() -> Result<()> {
    for word in [true, false] {
        let mut original = if word {
            Session::new_word()?
        } else {
            Session::new_excel(&["Заказы".into()])?
        };
        let edit = |s: &str| {
            if word {
                json!({"op":"word","edits":[{"op":"paragraph","text":s}]})
            } else {
                json!({"op":"excel","edits":[{"sheet":"Заказы","at":"A1","values":[[s]]}]})
            }
        };
        original.request(&serde_json::to_vec(&edit("Основа"))?)?;
        let previous = original.snapshot();
        let rev = original.revision();
        assert!(Session::from_template_bytes(&previous).is_err());
        let template = original.as_template()?;
        assert_eq!(
            template.format(),
            if word { Format::Dotx } else { Format::Xltx }
        );
        assert!(template.as_template().is_err());
        assert_eq!(original.bytes(), previous.as_ref());
        assert_eq!(rev, original.revision());
        let mut copy = Session::from_template_bytes(template.bytes())?;
        assert_eq!(copy.format(), original.format());
        assert_eq!(copy.revision(), 0);
        assert!(!copy.can_undo());
        copy.request(&serde_json::to_vec(&edit("Копия"))?)?;
        assert!(copy.can_undo());
        copy.undo()?;
        let mut another = Session::from_template_bytes(template.bytes())?;
        let value = || {
            if word {
                Request::Text
            } else {
                Request::Range {
                    sheet: "Заказы".into(),
                    at: "A1".into(),
                    rows: 1,
                    columns: 1,
                }
            }
        };
        assert_eq!(
            copy.execute(value())?["result"],
            another.execute(value())?["result"]
        );
        assert!(
            another.execute(value())?["result"]
                .to_string()
                .contains("Основа")
        );
    }
    Ok(())
}

#[test]
fn file_protocol_keeps_active_document_and_checks_suffixes() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let template = dir.path().join("Бланк.DOTX");
    let wrong = dir.path().join("Wrong.xltx");
    let mut active = Some(Session::new_word()?);
    let response = file_command(
        &mut active,
        FileRequest::SaveTemplate {
            path: template.clone(),
        },
    )?;
    assert_eq!(response["result"]["format"], "docx");
    let saved = fs::read(&template)?;
    fs::write(&wrong, &saved)?;
    assert!(file_command(&mut active, FileRequest::FromTemplate { path: wrong }).is_err());
    assert_eq!(active.as_ref().unwrap().format(), Format::Docx);
    let response = file_command(
        &mut active,
        FileRequest::FromTemplate {
            path: template.clone(),
        },
    )?;
    assert_eq!(response["result"]["format"], "docx");
    assert!(active.as_mut().unwrap().save(&template).is_err());
    assert_eq!(fs::read(template)?, saved);
    Ok(())
}
