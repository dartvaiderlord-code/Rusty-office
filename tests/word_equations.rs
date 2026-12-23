use rusty_office::{Result, Session};
use serde_json::{Value, json};
use std::io::{Cursor, Read, Write};

const WORD: &str = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
const MATH: &str = "http://schemas.openxmlformats.org/officeDocument/2006/math";
const MATH_STRICT: &str = "http://purl.oclc.org/ooxml/officeDocument/math";
const REL: &str = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const MAIN: &str = "word/document.xml";
const DISPLAY: &str = r#"<m:oMathPara><m:oMathParaPr><m:jc m:val="center"/></m:oMathParaPr>
<m:oMath><m:d><m:dPr><m:begChr m:val="{"/><m:endChr m:val=""/></m:dPr><m:e>
<m:eqArr><m:e><m:r><m:t>x+y=9</m:t></m:r></m:e><m:e><m:r><m:t>x−y=3</m:t></m:r></m:e></m:eqArr>
</m:e></m:d></m:oMath>
<m:oMath><m:groupChr><m:groupChrPr><m:chr m:val="⏟"/><m:pos m:val="bot"/></m:groupChrPr>
<m:e><m:r><m:t>x₁+⋯+xₙ</m:t></m:r></m:e></m:groupChr></m:oMath></m:oMathPara>"#;
const NESTED: &str = r#"<m:oMath><m:func><m:fName><m:r><m:rPr><m:sty m:val="p"/></m:rPr><m:t>cos</m:t></m:r></m:fName>
<m:e><m:f><m:num><m:rad><m:radPr><m:degHide m:val="1"/></m:radPr><m:deg/>
<m:e><m:r><m:t>α+β</m:t></m:r></m:e></m:rad></m:num><m:den><m:r><m:t>42</m:t></m:r></m:den></m:f></m:e>
</m:func><m:r><m:t>+</m:t></m:r><m:bar><m:barPr><m:pos m:val="top"/></m:barPr><m:e>
<m:r><w:rPr><w:b/></w:rPr><m:t>u&amp;v</m:t></m:r></m:e></m:bar></m:oMath>"#;

// Independent OPC fixture. No equation or document writer is used to
// construct the source, so unsupported OfficeMath nodes cannot disappear.
fn source(body: &str, strict: bool) -> Result<Session> {
    let mut zip = zip::ZipWriter::new(Cursor::new(Vec::new()));
    let mut xml = format!(
        r#"<w:document xmlns:w="{WORD}" xmlns:m="{MATH}"><w:body>{body}<w:sectPr/></w:body></w:document>"#
    );
    let rel = if strict {
        xml = xml
            .replace(WORD, "http://purl.oclc.org/ooxml/wordprocessingml/main")
            .replace(MATH, MATH_STRICT);
        "http://purl.oclc.org/ooxml/officeDocument/relationships"
    } else {
        REL
    };
    let relationships = format!(
        r#"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{rel}/officeDocument" Target="word/document.xml"/></Relationships>"#
    );
    for (name, data) in [
        (
            "[Content_Types].xml",
            r#"<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>"#,
        ),
        ("_rels/.rels", &relationships),
        (MAIN, &xml),
        ("customXml/item1.xml", "<metadata>Sample</metadata>"),
    ] {
        zip.start_file(name, zip::write::SimpleFileOptions::default())?;
        zip.write_all(data.as_bytes())?;
    }
    Session::from_bytes(zip.finish()?.into_inner())
}
fn fixture(strict: bool) -> Result<Session> {
    source(
        &format!(
            r#"<w:p><w:r><w:t>А📦</w:t></w:r>
<w:hyperlink w:anchor="local"><w:r><w:t>Б</w:t></w:r></w:hyperlink>{NESTED}
<w:r><w:t>В</w:t></w:r><m:oMath><m:r><m:t>k</m:t></m:r></m:oMath></w:p><w:p>{DISPLAY}</w:p>"#
        ),
        strict,
    )
}
fn call(doc: &mut Session, req: Value) -> Result<Value> {
    Ok(doc.execute(serde_json::from_value(req)?)?["result"].take())
}
fn read(doc: &mut Session) -> Result<Value> {
    call(doc, json!({"op":"paragraphs","start":0,"count":20}))
}
fn part(doc: &Session, name: &str) -> Result<String> {
    let mut xml = String::new();
    zip::ZipArchive::new(Cursor::new(doc.bytes()))?
        .by_name(name)?
        .read_to_string(&mut xml)?;
    Ok(xml)
}

#[test]
fn nested_functions_equation_arrays_and_hyperlink_positions() -> Result<()> {
    for strict in [false, true] {
        let mut doc = fixture(strict)?;
        assert_eq!(doc.is_strict(), strict);
        let before = doc.snapshot();
        let data = read(&mut doc)?;
        assert_eq!(data[0]["text"], "А📦БВ");
        let first = &data[0]["equations"][0];
        assert_eq!(first["before_run"], 2);
        assert_eq!(first["offset_utf16"], 4);
        assert_eq!(first["limited"], true);
        assert_eq!(data[0]["equations"][1]["offset_utf16"], 5);
        let ml = first["mathml"].as_str().unwrap();
        roxmltree::Document::parse(ml)?;
        for token in [
            "cos",
            "<mfrac>",
            "<msqrt>",
            "α+β",
            "<mover",
            "mathvariant=\"bold\"",
            "u&amp;v",
        ] {
            assert!(ml.contains(token), "{token}: {ml}");
        }
        let display = &data[1]["equations"];
        assert_eq!(display.as_array().unwrap().len(), 2);
        assert_eq!(display[0]["display"], true);
        assert_eq!(display[0]["display_alignment"], "center");
        let ml = display[0]["mathml"].as_str().unwrap();
        assert_eq!(ml.matches("<mtr>").count(), 2);
        assert!(ml.contains("x+y=9") && ml.contains("x−y=3"));
        assert!(display[1]["mathml"].as_str().unwrap().contains('⏟'));
        assert_eq!(doc.bytes(), &*before);
    }
    Ok(())
}

#[test]
fn targeted_display_replacement_and_adjacent_typing_preserve_original_markup() -> Result<()> {
    for strict in [false, true] {
        let mut doc = fixture(strict)?;
        let original = doc.snapshot();
        let xml = part(&doc, MAIN)?;
        let before = read(&mut doc)?;
        let latex = r"\cos^2\theta+\sin^2\theta=1";
        let preview = call(&mut doc, json!({"op":"equation_preview","latex":latex}))?;
        call(
            &mut doc,
            json!({"op":"word","edits":[
                {"op":"patch_text","paragraph":0,"from":"А📦БВ","text":"А📦БВГ","fragments":[["А📦","А📦"],["Б","Б"],["В","ВГ"]]},
                {"op":"patch_equation","paragraph":1,"index":1,"from_mathml":before[1]["equations"][1]["mathml"],"latex":latex}
            ]}),
        )?;
        let saved = doc.snapshot();
        let after = part(&doc, MAIN)?;
        assert!(after.contains(NESTED));
        assert!(after.contains(DISPLAY.split("<m:groupChr>").next().unwrap()));
        assert!(after.contains(if strict { MATH_STRICT } else { MATH }));
        if strict {
            assert!(!after.contains(MATH));
        }
        assert!(xml.contains("<m:groupChr>") && !after.contains("<m:groupChr>"));
        assert_eq!(
            part(&doc, "customXml/item1.xml")?,
            "<metadata>Sample</metadata>"
        );
        let result = read(&mut Session::from_bytes(saved.clone())?)?;
        assert_eq!(result[0]["equations"][0], before[0]["equations"][0]);
        assert_eq!(result[0]["equations"][1]["offset_utf16"], 6);
        assert_eq!(
            result[0]["equations"][1]["mathml"],
            before[0]["equations"][1]["mathml"]
        );
        assert_eq!(result[0]["text"], "А📦БВГ");
        assert_eq!(result[1]["equations"][0], before[1]["equations"][0]);
        assert_eq!(result[1]["equations"][1]["mathml"], preview["mathml"]);
        doc.undo()?;
        assert_eq!(doc.bytes(), &*original);
        doc.redo()?;
        assert_eq!(doc.bytes(), &*saved);
    }
    Ok(())
}

#[test]
fn equation_conflicts_and_invalid_input_are_atomic() -> Result<()> {
    let mut doc = fixture(false)?;
    let first = read(&mut doc)?[0]["equations"][0]["mathml"].take();
    let change =
        json!({"op":"patch_equation","paragraph":0,"index":0,"from_mathml":first,"latex":"x^2"});
    let before = doc.snapshot();
    let rev = doc.revision();
    for invalid in [
        change.clone(),
        json!({"op":"patch_equation","paragraph":0,"index":1,"from_mathml":first,"latex":"x"}),
        json!({"op":"patch_equation","paragraph":9,"index":0,"from_mathml":first,"latex":"x"}),
        json!({"op":"patch_equation","paragraph":1,"index":0,"from_mathml":read(&mut doc)?[1]["equations"][0]["mathml"],"latex":r"\unknown{a}"}),
    ] {
        assert!(call(&mut doc, json!({"op":"word","edits":[change,invalid]})).is_err());
        assert_eq!(doc.bytes(), &*before);
        assert_eq!(doc.revision(), rev);
    }
    Ok(())
}

#[test]
fn extra_latex_symbols_functions_and_delimiters_reopen_as_native_omml() -> Result<()> {
    for (latex, required) in [
        (r"\cos x+\tan y+\sin\gamma", "γ"),
        (r"\mathbb{R}\setminus\mathbb{Q}", "ℝ∖ℚ"),
        (r"\frac{\xi+\rho+\psi}{\sqrt{\delta}}", "ξ+ρ+ψ"),
        (r"\begin{cases}x&x\ge0\\-x&x<0\end{cases}", "<mtable>"),
        (r"\begin{vmatrix}a&b\\c&d\end{vmatrix}", "<mtable>"),
        (r"\left\{x\in\mathbb{R}\right\}", "ℝ"),
    ] {
        let mut doc = Session::new_word()?;
        let preview = call(&mut doc, json!({"op":"equation_preview","latex":latex}))?;
        assert!(
            preview["mathml"].as_str().unwrap().contains(required),
            "{latex}: {preview}"
        );
        call(
            &mut doc,
            json!({"op":"word","edits":[{"op":"paragraph","text":""},{"op":"equation","paragraph":0,"latex":latex}]}),
        )?;
        let saved = read(&mut Session::from_bytes(doc.snapshot())?)?;
        assert_eq!(
            saved[0]["equations"][0]["mathml"], preview["mathml"],
            "{latex}"
        );
        assert!(part(&doc, MAIN)?.contains("<m:oMath"));
    }
    Ok(())
}

#[test]
fn legacy_symbol_runs_and_nested_office_math_keep_source_during_text_edits() -> Result<()> {
    let equation = r#"<m:oMath><m:box><m:e><m:oMath><m:r><w:sym w:font="Symbol" w:char="F061"/></m:r>
<m:r><w:rPr><w:rFonts w:ascii="Symbol"/></w:rPr><m:t>bg</m:t></m:r>
<m:r><w:sym w:font="Symbol" w:char="F0A3"/></m:r>
<m:r><m:t>6</m:t></m:r></m:oMath></m:e></m:box></m:oMath>"#;
    let mut doc = source(
        &format!("<w:p><w:r><w:t>Start</w:t></w:r>{equation}</w:p>"),
        false,
    )?;
    let data = read(&mut doc)?;
    let ml = data[0]["equations"][0]["mathml"].as_str().unwrap();
    assert!(
        ml.contains("α") && ml.contains("βγ") && ml.contains("≤") && ml.contains("6"),
        "{ml}"
    );
    call(
        &mut doc,
        json!({"op":"word","edits":[{"op":"patch_text","paragraph":0,"from":"Start","text":"Beginning"}]}),
    )?;
    assert!(part(&doc, MAIN)?.contains(equation));
    Ok(())
}

#[test]
fn explicit_display_alignment_and_alternate_math_prefix() -> Result<()> {
    let eq = format!(
        r#"<mathx:oMathPara xmlns:mathx="{MATH}"><mathx:oMathParaPr><mathx:jc mathx:val="right"/></mathx:oMathParaPr>
    <mathx:oMath><mathx:r><mathx:t>5</mathx:t></mathx:r></mathx:oMath></mathx:oMathPara>"#
    );
    let mut doc = source(&format!("<w:p>{eq}</w:p>"), false)?;
    let before = read(&mut doc)?;
    let item = &before[0]["equations"][0];
    assert_eq!(item["display_alignment"], "right");
    call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"patch_equation","paragraph":0,"index":0,"from_mathml":item["mathml"],"latex":"n^3"}
        ]}),
    )?;
    assert!(part(&doc, MAIN)?.contains(r#"<mathx:jc mathx:val="right"/>"#));
    let after = read(&mut Session::from_bytes(doc.snapshot())?)?;
    assert_eq!(after[0]["equations"][0]["display_alignment"], "right");
    assert!(
        after[0]["equations"][0]["mathml"]
            .as_str()
            .unwrap()
            .contains("<msup>")
    );
    Ok(())
}

#[test]
fn model_replacement_discards_no_longer_applicable_opaque_operands() -> Result<()> {
    let mut doc = source(&format!("<w:p>{NESTED}</w:p>"), false)?;
    call(
        &mut doc,
        json!({"op":"word","edits":[
            {"op":"equation","paragraph":0,"replace":0,"latex":"3+4=7"}
        ]}),
    )?;
    let xml = part(&doc, MAIN)?;
    assert!(!xml.contains("<m:bar>") && !xml.contains("<m:func>"));
    assert!(xml.contains("3+4=7"));
    Ok(())
}
