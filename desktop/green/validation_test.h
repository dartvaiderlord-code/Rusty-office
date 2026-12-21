#pragma once
#include <zip.h>

// Attach existing SpreadsheetML validation rules to a generated two-sheet
// workbook, then exercise the actual grid, popup, write and save paths.
static void checkValidationLists(OfficeWindow &win, Grid *grid, Cells *cells) {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString file = tmp.filePath("choices.xlsx"), saved = tmp.filePath("saved.xlsx");
    Engine fresh;
    fresh.file({{"op", "new_excel"}, {"sheets", Array{"List", "Склад '26"}}});
    Obj local{{"sheet", "List"}, {"at", "D1"}, {"values", Array{Array{18, 19}, Array{42, 43}}}};
    Obj other{{"sheet", "Склад '26"}, {"at", "A1"}, {"values", Array{Array{"North"}, Array{"South"}}}};
    fresh.request({{"op", "excel"}, {"edits", Array{local, other}}});
    const auto bytes = fresh.output("original");
    Package original(bytes);
    const auto tab = worksheetPath(original, "List");
    auto xml = original.part(tab);
    const auto end = xml.indexOf("</sheetData>");
    REQUIRE(end >= 0);
    xml.insert(end + 12, R"xml(<dataValidations count="7">
 <dataValidation type="list" sqref="A1 A5:A15"><formula1>"OK,007,=1+1"</formula1></dataValidation>
 <dataValidation type="list" sqref="B1:B1048576"><formula1>'Склад ''26'!$A$1:$A$2</formula1></dataValidation>
 <dataValidation type="list" sqref="C1:C8"><formula1>$D1:$E1</formula1></dataValidation>
 <dataValidation type="list" showDropDown="1" sqref="A2"><formula1>"Shown,Hidden"</formula1></dataValidation>
 <dataValidation type="whole" operator="between" sqref="A3"><formula1>1</formula1><formula2>10</formula2></dataValidation>
 <dataValidation type="list" sqref="A4"><formula1>INDIRECT("D1:D3")</formula1></dataValidation>
 <dataValidation type="list" sqref="F1"><formula1>LocationNames</formula1></dataValidation>
</dataValidations>)xml");
    auto book = original.part("xl/workbook.xml");
    const QByteArray name = R"xml(<definedName name="LocationNames">'Склад ''26'!$A$1:$A$2</definedName>)xml";
    if (book.contains("</definedNames>"))
        book.replace("</definedNames>", name + "</definedNames>");
    else {
        const auto close = book.indexOf("</sheets>");
        REQUIRE(close >= 0);
        book.insert(close + 9, "<definedNames>" + name + "</definedNames>");
    }
    writeBytes(file, bytes);
    auto archive = zip_open(QFile::encodeName(file).constData(), 0, nullptr);
    REQUIRE(archive);
    auto replace = [&](const QString &part, const QByteArray &content) {
        auto src = zip_source_buffer(archive, content.constData(), content.size(), 0);
        REQUIRE(src && zip_file_add(archive, part.toUtf8(), src, ZIP_FL_OVERWRITE) >= 0);
    };
    replace(tab, xml);
    replace("xl/workbook.xml", book);
    REQUIRE(zip_close(archive) == 0);
    REQUIRE(win.openFile(file));
    REQUIRE(!cells->sheet.lists.available(1, 0) && !cells->sheet.lists.available(2, 0));
    REQUIRE(!cells->sheet.lists.available(3, 0) && cells->sheet.lists.available(14, 0));
    REQUIRE(cells->sheet.lists.available(Rows - 1, 1));
    REQUIRE(cells->choices(cells->index(0, 5)).at(1).toString() == "South");
    REQUIRE(cells->choices(cells->index(1, 2)).at(0).toInt() == 42);
    auto select = [&](int row, int column, int option, QString expected) {
        grid->setCurrentIndex(cells->index(row, column));
        grid->setFocus();
        grid->viewport()->update();
        QTest::qWait(40);
        auto button = grid->viewport()->findChild<QToolButton *>("validationListButton");
        REQUIRE(button && button->isVisible());
        QTest::mouseClick(button, Qt::LeftButton);
        QTest::qWait(30);
        QListView *popup = nullptr;
        for (auto list : grid->findChildren<QListView *>("cellValidationPopup"))
            if (list->isVisible())
                popup = list;
        REQUIRE(popup);
        const auto index = popup->model()->index(option, 0);
        REQUIRE(index.isValid() && index.data().toString() == expected);
        QTest::mouseClick(popup->viewport(), Qt::LeftButton, Qt::NoModifier, popup->visualRect(index).center());
        QTest::qWait(20);
    };
    select(0, 0, 2, "=1+1");
    REQUIRE(cells->cell(0, 0)["value"].toString() == "=1+1");
    REQUIRE(!cells->cell(0, 0)["formula"].isString());
    select(0, 1, 1, "South");
    REQUIRE(cells->cell(0, 1)["value"].toString() == "South");
    REQUIRE(cells->write(1, 3, Array{Array{77}}));
    select(1, 2, 0, "77");
    REQUIRE(cells->cell(1, 2)["value"].toInt() == 77);
    REQUIRE(win.saveFile(saved));
    REQUIRE(win.openFile(saved));
    REQUIRE(cells->cell(0, 0)["value"].toString() == "=1+1");
    REQUIRE(cells->cell(0, 1)["value"].toString() == "South");
    REQUIRE(cells->cell(1, 2)["value"].toInt() == 77);
    REQUIRE(cells->choices(cells->index(0, 0)).at(1).toString() == "007");
    REQUIRE(cells->choices(cells->index(0, 5)).at(0).toString() == "North");
    REQUIRE(cells->choices(cells->index(1, 2)).at(0).toInt() == 77);
    REQUIRE(win.openFile({}));
    qInfo() << "Validation list popup, literals, relative ranges, cross-sheet names and reopen OK";
}
