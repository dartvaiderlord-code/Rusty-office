use rusty_office::{Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read};

const WORD: &str = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
fn edit(doc: &mut Session, edits: Value) -> Result<()> {
    doc.execute(serde_json::from_value(json!({"op":"word","edits":edits}))?)?;
    Ok(())
}
fn document(doc: &Session) -> Result<String> {
    let mut xml = String::new();
    zip::ZipArchive::new(Cursor::new(doc.bytes()))?
        .by_name("word/document.xml")?
        .read_to_string(&mut xml)?;
    Ok(xml)
}

#[test]
fn tabs_and_soft_breaks_are_run_children_on_both_write_paths() -> Result<()> {
    for fast in [true, false] {
        let mut d = Session::new_word()?;
        let mut edits =
            vec![json!({"op":"paragraph","text":"А & Б\t345\n<проба>\t","font":{"bold":true}})];
        if !fast {
            edits.push(json!({"op":"append_run","paragraph":0,"text":"\tещё"}));
        }
        edit(&mut d, json!(edits))?;
        let xml = document(&d)?;
        let dom = roxmltree::Document::parse(&xml)?;
        let count = |tag: &str| {
            dom.descendants()
                .filter(|n| n.has_tag_name((WORD, tag)))
                .count()
        };
        assert_eq!(count("tab"), if fast { 2 } else { 3 });
        assert_eq!(count("br"), 1);
        assert!(count("b") >= 1);
        assert!(
            dom.descendants()
                .filter(|n| n.has_tag_name((WORD, "t")))
                .all(|n| !n.text().unwrap_or("").contains(['\t', '\n']))
        );
        let mut reopened = Session::from_bytes(d.snapshot())?;
        let text = reopened.word()?.text();
        assert!(text.contains("А & Б\t345\n<проба>\t"));
    }
    Ok(())
}

#[test]
fn layout_only_preserves_math_text_and_undo() -> Result<()> {
    let mut d = Session::new_word()?;
    edit(
        &mut d,
        json!([{"op":"paragraph","text":"Итог"},{"op":"equation","paragraph":0,"latex":"x^2"},{"op":"paragraph","text":""}]),
    )?;
    let before = d.snapshot();
    let xml = document(&d)?;
    let math = |s: &str| {
        let dom = roxmltree::Document::parse(s).unwrap();
        s[dom
            .descendants()
            .find(|n| n.has_tag_name("oMath"))
            .unwrap()
            .range()]
        .to_owned()
    };
    edit(
        &mut d,
        json!([
            {"op":"patch_paragraph_layout","paragraph":0,"layout":{"tabs":[{"align":"right","position_pt":81.25}],"line":{"exact_pt":19.5}}},
            {"op":"patch_paragraph_layout","paragraph":1,"layout":{"mark":{"family":"Arial","points":17},"line":{"minimum_pt":22}}}
        ]),
    )?;
    let changed = document(&d)?;
    assert_eq!(math(&xml), math(&changed));
    for part in [
        "w:pos=\"1625\"",
        "w:line=\"390\"",
        "w:lineRule=\"exact\"",
        "w:lineRule=\"atLeast\"",
        "w:val=\"34\"",
    ] {
        assert!(changed.contains(part), "{part}");
    }
    let snapshot = d.snapshot();
    for invalid in [
        json!({"line":{"multiple":0.0}}),
        json!({"tabs":[{"align":"left","position_pt":12},{"align":"center","position_pt":9}]}),
        json!({"mark":{"points":-1}}),
    ] {
        assert!(
            edit(
                &mut d,
                json!([{"op":"patch_paragraph_layout","paragraph":0,"layout":invalid}])
            )
            .is_err()
        );
        assert_eq!(d.bytes(), snapshot.as_ref());
    }
    d.undo()?;
    assert_eq!(d.bytes(), before.as_ref());
    d.redo()?;
    assert_eq!(d.bytes(), snapshot.as_ref());
    Ok(())
}
