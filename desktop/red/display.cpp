#include "theme.h"
#include "window.h"

namespace Red {
ViewPrefs ViewPrefs::load() {
    QSettings settings;
    ViewPrefs value;
    int zoom = settings.value("view/zoom", 100).toInt();
    if (zoom == 0 || zoom == -1 || (zoom >= 15 && zoom <= 400))
        value.zoom = zoom;
    value.layout = Layout(qBound(0, settings.value("view/layout", 0).toInt(), 2));
    value.ocr = settings.value("view/ocr", false).toBool();
    auto key =
        QKeySequence::fromString(settings.value("view/readingKey").toString(), QKeySequence::PortableText);
    if (valid(key))
        value.key = key;
    return value;
}
void ViewPrefs::save() const {
    QSettings settings;
    settings.setValue("view/zoom", zoom);
    settings.setValue("view/ocr", ocr);
    settings.setValue("view/layout", int(layout));
    settings.setValue("view/readingKey", key.toString(QKeySequence::PortableText));
}
bool ViewPrefs::valid(const QKeySequence &key) {
    if (key.count() != 1)
        return false;
    const int code = key[0] & ~int(Qt::KeyboardModifierMask);
    if (!code || code == Qt::Key_unknown || code == Qt::Key_Escape || code == Qt::Key_Tab ||
        code == Qt::Key_Backtab || code == Qt::Key_Return || code == Qt::Key_Enter ||
        (code >= Qt::Key_Shift && code <= Qt::Key_ScrollLock))
        return false;
    if (code == key[0] && (code == Qt::Key_Space || (code >= Qt::Key_Home && code <= Qt::Key_PageDown)))
        return false;
    for (const auto reserved :
         {"Ctrl+P", "Ctrl+Shift+P", "Ctrl+O", "Ctrl+W", "Ctrl+F", "Ctrl+S", "Ctrl+C", "Ctrl+Insert", "Ctrl+A",
          "Ctrl+G", "Ctrl+,", "Ctrl+0", "Ctrl++", "Ctrl+=", "Ctrl+-", "F5", "F6", "F11", "Alt+F4"})
        if (key == QKeySequence(reserved))
            return false;
    return true;
}

void Window::initDisplay() {
    auto root = centralWidget();
    toast = new QLabel(root);
    toast->setObjectName("toast");
    toast->setTextFormat(Qt::PlainText);
    toast->setAttribute(Qt::WA_TransparentForMouseEvents);
    toast->hide();
    connect(reader, &Reader::ocrStarted, toast, &QWidget::hide);
    toastTimer.setSingleShot(true);
    connect(&toastTimer, &QTimer::timeout, toast, &QWidget::hide);
    edge = new QWidget(root);
    edge->hide();
    pull = new QToolButton(root);
    pull->setObjectName("pull");
    pull->setCursor(Qt::PointingHandCursor);
    pull->setFocusPolicy(Qt::NoFocus);
    pull->setFixedSize(56, 24);
    pull->setIconSize(QSize(22, 22));
    pull->hide();
    autoHide.setSingleShot(true);
    connect(&autoHide, &QTimer::timeout, this, [this] {
        if (layoutMode != Layout::Compact || pinned)
            return;
        // Showing an overlay underneath the pointer doesn't always generate
        // matching enter/leave events on X11. Check the actual cursor position.
        const auto pos = centralWidget()->mapFromGlobal(QCursor::pos());
        if (panels->geometry().contains(pos) || pull->geometry().contains(pos) || number->hasFocus() ||
            QApplication::activePopupWidget())
            autoHide.start(250);
        else
            floatPanels(false);
    });
    connect(pull, &QToolButton::clicked, this, [this] { floatPanels(!panels->isVisible(), true); });
    for (auto widget : {root, panels, edge, static_cast<QWidget *>(pull)})
        widget->installEventFilter(this);
    connect(reader, &Reader::toggleReading, this, &Window::toggleReading);
    connect(reader, &Reader::preferences, this, &Window::settings);
    readingShortcut = new QShortcut(view.key, this);
    readingShortcut->setAutoRepeat(false);
    readingShortcut->setEnabled(false);
    connect(readingShortcut, &QShortcut::activated, this, &Window::toggleReading);
    updateKey();
}

void Window::updateKey() {
    readingShortcut->setKey(view.key);
    const auto title = "Режим чтения (" + view.key.toString(QKeySequence::NativeText) + ")";
    readingButton->setToolTip(title);
    readingButton->setAccessibleName(title);
}

void Window::message(const QString &text, bool success) {
    toast->setProperty("success", success);
    toast->style()->unpolish(toast);
    toast->style()->polish(toast);
    toast->setTextFormat(success ? Qt::RichText : Qt::PlainText);
    toast->setText(success ? QStringLiteral("<img src=':/red/icons/check.svg' width='17' height='17' "
                                            "style='vertical-align:middle'> &nbsp;") +
                                 text.toHtmlEscaped()
                           : text);
    toast->adjustSize();
    toast->show();
    positionPanels();
    toastTimer.start(success ? 1600 : 2400);
}

void Window::applyLayout(Layout mode) {
    const bool document = central->currentWidget() == book;
    layoutMode = document ? mode : Layout::Standard;
    const bool compact = layoutMode == Layout::Compact;
    const bool standard = layoutMode == Layout::Standard;
    const int topPadding = compact ? 9 : 5;
    const int toolPadding = compact ? 5 : 2;
    header->layout()->setContentsMargins(15, topPadding, 15, topPadding);
    tools->layout()->setContentsMargins(15, toolPadding, 15, toolPadding);
    autoHide.stop();
    toast->hide();
    readingShortcut->setEnabled(document);
    tools->setVisible(document);
    footer->setVisible(document && standard);
    sidebar->setChecked(QSettings().value(compact ? "compactSidebar" : "sidebar", !compact).toBool());
    reader->navigation->setVisible(document && !result.preview && layoutMode != Layout::Reading &&
                                   sidebar->isChecked());
    auto box = static_cast<QVBoxLayout *>(centralWidget()->layout());
    if (compact) {
        box->removeWidget(panels);
        floatPanels(false);
    } else {
        pull->hide();
        edge->hide();
        if (box->indexOf(panels) < 0)
            box->insertWidget(0, panels);
        panels->setVisible(standard);
    }
    if (document)
        focusView();
    box->activate();
}

void Window::toggleReading() {
    if (central->currentWidget() != book)
        return;
    if (layoutMode == Layout::Reading) {
        applyLayout(previousMode);
        return;
    }
    previousMode = layoutMode;
    if (searchBox->isVisible())
        searchPanel(false);
    applyLayout(Layout::Reading);
    message("Режим чтения    ·    Выход — " + view.key.toString(QKeySequence::NativeText) + " или Esc");
}

// A floating panel doesn't take space from the page or change fit-to-page zoom.
void Window::floatPanels(bool show, bool pin) {
    if (layoutMode != Layout::Compact)
        return;
    autoHide.stop();
    pinned = show && pin;
    panels->setVisible(show);
    edge->setVisible(!show);
    pull->setIcon(icon(show ? "chevron-up" : "chevron-down"));
    pull->setToolTip(show ? "Скрыть панель" : "Показать и закрепить панель");
    pull->setAccessibleName(pull->toolTip());
    pull->show();
    positionPanels();
    if (show && !pin)
        autoHide.start(500);
    if (!show && number->hasFocus())
        focusView();
}

void Window::positionPanels() {
    auto root = centralWidget();
    if (layoutMode == Layout::Compact) {
        const int y = searchBox->isHidden() ? 0 : searchBox->sizeHint().height();
        edge->setGeometry(0, y, root->width(), 6);
        edge->raise();
        panels->setGeometry(0, y, root->width(), panels->sizeHint().height());
        panels->raise();
        pull->move(qMax(0, root->width() - pull->width() - 26),
                   y + (panels->isHidden() ? 0 : panels->height()));
        pull->raise();
    }
    toast->move((root->width() - toast->width()) / 2, root->height() - toast->height() - 54);
    toast->raise();
}

bool Window::eventFilter(QObject *obj, QEvent *event) {
    if (obj == centralWidget() && event->type() == QEvent::Resize)
        positionPanels();
    if (layoutMode == Layout::Compact) {
        if (obj == edge && event->type() == QEvent::Enter && !QApplication::mouseButtons())
            floatPanels(true);
        if ((obj == panels || obj == pull) && event->type() == QEvent::Leave && !pinned &&
            panels->isVisible())
            autoHide.start(350);
    }
    return QMainWindow::eventFilter(obj, event);
}
} // namespace Red
