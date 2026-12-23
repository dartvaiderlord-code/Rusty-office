#pragma once
#include "formula_assist.h"

namespace Functions {
class Dialog : public QDialog {
    QLineEdit *query = new QLineEdit;
    QComboBox *categories = new QComboBox;
    QListWidget *list = new QListWidget;
    QLabel *signature = new QLabel, *description = new QLabel, *hint = new QLabel;
    QScrollArea *scroll = new QScrollArea;
    QFormLayout *fields = nullptr;
    QVector<QLineEdit *> editors;
    QLineEdit *preview = new QLineEdit;
    QPushButton *insert = new QPushButton;
    QPushButton *extra = new QPushButton("Добавить аргумент");
    const Spec *current = nullptr, *original = nullptr;
    QStringList originalArgs;
    QHash<QString, QStringList> drafts;
    QString before, after;
    int position = 0;
    bool templateMode = false;
    QStringList values() const;
    void search();
    void select();
    void appendField(const QString &value = {});
    void validate();
    bool eventFilter(QObject *watched, QEvent *event) override;
public:
    Dialog(QWidget *parent, QString text, int caret, int selected, int length, bool editing);
    QString draft() const { return preview->text(); }
    int cursor() const { return position; }
};
}
