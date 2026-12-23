#pragma once
#include "document.h"
#include <QtWidgets>

namespace paragraph {
inline Obj line(const QTextBlockFormat &fmt) {
    switch (fmt.lineHeightType()) {
    case QTextBlockFormat::FixedHeight: return {{"exact_pt", fmt.lineHeight() * .75}};
    case QTextBlockFormat::MinimumHeight: return {{"minimum_pt", fmt.lineHeight() * .75}};
    case QTextBlockFormat::ProportionalHeight: return {{"multiple", fmt.lineHeight() / 100.}};
    default: return {{"multiple", 1.}};
    }
}

inline Array tabs(const QTextBlockFormat &fmt) {
    Array result;
    for (const auto &tab : fmt.tabPositions()) {
        auto kind = tab.type == QTextOption::RightTab ? "right" :
                    tab.type == QTextOption::CenterTab ? "center" :
                    tab.type == QTextOption::DelimiterTab ? "decimal" : "left";
        result.append(Obj{{"position_pt", tab.position * .75}, {"align",kind}});
    }
    return result;
}

inline Obj patch(int index, const Obj &layout) {
    return {{"op","patch_paragraph_layout"},{"paragraph",index},{"layout",layout}};
}

class LineEditor {
    QComboBox *mode = new QComboBox;
    QDoubleSpinBox *value = new QDoubleSpinBox;
    int initialMode;
    double initialValue;
public:
    LineEditor(QFormLayout *form, const QTextBlockFormat &fmt) {
        mode->addItems({"Множитель", "Точно", "Не менее"});
        auto row = new QHBoxLayout;
        row->addWidget(mode);
        row->addWidget(value);
        form->addRow("Между строками", row);
        auto settings = [this](int type) {
            value->setRange(type ? .05 : .1, type ? 1584. : 100.);
            value->setSingleStep(type ? 1. : .05);
            value->setSuffix(type ? " пт" : "");
            value->setValue(type ? 14. : 1.);
        };
        QObject::connect(mode, qOverload<int>(&QComboBox::currentIndexChanged), value, settings);
        settings(0);
        mode->setCurrentIndex(fmt.lineHeightType()==QTextBlockFormat::FixedHeight ? 1 :
                              fmt.lineHeightType()==QTextBlockFormat::MinimumHeight ? 2 : 0);
        auto spacing = line(fmt);
        value->setValue(spacing.begin().value().toDouble());
        initialMode = mode->currentIndex();
        initialValue = value->value();
    }
    void apply(QTextBlockFormat &fmt) const {
        int type = mode->currentIndex();
        if (type == initialMode && value->value() == initialValue)
            return;
        fmt.setLineHeight(type ? value->value() / .75 : value->value() * 100.,
                          type == 1 ? QTextBlockFormat::FixedHeight :
                          type == 2 ? QTextBlockFormat::MinimumHeight : QTextBlockFormat::ProportionalHeight);
    }
};

// Work on a private sorted copy so Cancel has no effect on the selection.
inline void editTabs(QWidget *parent, QTextCursor cursor) {
    if (cursor.currentTable() || cursor.hasComplexSelection()) {
        QMessageBox::information(parent,"Табуляция","Настройка позиций доступна для абзацев вне таблиц.");
        return;
    }
    QDialog dlg(parent);
    dlg.setWindowTitle("Табуляция");
    dlg.setMinimumWidth(405);
    auto box = new QVBoxLayout(&dlg);
    auto row = new QHBoxLayout;
    auto position = new QDoubleSpinBox;
    position->setRange(.01, 55.88);
    position->setSingleStep(.25);
    position->setSuffix(" см");
    position->setValue(1.25);
    auto align = new QComboBox;
    align->addItems({"По левому краю","По правому краю","По центру","По разделителю"});
    auto set = new QPushButton("Задать");
    set->setDefault(true);
    row->addWidget(position);
    row->addWidget(align,1);
    row->addWidget(set);
    box->addLayout(row);
    auto list = new QListWidget;
    box->addWidget(list);
    auto tools = new QHBoxLayout;
    auto remove = new QPushButton("Удалить");
    auto clear = new QPushButton("Удалить все");
    tools->addWidget(remove);
    tools->addWidget(clear);
    box->addLayout(tools);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    box->addWidget(buttons);
    QMap<int,QTextOption::Tab> stops;
    for (const auto &tab : cursor.blockFormat().tabPositions())
        stops[qRound(tab.position*15.)]=tab;
    auto refresh = [&] {
        list->clear();
        for (auto tab : stops)
            list->addItem(QLocale().toString(tab.position*2.54/96.,'f',2)+" см    "+align->itemText(tab.type));
        set->setEnabled(stops.size()<128);
        remove->setEnabled(false);
        clear->setEnabled(!stops.isEmpty());
    };
    QObject::connect(list,&QListWidget::currentRowChanged,&dlg,[&](int i) {
        remove->setEnabled(i>=0);
        if (i<0) return;
        auto tab=stops.values().at(i);
        position->setValue(tab.position*2.54/96.);
        align->setCurrentIndex(tab.type);
    });
    QObject::connect(set,&QPushButton::clicked,&dlg,[&] {
        auto key=qRound(position->value()*1440./2.54);
        QTextOption::Tab tab;
        tab.position=key/15.;
        tab.type=QTextOption::TabType(align->currentIndex());
        if (tab.type==QTextOption::DelimiterTab)
            tab.delimiter=cursor.block().text().contains(',') ? ',' : '.';
        stops.insert(key,tab);
        refresh();
        list->setCurrentRow(stops.keys().indexOf(key));
    });
    QObject::connect(remove,&QPushButton::clicked,&dlg,[&] {
        if (list->currentRow()>=0) stops.remove(stops.keys().at(list->currentRow()));
        refresh();
    });
    QObject::connect(clear,&QPushButton::clicked,&dlg,[&] { stops.clear(); refresh(); });
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    refresh();
    if (dlg.exec()==QDialog::Accepted) {
        QTextBlockFormat fmt;
        fmt.setTabPositions(stops.values());
        cursor.mergeBlockFormat(fmt);
    }
}
} // namespace paragraph
