use rusty_office::{Result, Session, protocol::Export};
use serde_json::{Value, json};

fn call(doc: &mut Session, value: Value) -> Result<Value> {
    let bytes = doc.request(&serde_json::to_vec(&value)?)?;
    Ok(serde_json::from_slice::<Value>(&bytes)?["result"].take())
}

fn read(doc: &mut Session) -> Result<Value> {
    call(doc, json!({"op":"paragraphs","start":0,"count":20}))
}

#[test]
fn pages_sections_fields_and_paragraph_layout() -> Result<()> {
    let mut doc = Session::new_word()?;
    call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"paragraph","text":"Один"},
            {"op":"new_page","text":"Два"},
            {"op":"paragraph_format","paragraph":0,"format":{"align":"right","line_spacing":1.5,"left_pt":24,"first_line_pt":-12,"before_pt":6,"after_pt":8,"widow_control":true}},
            {"op":"page_setup","setup":{"paper":"a4","orientation":"landscape","margins_mm":{"left":25,"right":10,"top":16,"bottom":15},"start_number":3}},
            {"op":"page_numbers","total":true,"prefix":"Стр. "}
        ]}),
    )?;
    let mut doc = Session::from_bytes(doc.snapshot())?;
    let section = call(&mut doc, json!({"op":"sections"}))?;
    assert_eq!(section[0]["orientation"], "landscape");
    assert!((section[0]["width_mm"].as_f64().unwrap() - 297.).abs() < 0.03);
    assert_eq!(section[0]["start_number"], 3);
    let pars = read(&mut doc)?;
    assert_eq!(pars[0]["format"]["first_line_pt"], -12.0);
    assert_eq!(pars[1]["page_break_before"], true);
    assert_eq!(doc.page_count()?, 2);
    assert!(doc.export(Export::Pdf)?.starts_with(b"%PDF-"));
    let snap = doc.snapshot();
    assert!(call(&mut doc,json!({"op":"word","edits":[{"op":"page_setup","setup":{"paper":"a5","orientation":"portrait","margins_mm":{"left":90,"right":90,"top":10,"bottom":10}}}]})).is_err());
    assert_eq!(doc.bytes(), &*snap);
    call(
        &mut doc,
        json!({"op":"word","edits":[{"op":"page_break","paragraph":1,"enabled":false}]}),
    )?;
    assert_eq!(doc.page_count()?, 1);
    Ok(())
}

#[test]
fn word_clipboard_preserves_runs_and_destination_in_plain_mode() -> Result<()> {
    let mut src = Session::new_word()?;
    call(
        &mut src,
        json!({"op":"word","edits":[
           {"op":"paragraph","text":"aБ🦀","font":{"bold":true,"color":"123456"}},
           {"op":"append_run","paragraph":0,"text":"вгд","font":{"italic":true,"highlight":"yellow","script":"superscript"}},
           {"op":"paragraph","text":"бета","font":{"underline":true}}
        ]}),
    )?;
    let clip = call(
        &mut src,
        json!({"op":"copy_word","range":{"paragraph":0,"start":1,"end_paragraph":1,"end":2}}),
    )?;
    assert_eq!(clip["paragraphs"][0]["runs"][0]["text"], "Б🦀");
    assert_eq!(
        clip["paragraphs"][0]["runs"][1]["font"]["highlight"],
        "yellow"
    );
    let mut doc = Session::new_word()?;
    call(
        &mut doc,
        json!({"op":"word","edits":[{"op":"paragraph","text":"XY","font":{"strike":true}}]}),
    )?;
    let original = doc.snapshot();
    for mode in ["source", "plain"] {
        let change = call(
            &mut doc,
            json!({"op":"word","edits":[{"op":"paste","range":{"paragraph":0,"start":1,"end":1},"content":clip,"mode":mode}]}),
        )?;
        assert_eq!(change[0], json!({"paragraph":1,"offset":2}));
        let pars = read(&mut Session::from_bytes(doc.snapshot())?)?;
        assert_eq!(pars[0]["text"], "XБ🦀вгд");
        assert_eq!(pars[1]["text"], "беY");
        assert_eq!(pars[0]["runs"][1]["bold"], mode == "source");
        assert_eq!(pars[0]["runs"][1]["strike"], mode == "plain");
        assert_eq!(pars[1]["runs"][0]["underline"], mode == "source");
        assert_eq!(pars[1]["runs"][1]["strike"], true);
        doc.undo()?;
        assert_eq!(doc.bytes(), &*original);
    }
    Ok(())
}

#[test]
fn word_selection_replace_format_and_clear_are_atomic() -> Result<()> {
    let mut doc = Session::new_word()?;
    call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"paragraph","text":"абв","font":{"bold":true}},
            {"op":"append_run","paragraph":0,"text":"где","font":{"italic":true}},
            {"op":"format_range","range":{"paragraph":0,"start":2,"end":5},"font":{"color":"112233","highlight":"green","script":"subscript"}}
        ]}),
    )?;
    let p = read(&mut doc)?;
    let runs = &p[0]["runs"];
    assert_eq!(runs[1]["text"], "в");
    assert_eq!(runs[1]["bold"], true);
    assert_eq!(runs[2]["text"], "гд");
    assert_eq!(runs[2]["italic"], true);
    assert_eq!(runs[2]["script"], "subscript");
    assert_eq!(runs[3]["color"], Value::Null);
    call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"clear_format","range":{"paragraph":0,"start":0,"end":5}},
            {"op":"paste","range":{"paragraph":0,"start":1,"end":4},"content":"А\tБ\r\nВ"}
        ]}),
    )?;
    let p = read(&mut doc)?;
    assert_eq!(p[0]["text"], "аА\tБ");
    assert_eq!(p[0]["runs"][0]["bold"], false);
    assert_eq!(p[1]["text"], "Вде");
    let old = doc.snapshot();
    assert!(
        call(
            &mut doc,
            json!({"op":"word","edits":[
                {"op":"paragraph","text":"x"},
                {"op":"paste","range":{"paragraph":0,"start":2,"end":1234},"content":"invalid"}
            ]})
        )
        .is_err()
    );
    assert_eq!(doc.bytes(), &*old);
    call(
        &mut doc,
        json!({"op":"word","edits":[{"op":"paste","range":{"paragraph":0,"start":1,"end_paragraph":1,"end":1},"content":""}]}),
    )?;
    assert_eq!(read(&mut doc)?[0]["text"], "аде");
    Ok(())
}

#[test]
fn print_settings_in_both_directions() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[
            {"action":"page_breaks","rows":[3,6],"columns":[2]},
            {"action":"page_setup","setup":{"paper":"a4","orientation":"landscape","grid_lines":true,"center_horizontally":true,
                "margins_mm":{"left":20,"right":10,"top":15,"bottom":25}}},
            {"action":"page_breaks","rows":[10,20]}
        ]}),
    )?;
    let mut doc = Session::from_bytes(doc.snapshot())?;
    let data = call(&mut doc, json!({"op":"layout","sheet":"Sheet1"}))?;
    assert_eq!(data["print"]["orientation"], "landscape");
    assert_eq!(data["print"]["margins_mm"]["top"], 15.);
    assert_eq!(data["print"]["grid_lines"], true);
    assert_eq!(data["print"]["rows"], json!([10, 20]));
    assert_eq!(data["print"]["columns"], json!([2]));
    call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[{"action":"page_breaks","rows":[],"columns":[]}]}),
    )?;
    let data = call(&mut doc, json!({"op":"layout","sheet":"Sheet1"}))?;
    assert_eq!(data["print"]["rows"], json!([]));
    let before = doc.snapshot();
    assert!(call(&mut doc,json!({"op":"change_layout","sheet":"Sheet1","changes":[{"action":"page_breaks","rows":[1,1]}]})).is_err());
    assert_eq!(doc.bytes(), &*before);
    Ok(())
}

fn excel_clip(doc: &mut Session, at: &str) -> Result<Value> {
    call(
        doc,
        json!({"op":"copy_range","sheet":"Sheet1","at":at,"rows":2,"columns":2}),
    )
}

fn first_format(clip: &Value) -> &Value {
    let f = &clip["formatting"];
    &f["palette"][f["ids"][0][0].to_string()]
}

#[test]
fn excel_paste_modes_recalc_and_history() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    call(
        &mut doc,
        json!({"op":"excel","edits":[
            {"sheet":"Sheet1","at":"A1","values":[[7,{"formula":"=A1*2"}],["Ёж",true]]},
            {"sheet":"Sheet1","at":"D3","values":[[25,{"formula":"=D3+10"}],[0,null]]},
            {"sheet":"Sheet1","at":"G1","values":[[{"formula":"=D3*2"}]]}
        ]}),
    )?;
    call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[
            {"action":"style","range":"A1","format":{"bold":true,"fill":"FFEECC","color":"ABCDEF","family":"Test & Co","horizontal":"center","vertical":"top","rotation":-45,"border":"33DDFF","strike":true}},
            {"action":"style","range":"D3","format":{"italic":true}}
        ]}),
    )?;
    let clip = excel_clip(&mut doc, "A1")?;
    assert_eq!(clip["values"][0][1].as_f64(), Some(14.));
    let before = doc.snapshot();
    for mode in ["values", "source", "formats"] {
        call(
            &mut doc,
            json!({"op":"paste_range","sheet":"Sheet1","at":"D3","mode":mode,"content":clip}),
        )?;
        let mut saved = Session::from_bytes(doc.snapshot())?;
        let pasted = excel_clip(&mut saved, "D3")?;
        assert_eq!(first_format(&pasted)["italic"], mode == "values");
        assert_eq!(first_format(&pasted)["bold"], mode != "values");
        let cells = call(
            &mut saved,
            json!({"op":"range","sheet":"Sheet1","at":"D3","rows":1,"columns":2}),
        )?;
        assert_eq!(cells[0][1]["formula"].is_string(), mode == "formats");
        let calc = call(
            &mut saved,
            json!({"op":"range","sheet":"Sheet1","at":"G1","rows":1,"columns":1}),
        )?;
        assert_eq!(
            calc[0][0]["value"].as_f64(),
            Some(if mode == "formats" { 50. } else { 14. })
        );
        if mode != "formats" {
            assert_eq!(pasted["values"], clip["values"]);
        }
        doc.undo()?;
        assert_eq!(doc.bytes(), &*before);
    }
    let mut other = Session::new_excel(&[])?;
    call(
        &mut other,
        json!({"op":"paste_range","sheet":"Sheet1","at":"B2","mode":"source","content":clip}),
    )?;
    let pasted = excel_clip(&mut other, "B2")?;
    assert_eq!(first_format(&pasted), first_format(&clip));
    assert_eq!(pasted["values"], clip["values"]);
    Ok(())
}

#[test]
fn excel_tsv_is_literal_and_malformed_clip_cannot_change_values() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    call(
        &mut doc,
        json!({"op":"paste_tsv","sheet":"Sheet1","at":"B1","text":"=1+1\t001\r\nПривет\tТекст\n"}),
    )?;
    let mut clip = excel_clip(&mut doc, "B1")?;
    assert_eq!(
        clip["values"],
        json!([["=1+1", "001"], ["Привет", "Текст"]])
    );
    let before = doc.snapshot();
    clip["formatting"]["ids"][1][0] = json!(1000000);
    for req in [
        json!({"op":"paste_range","sheet":"Sheet1","at":"A3","mode":"source","content":clip}),
        json!({"op":"paste_range","sheet":"Sheet1","at":"XFD1","mode":"values","content":clip}),
        json!({"op":"paste_tsv","sheet":"Sheet1","at":"A1","text":"1\t2\n3"}),
        json!({"op":"paste_tsv","sheet":"Sheet1","at":"A1","text":"changed","revision":0}),
        json!({"op":"paste_range","sheet":"Sheet1","at":"A1","mode":"values","content":{"values":[[{"formula":"=1+1"}]]}}),
    ] {
        assert!(call(&mut doc, req).is_err());
        assert_eq!(doc.bytes(), &*before);
    }
    Ok(())
}

#[test]
fn format_empty_and_sparse_cells_without_losing_neighbors() -> Result<()> {
    let mut doc = Session::new_excel(&[])?;
    call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[
            {"action":"style","range":"A1:B2","format":{"bold":true,"horizontal":"center"}}
        ]}),
    )?;
    assert_eq!(first_format(&excel_clip(&mut doc, "A1")?)["bold"], true);
    call(
        &mut doc,
        json!({"op":"excel","edits":[
            {"sheet":"Sheet1","at":"A1","values":[["before"]]},
            {"sheet":"Sheet1","at":"E3","values":[["after"]]},
            {"sheet":"Sheet1","at":"C4","values":[[42]]}
        ]}),
    )?;
    call(
        &mut doc,
        json!({"op":"change_layout","sheet":"Sheet1","changes":[
            {"action":"style","range":"B2:D4","format":{"fill":"112233","wrap":true}},
            {"action":"style","range":"C3","format":{"fill":"112233","wrap":true}}
        ]}),
    )?;
    let mut doc = Session::from_bytes(doc.snapshot())?;
    let v = call(
        &mut doc,
        json!({"op":"range","sheet":"Sheet1","at":"A1","rows":4,"columns":5}),
    )?;
    assert_eq!(v[0][0]["value"], "before");
    assert_eq!(v[2][4]["value"], "after");
    assert_eq!(v[3][2]["value"].as_f64(), Some(42.));
    assert_eq!(first_format(&excel_clip(&mut doc, "C3")?)["fill"], "112233");
    let bad = json!({"op":"change_layout","sheet":"Sheet1","changes":[{"action":"style","range":"A1:XFD1048576","format":{}}]});
    assert!(call(&mut doc, bad).is_err());
    Ok(())
}

#[test]
fn first_paste_section_columns_and_existing_footer() -> Result<()> {
    let mut doc = Session::new_word()?;
    call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"paste","range":{"paragraph":0,"start":0,"end":0},"content":"Заголовок\nПервая колонка"},
            {"op":"section_break","paragraph":0},
            {"op":"page_setup","setup":{"section":1,"columns":2,"column_gap_mm":10,"column_separator":true}},
            {"op":"footer","text":"Сохранить"},
            {"op":"page_numbers","section":1}
        ]}),
    )?;
    let mut doc = Session::from_bytes(doc.snapshot())?;
    let sections = call(&mut doc, json!({"op":"sections"}))?;
    assert_eq!(sections[1]["columns"], 2);
    assert_eq!(sections[1]["column_separator"], true);
    assert!(doc.word()?.footer_text().unwrap().contains("Сохранить"));
    assert_eq!(read(&mut doc)?[1]["text"], "Первая колонка");
    Ok(())
}

#[test]
fn selections_refuse_anchored_content_and_intervening_tables() -> Result<()> {
    let mut doc = Session::new_word()?;
    call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"paragraph","text":"До"},
            {"op":"table","rows":[["Внутри"]]},
            {"op":"paragraph","text":"После"},
            {"op":"comment","anchor":"После","author":"Автор","text":"Сохранить"}
        ]}),
    )?;
    let before = doc.snapshot();
    for p in [0, 1] {
        assert!(call(&mut doc,json!({"op":"word","edits":[{"op":"paste","range":{"paragraph":p,"start":0,"end_paragraph":1,"end":1},"content":"нет"}]})).is_err());
    }
    assert_eq!(doc.bytes(), &*before);
    Ok(())
}

#[test]
fn editable_equations_survive_save_replace_and_undo() -> Result<()> {
    let mut doc = Session::new_word()?;
    let formula = r"\frac{a}{2}+\sqrt{x^2+y^2}";
    let preview = call(&mut doc, json!({"op":"equation_preview","latex":formula}))?;
    assert!(preview["mathml"].as_str().unwrap().contains("<mfrac>"));
    call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"paragraph","text":"Ответ: "},
            {"op":"equation","paragraph":0,"latex":formula},
            {"op":"append_run","paragraph":0,"text":" и "},
            {"op":"equation","paragraph":0,"latex":r"\sum_{i=1}^{n}{x_i}"},
            {"op":"append_run","paragraph":0,"text":"."}
        ]}),
    )?;
    let mut doc = Session::from_bytes(doc.snapshot())?;
    let items = read(&mut doc)?;
    let eq = &items[0]["equations"];
    assert_eq!(eq[0]["before_run"], 1);
    assert_eq!(eq[1]["before_run"], 2);
    assert_eq!(eq[0]["mathml"], preview["mathml"]);
    assert!(doc.export(Export::Pdf)?.starts_with(b"%PDF-"));
    call(
        &mut doc,
        json!({"op":"word","edits":[{"op":"equation","paragraph":0,"replace":0,"latex":r"\sqrt{9}=3"}]}),
    )?;
    let changed = read(&mut Session::from_bytes(doc.snapshot())?)?;
    assert!(
        changed[0]["equations"][0]["mathml"]
            .as_str()
            .unwrap()
            .contains("<msqrt>")
    );
    assert_ne!(changed[0]["equations"][0], eq[0]);
    assert_eq!(changed[0]["equations"][1], eq[1]);
    call(&mut doc, json!({"op":"undo"}))?;
    assert_eq!(read(&mut doc)?, items);
    Ok(())
}

#[test]
fn invalid_equation_does_not_change_document() -> Result<()> {
    let mut doc = Session::new_word()?;
    let original = doc.snapshot();
    for latex in ["", r"\frac{x}{", r"\unknown{x}", &"a".repeat(8193)] {
        assert!(call(&mut doc,json!({"op":"word","edits":[{"op":"paragraph","text":"discard"},{"op":"equation","paragraph":0,"latex":latex}]})).is_err());
        assert_eq!(doc.bytes(), &*original);
    }
    Ok(())
}
