#pragma once
#include "conversion.h"
#include "reader.h"

namespace Red {
void setup(QApplication &app);
QString handoff(const Options &options, const QByteArray &pdf);
class Window : public QMainWindow {
    Q_OBJECT
public:
    explicit Window();
    void open(QString path, bool startup = false, bool refresh = false);
signals:
    void ready();

protected:
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;

private:
    friend class RedTest;
    Reader *reader = new Reader;
    QLabel *title, *subtitle, *status, *pages, *notice, *hint, *heading, *picture, *matches;
    QTimer feedbackTimer;
    QProgressBar *progress = new QProgressBar;
    QPushButton *choose;
    QLineEdit *search = new QLineEdit;
    QSpinBox *number = new QSpinBox;
    QToolButton *preferences, *width, *whole, *zoom, *sidebar, *save, *external, *fullscreen;
    QStackedWidget *central = new QStackedWidget;
    QWidget *landing, *book, *tools, *searchBox, *footer;
    Options options = Options::load();
    QThreadPool conversionThread;
    Result result;
    QString input;
    int serial = 0;
    bool startupExternal = false;
    void buildHeader(QVBoxLayout *);
    void buildTools(QVBoxLayout *);
    void buildBody(QVBoxLayout *);
    void select();
    void settings();
    void saveAs();
    void showPdf(PdfPtr data);
    void showError(QString message);
    void searchPanel(bool show);
    void fullscreenMode(bool enabled);
    void shortcut(const QKeySequence &key, std::function<void()> fn);
};
} // namespace Red
