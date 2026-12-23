#pragma once
#include "document.h"
#include "equation.h"
#include <zip.h>

// A standalone OfficeMath fixture exercises the XML reader independently
// of the LaTeX authoring code and of Word's default namespace prefixes.
inline void checkOfficeMath(const QTemporaryDir &tmp) {
    const auto path = tmp.filePath("office-math.docx");
    const QByteArray source = R"xml(<w:document
 xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"
 xmlns:m="http://schemas.openxmlformats.org/officeDocument/2006/math">
 <w:body><w:p><w:r><w:rPr><w:b/></w:rPr><w:t>А📦</w:t></w:r>
 <m:oMath><m:func><m:fName><m:r><m:t>cos</m:t></m:r></m:fName><m:e>
 <m:bar><m:barPr><m:pos m:val="top"/></m:barPr><m:e><m:r><m:t>u+v</m:t></m:r></m:e></m:bar>
 </m:e></m:func></m:oMath>
 <w:r><w:rPr><w:i/></w:rPr><w:t>Б</w:t></w:r>
 <m:oMath><m:r><m:t>k</m:t></m:r></m:oMath></w:p>
 <w:p><m:oMathPara><m:oMathParaPr><m:jc m:val="center"/></m:oMathParaPr><m:oMath>
 <m:eqArr><m:e><m:r><m:t>x+y=9</m:t></m:r></m:e><m:e><m:r><m:t>x−y=3</m:t></m:r></m:e></m:eqArr>
 </m:oMath></m:oMathPara></w:p><w:sectPr/></w:body></w:document>)xml";
    QMap<QByteArray, QByteArray> parts{
        {"[Content_Types].xml", R"xml(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
            <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
            <Default Extension="xml" ContentType="application/xml"/>
            <Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>
            </Types>)xml"},
        {"_rels/.rels", R"xml(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
            <Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/>
            </Relationships>)xml"},
        {"word/document.xml",source}};
    auto zip = zip_open(QFile::encodeName(path).constData(), ZIP_CREATE | ZIP_EXCL, nullptr);
    REQUIRE(zip);
    for (auto it = parts.cbegin(); it != parts.cend(); ++it) {
        auto body = zip_source_buffer(zip, it.value().constData(), it.value().size(), 0);
        REQUIRE(body && zip_file_add(zip, it.key().constData(), body, 0) >= 0);
    }
    REQUIRE(zip_close(zip) == 0);

    Engine engine;
    auto data = readWord(engine, path);
    REQUIRE(data.blocks.size() == 2);
    auto first = data.blocks.at(0).toObject();
    REQUIRE(first["layout_objects"].toBool());
    REQUIRE(first["equations"].toArray().at(0).toObject()["offset_utf16"].toInt() == 3);
    QTextDocument document;
    equations::Renderer renderer(&document);
    displayWord(&document, data);
    auto block = document.begin();
    REQUIRE(block.text() == QString("А📦") + QChar(QChar::ObjectReplacementCharacter) + "Б" +
                                QChar(QChar::ObjectReplacementCharacter));
    REQUIRE(block.begin().fragment().charFormat().fontWeight() == QFont::Bold);
    QTextCursor cursor(&document);
    cursor.setPosition(3);
    auto formula = equations::nearby(cursor);
    auto fmt = formula.charFormat();
    REQUIRE(fmt.boolProperty(equations::Limited));
    REQUIRE(fmt.stringProperty(equations::MathML).contains("<mover"));
    REQUIRE(fmt.stringProperty(equations::MathML).contains("cos"));
    auto size = renderer.intrinsicSize(&document, 3, fmt);
    REQUIRE(size.width() > 45 && size.height() > 15);
    auto system = equations::nearby(QTextCursor(block.next()));
    REQUIRE(!system.isNull());
    REQUIRE(block.next().blockFormat().alignment().testFlag(Qt::AlignHCenter));
    REQUIRE(renderer.intrinsicSize(&document, system.position(), system.charFormat()).height() > 26);
    WordSnapshot before(&document);
    cursor.setPosition(5);
    auto changed = equations::nearby(cursor);
    REQUIRE(changed.charFormat().stringProperty(equations::Source) == "k");
    auto preview = engine.request({{"op","equation_preview"},{"latex",R"(\frac{\cos x}{\sqrt{1+x^2}})"}}).toObject();
    equations::insert(changed,preview);
    cursor.setPosition(1);
    cursor.insertText("1");
    auto edits = before.changes(WordSnapshot(&document));
    REQUIRE(edits && edits->size() == 2);
    REQUIRE(edits->at(0).toObject()["op"] == "patch_equation");
    REQUIRE(edits->at(0).toObject()["index"] == 1);
    engine.request({{"op","word"},{"edits",*edits}});
    Package saved(engine.output("original"));
    auto xml = saved.part("word/document.xml");
    REQUIRE(xml.contains("А1📦"));
    REQUIRE(xml.contains("<m:f>") && xml.contains("<m:rad>"));
    REQUIRE(xml.contains(source.mid(source.indexOf("<m:oMath>"),
                                   source.indexOf("</m:oMath>") - source.indexOf("<m:oMath>"))));
    REQUIRE(xml.contains(source.mid(source.indexOf("<m:oMathPara>"))));
}
