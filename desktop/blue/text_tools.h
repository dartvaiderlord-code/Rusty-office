#pragma once

// Text tools operate on a single edit block. Rich text fragments keep character
// formatting and hyperlinks when their containing paragraphs change position.
namespace BlueText {
struct Paragraph {
    QTextBlockFormat block;
    QTextCharFormat character;
    QTextDocumentFragment content;
    QString text;
};
inline void ordinary(QTextBlock block) {
    QTextCursor c(block);
    if (!block.isValid() || c.currentTable() || c.currentList() ||
        block.text().contains(QChar::ObjectReplacementCharacter))
        throw QString("Выберите обычные абзацы без списков, таблиц и встроенных объектов.");
}
inline QString separator(QWidget *parent, bool intoTable, QString text = {}) {
    QStringList names{"Табуляция", "Точка с запятой", "Запятая", "Вертикальная черта"};
    QStringList chars{"\t",";",",","|"};
    int initial = 0;
    for (int i=0;i<chars.size();++i)
        if (text.count(chars[i])>text.count(chars[initial])) initial=i;
    QDialog d(parent);
    d.setObjectName("textTableChoice");
    d.setWindowTitle(intoTable ? "Преобразовать текст в таблицу" : "Преобразовать таблицу в текст");
    auto layout = new QVBoxLayout(&d);
    auto field = new QComboBox;
    field->addItems(names);
    field->setCurrentIndex(initial);
    layout->addWidget(new QLabel("Разделитель столбцов"));
    layout->addWidget(field);
    auto note = new QLabel;
    note->setMinimumWidth(335);
    layout->addWidget(note);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    auto refresh = [&] {
        if (!intoTable) {
            note->setText("Каждая строка таблицы станет отдельным абзацем.");
            return;
        }
        auto lines = text.split(QChar::ParagraphSeparator);
        int width=1;
        for (const auto &s:lines) width=qMax(width,s.count(chars[field->currentIndex()])+1);
        bool ok=width<=63 && qint64(width)*lines.size()<=100000;
        note->setText(ok ? QString("Столбцов  %1      Строк  %2").arg(width).arg(lines.size())
                         : "Допустимо до 63 столбцов и 100 000 ячеек.");
        buttons->button(QDialogButtonBox::Ok)->setEnabled(ok);
    };
    QObject::connect(field,QOverload<int>::of(&QComboBox::currentIndexChanged),&d,refresh);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&d,&QDialog::accept);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&d,&QDialog::reject);
    refresh();
    return d.exec()==QDialog::Accepted ? chars[field->currentIndex()] : QString();
}
}

void Blue::reorderParagraphs(QString op) {
    if (edit->isReadOnly()) return;
    auto c=edit->textCursor();
    auto doc=edit->document();
    if (c.hasComplexSelection() || c.currentTable())
        throw QString("Выберите абзацы основного текста.");
    auto first=doc->findBlock(c.selectionStart());
    auto last=doc->findBlock(qMax(c.selectionStart(),c.selectionEnd()-1));
    if (op=="up") {
        if (!first.previous().isValid()) return;
        first=first.previous();
    }
    if (op=="down") {
        if (!last.next().isValid()) return;
        last=last.next();
    }
    if (op=="sort" && first==last)
        throw QString("Выделите несколько абзацев для сортировки.");
    QVector<BlueText::Paragraph> entries;
    for (auto block=first;block.isValid();block=block.next()) {
        BlueText::ordinary(block);
        if (entries.size()>=10000) throw QString("Выберите до 10 000 абзацев.");
        QTextCursor part(block);
        part.movePosition(QTextCursor::EndOfBlock,QTextCursor::KeepAnchor);
        entries.append(BlueText::Paragraph{block.blockFormat(),block.charFormat(),part.selection(),block.text()});
        if (block==last) break;
    }
    int start=0,end=entries.size()-1;
    if (op=="up") {
        std::rotate(entries.begin(),entries.begin()+1,entries.end());
        --end;
    } else if (op=="down") {
        std::rotate(entries.begin(),entries.end()-1,entries.end());
        ++start;
    } else if (op=="duplicate") {
        start=entries.size();
        auto copy=entries;
        entries+=copy;
        end=entries.size()-1;
    } else if (op=="sort") {
        QDialog dlg(this);
        dlg.setWindowTitle("Сортировка абзацев");
        dlg.setObjectName("paragraphOrder");
        auto layout=new QFormLayout(&dlg);
        auto ordering=new QComboBox, type=new QComboBox;
        ordering->addItems({"По возрастанию","По убыванию"});
        type->addItems({"Текст с учётом чисел","Числа"});
        auto header=new QCheckBox("Оставить первую строку на месте");
        auto match=new QCheckBox("Учитывать регистр");
        layout->addRow("Сортировать как",type);
        layout->addRow("Порядок",ordering);
        layout->addRow(header);
        layout->addRow(match);
        auto buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        layout->addRow(buttons);
        connect(buttons,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);
        connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
        if (dlg.exec()!=QDialog::Accepted) return;
        QCollator collator(QLocale(QLocale::Russian));
        collator.setCaseSensitivity(match->isChecked()?Qt::CaseSensitive:Qt::CaseInsensitive);
        collator.setNumericMode(true);
        auto begin=entries.begin()+int(header->isChecked());
        auto number=[](QString s) {
            bool ok;
            auto n=s.trimmed().remove(' ').replace(',','.').toDouble(&ok);
            if (!ok || !qIsFinite(n)) throw QString("Для сортировки по числам каждый абзац должен содержать одно число.");
            return n;
        };
        if (type->currentIndex()) for (auto i=begin;i!=entries.end();++i) number(i->text);
        std::stable_sort(begin,entries.end(),[&](const auto &a,const auto &b){
            if (type->currentIndex()) return ordering->currentIndex() ? number(a.text)>number(b.text) : number(a.text)<number(b.text);
            const int cmp=collator.compare(a.text.trimmed(),b.text.trimmed());
            return ordering->currentIndex()?cmp>0:cmp<0;
        });
    } else if (op=="unique") {
        QSet<QString> seen;
        QVector<BlueText::Paragraph> kept;
        for (const auto &item:entries) {
            QString key=item.text.trimmed().toCaseFolded();
            if (seen.contains(key)) continue;
            kept.append(item);
            seen.insert(key);
        }
        if (kept.size()==entries.size()) {message("Повторов нет");return;}
        message(QString("Удалено повторных абзацев — %1").arg(entries.size()-kept.size()));
        entries=kept;
        end=entries.size()-1;
    }
    c.setPosition(first.position());
    c.setPosition(last.position()+last.length()-1,QTextCursor::KeepAnchor);
    c.beginEditBlock();
    c.removeSelectedText();
    int from=0,to=0;
    for (int i=0;i<entries.size();i++) {
        const auto &item=entries[i];
        if (i) c.insertBlock(item.block,item.character);
        else {c.setBlockFormat(item.block);c.setBlockCharFormat(item.character);}
        if (i==start) from=c.position();
        if (!item.text.isEmpty()) c.insertFragment(item.content);
        if (i==end) to=c.position();
    }
    c.endEditBlock();
    c.setPosition(from);
    c.setPosition(to,QTextCursor::KeepAnchor);
    edit->setTextCursor(c);
    paper->focusEditor();
    paper->reveal();
}

void Blue::convertTextTable(bool intoTable) {
    if (edit->isReadOnly()) return;
    auto c=edit->textCursor();
    auto t=c.currentTable();
    if (intoTable) {
        if (t || !c.hasSelection() || c.hasComplexSelection())
            throw QString("Выделите текст с разделителями столбцов.");
        const int from=c.selectionStart();
        int to=c.selectionEnd();
        auto text=c.selectedText();
        if (text.endsWith(QChar::ParagraphSeparator)) {text.chop(1);--to;}
        if (text.isEmpty() || text.size()>2000000) throw QString("Выделите от 1 до 2 000 000 символов.");
        for (auto b=edit->document()->findBlock(from);b.isValid()&&b.position()<to;b=b.next())
            BlueText::ordinary(b);
        auto separator=BlueText::separator(this,true,text);
        if (separator.isEmpty()) return;
        QVector<QVector<QTextDocumentFragment>> matrix;
        int offset=from,cols=1;
        for (const auto &line:text.split(QChar::ParagraphSeparator)) {
            QVector<QTextDocumentFragment> row;
            for (const auto &value:line.split(separator)) {
                auto source=c;
                source.setPosition(offset);
                source.setPosition(offset+value.size(),QTextCursor::KeepAnchor);
                row.append(source.selection());
                offset+=value.size()+1;
            }
            cols=qMax(cols,row.size());
            matrix.append(row);
        }
        c.setPosition(from);
        c.setPosition(to,QTextCursor::KeepAnchor);
        c.beginEditBlock();
        c.removeSelectedText();
        auto table=c.insertTable(matrix.size(),cols,tableStyle());
        for (int i=0;i<matrix.size();i++)
            for (int j=0;j<matrix[i].size();j++)
                table->cellAt(i,j).firstCursorPosition().insertFragment(matrix[i][j]);
        blueTable::apply(table,blueTable::preset(0));
        c=table->firstCursorPosition();
        c.endEditBlock();
    } else {
        if (!t) throw QString("Поставьте курсор в таблицу.");
        auto sep=BlueText::separator(this,false);
        if (sep.isEmpty()) return;
        QVector<QVector<QTextDocumentFragment>> rows;
        for (int r=0;r<t->rows();r++) {
            QVector<QTextDocumentFragment> row;
            for (int k=0;k<t->columns();k++) {
                auto cell=t->cellAt(r,k);
                auto a=cell.firstCursorPosition();
                auto b=cell.lastCursorPosition();
                if (cell.rowSpan()!=1 || cell.columnSpan()!=1 || a.block()!=b.block())
                    throw QString("Поддерживаются простые таблицы с одним абзацем в каждой ячейке.");
                a.setPosition(b.position(),QTextCursor::KeepAnchor);
                row.append(a.selection());
            }
            rows.append(row);
        }
        int pos=t->firstPosition()-1;
        c.setPosition(pos);
        c.setPosition(t->lastPosition()+1,QTextCursor::KeepAnchor);
        c.beginEditBlock();
        c.removeSelectedText();
        if (!c.atBlockStart()) c.insertBlock();
        int from=c.position();
        for (int r=0;r<rows.size();++r) {
            if (r) c.insertBlock();
            for (int k=0;k<rows[r].size();++k) {
                if (k) c.insertText(sep,QTextCharFormat());
                c.insertFragment(rows[r][k]);
            }
        }
        int to=c.position();
        if (!c.atBlockEnd()) c.insertBlock();
        c.endEditBlock();
        c.setPosition(from);
        c.setPosition(to,QTextCursor::KeepAnchor);
    }
    edit->setTextCursor(c);
    paper->focusEditor();
    paper->reveal();
}

void Blue::cleanSpaces() {
    auto c=edit->textCursor();
    if (edit->isReadOnly()) return;
    if (!c.hasSelection() || c.hasComplexSelection()) throw QString("Выделите текст для удаления лишних пробелов.");
    auto text=c.selectedText();
    QVector<QPair<int,int>> remove;
    auto matches=QRegularExpression(" {2,}").globalMatch(text);
    while(matches.hasNext()) {
        auto m=matches.next();
        remove.append(qMakePair(c.selectionStart()+m.capturedStart()+1,m.capturedLength()-1));
        if (remove.size()>10000) throw QString("Выберите меньший фрагмент текста.");
    }
    if (remove.isEmpty()) {message("Повторяющихся пробелов нет");return;}
    const int start=c.selectionStart();
    int finish=c.selectionEnd();
    c.beginEditBlock();
    for (auto i=remove.crbegin();i!=remove.crend();++i) {
        c.setPosition(i->first);
        c.setPosition(i->first+i->second,QTextCursor::KeepAnchor);
        c.removeSelectedText();
        finish-=i->second;
    }
    c.endEditBlock();
    c.setPosition(start); c.setPosition(finish,QTextCursor::KeepAnchor);
    edit->setTextCursor(c);
    paper->focusEditor();
}

void Blue::textTools() {
    auto text=tab("Текст");
    auto rows=row();
    group(text,"Абзацы")->addLayout(rows);
    button(rows,"arrow-down-a-z","Сортировка",[this]{reorderParagraphs("sort");},true);
    button(rows,"copy","Дублировать",[this]{reorderParagraphs("duplicate");},true);
    button(rows,"chevron-up","Выше",[this]{reorderParagraphs("up");},true)->setToolTip("Переместить выше (Alt+Shift+↑)");
    button(rows,"chevron-down","Ниже",[this]{reorderParagraphs("down");},true)->setToolTip("Переместить ниже (Alt+Shift+↓)");
    auto clean=row();
    group(text,"Очистка")->addLayout(clean);
    button(clean,"eraser","Лишние пробелы",[this]{cleanSpaces();},true);
    button(clean,"list-collapse","Удалить повторы",[this]{reorderParagraphs("unique");},true);
    auto convert=row();
    group(text,"Преобразование")->addLayout(convert);
    button(convert,"table-2","Текст в таблицу",[this]{convertTextTable(true);},true);
    button(convert,"file-text","Таблица в текст",[this]{convertTextTable(false);},true);
    auto now=row();
    group(text,"Вставка")->addLayout(now);
    auto day=[this]{insertSymbol(QDate::currentDate().toString("dd.MM.yyyy"));};
    auto time=[this]{insertSymbol(QTime::currentTime().toString("HH:mm"));};
    button(now,"calendar-days","Дата",day,true);
    button(now,"history","Время",time,true);
    shortcut(QKeySequence("Alt+Shift+D"),day);
    shortcut(QKeySequence("Alt+Shift+T"),time);
    shortcut(QKeySequence("Alt+Shift+Up"),[this]{reorderParagraphs("up");});
    shortcut(QKeySequence("Alt+Shift+Down"),[this]{reorderParagraphs("down");});
}
