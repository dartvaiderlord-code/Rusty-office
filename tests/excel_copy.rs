use rusty_office::{Result, Session};
use serde_json::{Value, json};

fn call(doc: &mut Session, request: Value) -> Result<Value> {
    let output = doc.request(&serde_json::to_vec(&request)?)?;
    Ok(serde_json::from_slice::<Value>(&output)?["result"].take())
}

#[test]
fn rebase_formulas_across_sheets_and_preserve_move_and_values_modes() -> Result<()> {
    let mut doc = Session::new_excel(&["Input".into(), "Report".into(), "Unit Price".into()])?;
    call(
        &mut doc,
        json!({"op":"excel","edits":[
            {"sheet":"Input","at":"A1","values":[[2],[3]]},
            {"sheet":"Input","at":"B2","values":[[{"formula":"=A2+$A2+A$1+$A$1+'Unit Price'!A2"}]]},
            {"sheet":"Report","at":"A1","values":[[10,20],[30,0],[40,0]]},
            {"sheet":"Unit Price","at":"A2","values":[[5,0],[0,6]]}
        ]}),
    )?;
    let clip = call(
        &mut doc,
        json!({"op":"copy_range","sheet":"Input","at":"B2","rows":1,"columns":1}),
    )?;
    assert_eq!(clip["origin"], "B2");
    assert_eq!(clip["values"][0][0].as_f64(), Some(15.));
    for (mode, expected) in [("formulas", 76.), ("move", 85.), ("values", 15.)] {
        call(
            &mut doc,
            json!({"op":"paste_range","sheet":"Report","at":"C3","content":clip,"mode":mode}),
        )?;
        let mut saved = Session::from_bytes(doc.snapshot())?;
        let result = call(
            &mut saved,
            json!({"op":"copy_range","sheet":"Report","at":"C3","rows":1,"columns":1}),
        )?;
        assert_eq!(result["values"][0][0].as_f64(), Some(expected), "{mode}");
        match mode {
            "formulas" => assert_eq!(result["formulas"]["C3"], "B3+$A3+B$1+$A$1+'Unit Price'!B3"),
            "move" => assert_eq!(result["formulas"]["C3"], clip["formulas"]["B2"]),
            _ => assert!(result["formulas"].is_null()),
        }
        doc.undo()?;
    }
    Ok(())
}

#[test]
fn repeat_partial_tiles_with_styles_and_recalculate_in_one_transaction() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    call(
        &mut doc,
        json!({"op":"excel","edits":[
            {"sheet":"Sheet1","at":"A1","values":[[7,{"formula":"=A1*2"}]]},
            {"sheet":"Sheet1","at":"G1","values":[[{"formula":"=SUM(B2,D3)"}]]}
        ]}),
    )?;
    call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[
            {"action":"style","range":"B1","format":{"bold":true,"fill":"FFEECC"}}
        ]}),
    )?;
    let mut clip = call(
        &mut doc,
        json!({"op":"copy_range","sheet":"Sheet1","at":"A1","rows":1,"columns":2}),
    )?;
    clip["fill"] = json!({"rows":2,"columns":5});
    let before = doc.snapshot();
    let revision = doc.revision();
    call(
        &mut doc,
        json!({"op":"paste_range","sheet":"Sheet1","at":"A2","content":clip,"mode":"all"}),
    )?;
    assert_eq!(doc.revision(), revision + 1);
    let mut saved = Session::from_bytes(doc.snapshot())?;
    let result = call(
        &mut saved,
        json!({"op":"copy_range","sheet":"Sheet1","at":"A2","rows":2,"columns":5}),
    )?;
    assert_eq!(result["formulas"]["B2"], "A2*2");
    assert_eq!(result["formulas"]["D3"], "C3*2");
    assert_eq!(result["values"][1][4].as_f64(), Some(7.));
    assert_eq!(
        result["formatting"]["ids"][1][3],
        clip["formatting"]["ids"][0][1]
    );
    let total = call(
        &mut saved,
        json!({"op":"range","sheet":"Sheet1","at":"G1","rows":1,"columns":1}),
    )?;
    assert_eq!(total[0][0]["value"].as_f64(), Some(28.));
    doc.undo()?;
    assert_eq!(doc.bytes(), &*before);
    Ok(())
}

#[test]
fn reject_invalid_formula_origins_and_fills_before_writing() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    let before = doc.snapshot();
    for content in [
        json!({"values":[[3]],"formulas":{"A1":"=2+1"}}),
        json!({"origin":"B2","values":[[3]],"formulas":{"B1":"=2+1"}}),
        json!({"origin":"A1","values":[[3]],"formulas":{"A1":null}}),
        json!({"values":[[3]],"fill":{"rows":0,"columns":1}}),
        json!({"values":[[3]],"fill":{"rows":50001,"columns":2}}),
        json!({"values":[[3]],"fill":{"rows":1,"columns":16384}}),
    ] {
        let request =
            json!({"op":"paste_range","sheet":"Sheet1","at":"B2","content":content,"mode":"all"});
        assert!(call(&mut doc, request).is_err());
        assert_eq!(doc.bytes(), &*before);
        assert_eq!(doc.revision(), 0);
    }
    Ok(())
}

#[test]
fn upward_fill_keeps_formulas_and_styles_in_phase_with_a_partial_tile() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    call(
        &mut doc,
        json!({"op":"excel","edits":[
            {"sheet":"Sheet1","at":"D4","values":[
                [2,"red",{"formula":"=$D4+D$4"}],
                [4,"blue",{"formula":"=$D5+$D$5"}]
            ]}
        ]}),
    )?;
    call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[
            {"action":"style","range":"D5:F5","format":{"bold":true,"border":"AA3300"}}
        ]}),
    )?;
    let mut clip = call(
        &mut doc,
        json!({"op":"copy_range","sheet":"Sheet1","at":"D4","rows":2,"columns":3}),
    )?;
    let before = doc.snapshot();
    for copy in [false, true] {
        clip["fill"] = json!({"rows":3,"columns":3,"direction":"up","copy":copy});
        call(
            &mut doc,
            json!({"op":"paste_range","sheet":"Sheet1","at":"D1","content":clip,"mode":"all"}),
        )?;
        let mut saved = Session::from_bytes(doc.snapshot())?;
        let out = call(
            &mut saved,
            json!({"op":"copy_range","sheet":"Sheet1","at":"D1","rows":5,"columns":3}),
        )?;
        let numbers = if copy {
            [4., 2., 4., 2., 4.]
        } else {
            [-4., -2., 0., 2., 4.]
        };
        for (i, n) in numbers.into_iter().enumerate() {
            let from = (i + 1) % 2;
            assert_eq!(out["values"][i][0].as_f64(), Some(n));
            assert_eq!(out["values"][i][1], clip["values"][from][1]);
            assert_eq!(out["formatting"]["ids"][i], clip["formatting"]["ids"][from]);
        }
        assert_eq!(out["formulas"]["F1"], "$D1+$D$5");
        assert_eq!(out["formulas"]["F2"], "$D2+D$4");
        assert_eq!(out["formulas"]["F3"], "$D3+$D$5");
        assert_eq!(out["values"][0][2].as_f64(), Some(numbers[0] + 4.));
        doc.undo()?;
        assert_eq!(doc.bytes(), &*before);
    }
    Ok(())
}

#[test]
fn horizontal_fill_extends_each_line_and_repeats_irregular_sequences() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    call(
        &mut doc,
        json!({"op":"excel","edits":[
            {"sheet":"Sheet1","at":"C4","values":[
                [5,4.5,4],[1,2,7],["x","y","z"],
                [{"formula":"=C4+$C$4"},{"formula":"=D4+$C$4"},{"formula":"=E4+$C$4"}]
            ]}
        ]}),
    )?;
    let mut clip = call(
        &mut doc,
        json!({"op":"copy_range","sheet":"Sheet1","at":"C4","rows":4,"columns":3}),
    )?;
    for (direction, at) in [("left", "A4"), ("right", "F4")] {
        clip["fill"] = json!({"rows":4,"columns":2,"direction":direction});
        call(
            &mut doc,
            json!({"op":"paste_range","sheet":"Sheet1","at":at,"content":clip,"mode":"formulas"}),
        )?;
    }
    let out = call(
        &mut doc,
        json!({"op":"copy_range","sheet":"Sheet1","at":"A4","rows":4,"columns":7}),
    )?;
    assert_eq!(out["values"][0], json!([6., 5.5, 5., 4.5, 4., 3.5, 3.]));
    assert_eq!(out["values"][1], json!([2., 7., 1., 2., 7., 1., 2.]));
    assert_eq!(out["values"][2], json!(["y", "z", "x", "y", "z", "x", "y"]));
    assert_eq!(out["formulas"]["A7"], "A4+$C$4");
    assert_eq!(out["formulas"]["G7"], "G4+$C$4");
    Ok(())
}

#[test]
fn single_date_advances_by_one_day_but_constants_repeat() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    call(
        &mut doc,
        json!({"op":"excel","edits":[{"sheet":"Sheet1","at":"A3","values":[[45720,12]]}]}),
    )?;
    call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[
            {"action":"style","range":"A3","format":{"number_format":14}}
        ]}),
    )?;
    let mut clip = call(
        &mut doc,
        json!({"op":"copy_range","sheet":"Sheet1","at":"A3","rows":1,"columns":2}),
    )?;
    for (direction, at) in [("up", "A1"), ("down", "A4")] {
        clip["fill"] = json!({"rows":2,"columns":2,"direction":direction});
        call(
            &mut doc,
            json!({"op":"paste_range","sheet":"Sheet1","at":at,"content":clip,"mode":"all"}),
        )?;
    }
    let out = call(
        &mut doc,
        json!({"op":"copy_range","sheet":"Sheet1","at":"A1","rows":5,"columns":2}),
    )?;
    for i in 0..5 {
        assert_eq!(out["values"][i][0].as_f64(), Some(45718. + i as f64));
        assert_eq!(out["values"][i][1].as_f64(), Some(12.));
        assert_eq!(out["formatting"]["ids"][i], clip["formatting"]["ids"][0]);
    }
    Ok(())
}

#[test]
fn reject_overlaps_gaps_unaligned_targets_and_overflow_without_writing() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    let before = doc.snapshot();
    for (origin, direction, values) in [
        ("B2", "up", json!([[1], [2]])),
        ("B5", "up", json!([[1], [2]])),
        ("C3", "up", json!([[1], [2]])),
        ("C2", "left", json!([[1], [2]])),
        ("B3", "up", json!([[1e308], [-1e308]])),
        ("XFD2", "left", json!([[1, 2]])),
    ] {
        let clip = json!({"origin":origin,"values":values,"fill":{"direction":direction,"rows":1,"columns":1}});
        let request =
            json!({"op":"paste_range","sheet":"Sheet1","at":"B2","content":clip,"mode":"all"});
        assert!(call(&mut doc, request).is_err());
        assert_eq!(doc.bytes(), &*before);
        assert_eq!(doc.revision(), 0);
    }
    Ok(())
}
