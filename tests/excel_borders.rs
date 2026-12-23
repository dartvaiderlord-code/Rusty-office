use rusty_office::{Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read};

fn call(doc: &mut Session, req: Value) -> Result<Value> {
    Ok(doc.execute(serde_json::from_value(req)?)?["result"].take())
}
fn layout(doc: &mut Session, changes: Value) -> Result<()> {
    call(
        doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":changes}),
    )?;
    Ok(())
}
fn copy(doc: &mut Session, at: &str) -> Result<Value> {
    call(
        doc,
        json!({"op":"copy_range","sheet":"Sheet1","at":at,"rows":3,"columns":3}),
    )
}
fn format(clip: &Value, row: usize, col: usize) -> &Value {
    let f = &clip["formatting"];
    &f["palette"][f["ids"][row][col].to_string()]
}
fn styles(doc: &Session) -> Result<String> {
    let mut z = zip::ZipArchive::new(Cursor::new(doc.bytes()))?;
    let mut s = String::new();
    z.by_name("xl/styles.xml")?.read_to_string(&mut s)?;
    Ok(s)
}

fn grid() -> Value {
    json!({"action":"borders","range":"A1:C3",
        "left":{"style":"thick","color":"112233"},
        "right":{"style":"double","color":"223344"},
        "top":{"style":"dashed","color":"334455"},
        "bottom":{"style":"dashDot","color":"445566"},
        "inside_h":{"style":"dotted","color":"556677"},
        "inside_v":{"style":"medium","color":"667788"}})
}

#[test]
fn mixed_borders_keep_formats_and_formulas_and_paste_across_workbooks() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    call(
        &mut doc,
        json!({"op":"excel","edits":[{"sheet":"Sheet1","at":"A1","values":[[7,{"formula":"=A1*2"}]]}]}),
    )?;
    layout(
        &mut doc,
        json!([
            {"action":"style","range":"A1","format":{"italic":true,"fill":"FEDCBA","number_format_code":"0.0000","horizontal":"center"}},
            {"action":"style","range":"B1","format":{"strike":true,"number_format":10,"vertical":"top","rotation":-30}}
        ]),
    )?;
    let before = doc.snapshot();
    let changes = json!([grid(),
        {"action":"borders","range":"B2","diagonal_up":{"style":"hair","color":"FFFF11"},"diagonal_down":{"style":"hair","color":"FFFF11"}},
        {"action":"patch_style","range":"A1:C3","format":{"bold":true,"wrap":true}}
    ]);
    layout(&mut doc, changes.clone())?;
    let after = doc.snapshot();
    doc.undo()?;
    assert_eq!(doc.bytes(), &*before);
    doc.redo()?;
    assert_eq!(doc.bytes(), &*after);
    let mut doc = Session::from_bytes(after)?;
    let first = styles(&doc)?;
    layout(&mut doc, changes)?;
    assert_eq!(
        styles(&doc)?,
        first,
        "reapplying a style should reuse existing definitions"
    );
    let clip = copy(&mut doc, "A1")?;
    assert_eq!(clip["values"][0][1].as_f64(), Some(14.));
    assert_eq!(clip["formulas"]["B1"], "A1*2");
    let a = format(&clip, 0, 0);
    assert_eq!(a["italic"], true);
    assert_eq!(a["fill"], "FEDCBA");
    assert_eq!(a["number_format_code"], "0.0000");
    assert_eq!(a["horizontal"], "center");
    let b = format(&clip, 0, 1);
    assert_eq!(b["strike"], true);
    assert_eq!(b["number_format"], 10);
    assert_eq!(b["vertical"], "top");
    assert_eq!(b["rotation"], -30);
    let mut target = Session::new_excel(&[])?;
    call(
        &mut target,
        json!({"op":"paste_range","mode":"all","sheet":"Sheet1","at":"E4","content":clip}),
    )?;
    let mut saved = Session::from_bytes(target.snapshot())?;
    let pasted = copy(&mut saved, "E4")?;
    assert_eq!(pasted["formulas"]["F4"], "E4*2");
    assert_eq!(pasted["values"], clip["values"]);
    let lines = grid();
    for row in 0..3 {
        for col in 0..3 {
            let f = format(&clip, row, col);
            assert_eq!(f["bold"], true);
            assert_eq!(f["wrap"], true);
            let edges = &f["edges"];
            assert_eq!(
                edges["top"],
                lines[if row == 0 { "top" } else { "inside_h" }]
            );
            assert_eq!(
                edges["bottom"],
                lines[if row == 2 { "bottom" } else { "inside_h" }]
            );
            assert_eq!(
                edges["left"],
                lines[if col == 0 { "left" } else { "inside_v" }]
            );
            assert_eq!(
                edges["right"],
                lines[if col == 2 { "right" } else { "inside_v" }]
            );
            if (row, col) == (1, 1) {
                assert_eq!(
                    edges["diagonal_up"],
                    json!({"style":"hair","color":"FFFF11"})
                );
                assert_eq!(edges["diagonal_down"], edges["diagonal_up"]);
            } else {
                assert!(edges["diagonal_up"].is_null() && edges["diagonal_down"].is_null());
            }
            assert_eq!(format(&pasted, row, col), f);
        }
    }
    Ok(())
}

#[test]
fn replacing_or_erasing_a_shared_edge_clears_only_the_opposing_line() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    layout(
        &mut doc,
        json!([grid(),
            {"action":"borders","range":"B2","left":{"style":"none"},"bottom":{"style":"double","color":"AA4422"}}
        ]),
    )?;
    let clip = copy(&mut doc, "A1")?;
    let edges = |r, c| &format(&clip, r, c)["edges"];
    assert!(edges(1, 1)["left"].is_null());
    assert!(edges(1, 0)["right"].is_null());
    assert!(edges(2, 1)["top"].is_null());
    assert_eq!(
        edges(1, 1)["bottom"],
        json!({"style":"double","color":"AA4422"})
    );
    assert_eq!(edges(1, 0)["left"], grid()["left"]);
    assert_eq!(edges(2, 1)["bottom"], grid()["bottom"]);
    assert_eq!(edges(0, 1)["bottom"], grid()["inside_h"]);
    assert_eq!(edges(1, 2)["left"], grid()["inside_v"]);
    Ok(())
}

#[test]
fn merged_block_gets_an_outline_without_internal_grid_lines() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    layout(&mut doc, json!([{"action":"merge","range":"A1:B2"},grid()]))?;
    let mut doc = Session::from_bytes(doc.snapshot())?;
    let before = doc.snapshot();
    assert!(
        layout(
            &mut doc,
            json!([{"action":"borders","range":"B2:C3","top":{"style":"thin"}}])
        )
        .is_err()
    );
    assert_eq!(doc.bytes(), &*before);
    layout(&mut doc, json!([{"action":"unmerge","range":"A1:B2"}]))?;
    let clip = copy(&mut doc, "A1")?;
    for r in 0..2 {
        let left = &format(&clip, r, 0)["edges"];
        let right = &format(&clip, r, 1)["edges"];
        assert!(left["right"].is_null() && right["left"].is_null());
        assert_eq!(left["left"], grid()["left"]);
        assert_eq!(right["right"], grid()["inside_v"]);
    }
    for c in 0..2 {
        let top = &format(&clip, 0, c)["edges"];
        let bottom = &format(&clip, 1, c)["edges"];
        assert!(top["bottom"].is_null() && bottom["top"].is_null());
        assert_eq!(top["top"], grid()["top"]);
        assert_eq!(bottom["bottom"], grid()["inside_h"]);
    }
    Ok(())
}

#[test]
fn malformed_lines_and_style_patches_do_not_commit_partial_changes() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    let before = doc.snapshot();
    let revision = doc.revision();
    for bad in [
        json!({"action":"borders","range":"A1"}),
        json!({"action":"borders","range":"A1","top":{"style":"foo"}}),
        json!({"action":"borders","range":"A1","top":{"style":"thin","color":"ZZ0011"}}),
        json!({"action":"borders","range":"A1","diagonal_up":{"style":"thin"},"diagonal_down":{"style":"double"}}),
        json!({"action":"patch_style","range":"A1","format":{"edges":{}}}),
        json!({"action":"patch_style","range":"A1","format":{"bold":null}}),
        json!({"action":"patch_style","range":"A1","format":{"rotation":91}}),
        json!({"action":"patch_style","range":"A1","format":{"number_format":2,"number_format_code":"0.00"}}),
    ] {
        assert!(layout(&mut doc, json!([grid(), bad])).is_err(), "{bad}");
        assert_eq!(doc.bytes(), &*before);
        assert_eq!(doc.revision(), revision);
    }
    Ok(())
}
