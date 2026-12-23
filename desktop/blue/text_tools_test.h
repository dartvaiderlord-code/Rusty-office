#pragma once
class BlueTextToolsTest {
public:
    static void run(Blue &win,const QTemporaryDir &tmp){
        auto e=win.edit;
        auto accept=[&](QString name) {
            QTimer::singleShot(20,&win,[name] {
                auto d=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                REQUIRE(d && d->objectName()==name);
                d->accept();
            });
        };
        e->insertPlainText("Вера  Иванова;7\nАнна;3\nАнна;3");
        e->selectAll();
        win.cleanSpaces();
        REQUIRE(e->toPlainText().startsWith("Вера Иванова"));
        e->selectAll();
        win.reorderParagraphs("unique");
        REQUIRE(e->document()->blockCount()==2);
        win.reorderParagraphs("duplicate");
        REQUIRE(e->document()->blockCount()==4);
        e->undo();
        REQUIRE(e->document()->blockCount()==2);
        e->moveCursor(QTextCursor::Start);
        win.reorderParagraphs("down");
        REQUIRE(e->toPlainText().startsWith("Анна;3"));
        win.reorderParagraphs("up");
        REQUIRE(e->toPlainText().startsWith("Вера"));
        e->selectAll();
        accept("paragraphOrder");
        win.reorderParagraphs("sort");
        REQUIRE(e->toPlainText()=="Анна;3\nВера Иванова;7");
        e->selectAll();
        accept("textTableChoice");
        win.convertTextTable(true);
        auto t=e->textCursor().currentTable();
        REQUIRE(t && t->columns()==2 && t->rows()==2);
        REQUIRE(t->cellAt(1,0).firstCursorPosition().block().text()=="Вера Иванова");
        accept("textTableChoice");
        win.convertTextTable(false);
        REQUIRE(!e->textCursor().currentTable() && e->toPlainText().contains("Анна\t3\nВера Иванова\t7"));
        e->undo();
        REQUIRE(e->document()->rootFrame()->childFrames().size()==1);
        auto out=tmp.filePath("Абзацы.docx");
        REQUIRE(win.saveFile(out) && win.openFile(out));
        REQUIRE(e->document()->rootFrame()->childFrames().size()==1);
        REQUIRE(win.openFile({}));
        qInfo()<<"Paragraph movement, sorting, duplicate removal, table conversion and undo OK";
    }
};
