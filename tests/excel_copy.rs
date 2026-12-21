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
