#pragma once
#include "engine.h"
#include <QtWidgets>

using Action = std::function<void()>;
QIcon glyph(const QString &name, const QString &color = "#33445b");
QHBoxLayout *row(QWidget *parent = nullptr, int gap = 3);
QVBoxLayout *column(QWidget *parent = nullptr, int gap = 2);
void writeBytes(const QString &path, const QByteArray &data);
void configureApp(QApplication &app, const QString &edition);

class OfficeWindow : public QMainWindow {
    QString edition, extension;
    bool converted = false;
    QLabel *caption = new QLabel;
    QTabBar *tabs = new QTabBar;
    QStackedWidget *ribbon = new QStackedWidget;
    QLineEdit *search = new QLineEdit;
    QMap<QString, QPointer<QToolButton>> commands;
    QMap<QString, QPointer<QAction>> menuCommands;
    QPointer<QWidget> previousFocus;
    bool focusing = false;
    int wheelSteps = 0;
    void finishSearch(QString command = {});
#ifdef OFFICE_TEST
    friend void checkTemplate(OfficeWindow &);
#endif
    QSlider *zoom = new QSlider(Qt::Horizontal);
    QLabel *zoomValue = new QLabel;
    QMenu *recent = new QMenu(this);
    void showShortcuts();
    void populateRecent();
    void showVersions(const QString &source);
    void updateTitle();
    void remember();
    void chooseFile();
    bool mayDiscard();
    void closeEvent(QCloseEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;

protected:
    bool eventFilter(QObject *, QEvent *) override;
    Worker worker;
    QString accent, tint, path;
    bool modified = false;
    QMenu *files = new QMenu(this);
    QVBoxLayout *body;
    QLabel *detail = new QLabel;
    QLabel *state = new QLabel;
    QToolButton *undoButton, *redoButton;
    virtual void loadDocument(const QString &name, bool asTemplate) = 0;
    virtual void templateSnapshot(const std::function<void(Engine &)> &use) { worker.run(use); }
    virtual void storeDocument(const QString &name) = 0;
    virtual void history(bool redo) = 0;
    virtual void scale(int percent) = 0;
    virtual bool commitPending() { return true; }
    virtual bool needsCopy() const { return false; }
    void dirty(bool yes);
    void shortcut(const QKeySequence &key, Action fn);
    QAction *fileAction(QString icon, QString text, QKeySequence key, Action fn);
    QHBoxLayout *tab(QString title);
    QTabBar *ribbonTabs() const { return tabs; }
    QVBoxLayout *group(QHBoxLayout *page, QString title);
    QToolButton *button(QBoxLayout *box, QString icon, QString name, Action fn, bool large = false,
                        bool toggle = false, QString color = {});
    QComboBox *fontPicker(QBoxLayout *line, std::function<void(QString)> apply);
    using Presets = QList<QPair<QString, Obj>>;
    QToolButton *styleMenu(QBoxLayout *line, const Presets &items, std::function<Obj()> read,
                           std::function<void(Obj)> apply);
    QMenu *clipboardGroup(QHBoxLayout *page, Action paste, Action cut, Action copy);
    void previewPages(int total, const std::function<QByteArray(int)> &render, const std::function<QByteArray()> &pdf);
    void viewGroup(QHBoxLayout *page);
    void setZoom(int v) { zoom->setValue(v); }
    int percent() const { return zoom->value(); }
    void message(const QString &text);
    QString destination(const QString &suffix, QString suggested = {});

public:
    explicit OfficeWindow(QString edition);
    bool attempt(const Action &fn);
    bool openFile(QString name, bool asTemplate = false);
    bool saveTemplate(const QString &name);
    bool saveFile(QString name);
    bool save(bool as = false);
    void start(QString file);
};

QSizeF paperSize(const Obj &setup);
Obj pageDialog(QWidget *parent, Obj current, bool spreadsheet);
