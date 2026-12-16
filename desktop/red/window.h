#pragma once
#include "conversion.h"
#include "reader.h"
#include "quickview.h"

namespace Red {
void setup(QApplication &app);
QString handoff(const Options &options, const QByteArray &pdf);
enum class Layout { Standard, Compact, Reading };
struct ViewPrefs {
    int zoom = 100; // 0 fits the width, -1 fits a whole page.
    Layout layout = Layout::Standard;
    QKeySequence key = Qt::Key_F8;
    bool ocr = false;
    static ViewPrefs load();
    void save() const;
    static bool valid(const QKeySequence &key);
};

class Window : public QMainWindow {
    Q_OBJECT
public:
    explicit Window();
    void printFiles(QStringList names = {}, bool choose = false);
    enum class Action { Auto, Quick, Print, Save, Send };
    void open(QString path, bool startup = false, bool refresh = false, Action action = Action::Auto);
signals:
    void ready();

protected:
    bool eventFilter(QObject *, QEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;

private:
    friend class RedTest;
    Reader *reader = new Reader;
    QuickView *quickView = new QuickView;
    QPushButton *retry;
    QLabel *formatNote;
    QWidget *pageTools;
    bool lastQuick = false;
    void changeView();
    void zoomBy(int steps);
    void findText(const QString &text, int direction = 1);
    void focusView();
    void send();
    void updateFormatNote();
    QLabel *title, *subtitle, *status, *pages, *notice, *hint, *heading, *picture, *matches;
    QProgressBar *progress = new QProgressBar;
    QPushButton *choose;
    QLineEdit *search = new QLineEdit;
    QSpinBox *number = new QSpinBox;
    QToolButton *printButton, *preferences, *width, *whole, *zoom, *sidebar, *save, *external, *fullscreen;
    QStackedWidget *central = new QStackedWidget;
    QWidget *landing, *book, *header, *tools, *searchBox, *footer;
    Options options = Options::load();
    ViewPrefs view = ViewPrefs::load();
    Layout layoutMode = Layout::Standard;
    Layout previousMode = Layout::Standard;
    QShortcut *readingShortcut;
    QToolButton *readingButton, *ocrButton, *pull;
    QWidget *panels, *edge;
    QLabel *toast;
    QTimer autoHide, toastTimer;
    bool pinned = false;
    void initDisplay();
    void updateKey();
    void updateOcr();
    bool confirmOpen(bool fast, QWidget *parent = nullptr);
    void applyLayout(Layout mode);
    void toggleReading();
    void floatPanels(bool show, bool pin = false);
    void positionPanels();
    void message(const QString &text, bool success = false);
    QThreadPool conversionThread;
    Result result;
    QString input;
    int serial = 0;
    bool startupExternal = false;
    void buildHeader(QVBoxLayout *);
    void buildTools(QVBoxLayout *);
    void buildSearch(QVBoxLayout *);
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
