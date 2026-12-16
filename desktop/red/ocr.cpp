#include "theme.h"
#include "reader.h"
#include <QtConcurrent>

namespace Red {
namespace {
// Use the same single render thread and page-size limits as normal viewing.
// Only the selected pixels cross the pipe to the local OCR process.
QByteArray renderSelection(const PdfPtr &pdf, int page, QRectF area) {
    const auto size = pdf->sizes.at(page);
    auto image = pdf->render(page, qMax(1, qRound(size.width() * 300 / 72)));
    if (image.isNull())
        return {};
    const auto pixels = QTransform::fromScale(image.width() / size.width(), image.height() / size.height())
                            .mapRect(area)
                            .toAlignedRect()
                            .intersected(image.rect());
    if (pixels.isEmpty())
        return {};
    auto crop = image.copy(pixels);
    image = {};
    QByteArray data;
    QBuffer buffer(&data);
    if (!buffer.open(QIODevice::WriteOnly) ||
        !crop.convertToFormat(QImage::Format_Grayscale8).save(&buffer, "PNG"))
        return {};
    return data;
}
} // namespace

void Reader::setOcrEnabled(bool enabled) {
    ocr.enabled = enabled;
    if (!enabled && hasOcrArea())
        clearSelection();
    viewport()->setCursor(cursorAt(viewport()->mapFromGlobal(QCursor::pos())));
}

int Reader::ocrPageAt(QPoint point) const {
    if (!ocr.enabled || !pdf)
        return -1;
    point += QPoint(horizontalScrollBar()->value(), verticalScrollBar()->value());
    const int page = pageAt(point.y());
    return page >= 0 && boxes[page].contains(point) ? page : -1;
}

Qt::CursorShape Reader::cursorAt(QPoint point) const {
    if (position(point, true).page >= 0)
        return Qt::IBeamCursor;
    return ocrPageAt(point) >= 0 ? Qt::CrossCursor : Qt::OpenHandCursor;
}

void Reader::resetOcr() {
    ocr.page = -1;
    ocr.drawing = ocr.copyPending = false;
    ocr.area = {};
    if (auto process = ocr.process) {
        ocr.process = nullptr;
        process->disconnect(this);
        if (process->state() != QProcess::NotRunning)
            process->kill();
        process->deleteLater();
    }
    if (ocr.panel) {
        ocr.panel->hide();
        ocr.preview->clear();
    }
}

void Reader::extendOcr(QPoint point) {
    const QPoint offset(horizontalScrollBar()->value(), verticalScrollBar()->value());
    const auto end = QPointF(point + offset - boxes[ocr.page].topLeft()) / scale;
    QRectF area = QRectF(ocr.start, end).normalized();
    if (area.width() * scale < QApplication::startDragDistance()) {
        ocr.area = {};
    } else {
        // A horizontal stroke across one line often has almost no height.
        const double extra = qMax(0., (22. - area.height()) / 2);
        ocr.area = area.adjusted(-2, -extra, 2, extra).intersected(QRectF({}, pdf->sizes.at(ocr.page)));
    }
    viewport()->update();
}

void Reader::buildOcrPanel() {
    ocr.panel = new QFrame(viewport());
    ocr.panel->setObjectName("ocrPanel");
    auto box = new QVBoxLayout(ocr.panel);
    box->setContentsMargins(12, 6, 8, 8);
    box->setSpacing(4);
    auto row = new QHBoxLayout;
    box->addLayout(row);
    ocr.title = new QLabel;
    ocr.title->setObjectName("ocrTitle");
    row->addWidget(ocr.title, 1);
    ocr.copy = new QPushButton("Копировать");
    ocr.copy->setFocusPolicy(Qt::NoFocus);
    ocr.copy->setCursor(Qt::PointingHandCursor);
    ocr.copy->setToolTip("Ctrl+C или правая кнопка мыши");
    row->addWidget(ocr.copy);
    connect(ocr.copy, &QPushButton::clicked, this, &Reader::copyOcr);
    auto dismiss = new QToolButton;
    dismiss->setIcon(icon("x"));
    dismiss->setFocusPolicy(Qt::NoFocus);
    dismiss->setToolTip("Снять выделение (Esc)");
    dismiss->setAccessibleName(dismiss->toolTip());
    row->addWidget(dismiss);
    connect(dismiss, &QToolButton::clicked, this, &Reader::clearSelection);
    ocr.preview = new QPlainTextEdit;
    ocr.preview->setAccessibleName("Распознанный текст");
    ocr.preview->setReadOnly(true);
    ocr.preview->setFocusPolicy(Qt::NoFocus);
    ocr.preview->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ocr.preview, &QWidget::customContextMenuRequested, this, &Reader::copyOcr);
    box->addWidget(ocr.preview);
}

void Reader::positionOcr() {
    if (!ocr.panel || !hasOcrArea() || ocr.drawing)
        return;
    const auto offset =
        boxes[ocr.page].topLeft() - QPoint(horizontalScrollBar()->value(), verticalScrollBar()->value());
    const QRect area(offset + (ocr.area.topLeft() * scale).toPoint(), (ocr.area.size() * scale).toSize());
    const auto visible = area.intersected(viewport()->rect());
    if (visible.isEmpty()) {
        ocr.panel->hide();
        return;
    }
    const int width = qMin(510, viewport()->width() - 12);
    const int height = ocr.panel->sizeHint().height();
    const int x = qBound(6, visible.center().x() - width / 2, qMax(6, viewport()->width() - width - 6));
    int y = visible.bottom() + 8;
    if (y + height > viewport()->height() - 6)
        y = visible.top() - height - 8;
    if (y < 6)
        y = qMax(6, viewport()->height() - height - 6);
    ocr.panel->setGeometry(x, y, width, height);
    ocr.panel->show();
    ocr.panel->raise();
}

void Reader::copyOcr() {
    if (!hasOcrArea() || ocr.drawing)
        return;
    if (ocr.process) {
        ocr.copyPending = true;
        ocr.title->setText("OCR · Скопируем после распознавания…");
        return;
    }
    const auto cursor = ocr.preview->textCursor();
    putText(cursor.hasSelection() ? cursor.selection().toPlainText() : ocr.preview->toPlainText());
}

void Reader::recognize() {
    emit ocrStarted();
    if (!ocr.panel)
        buildOcrPanel();
    ocr.preview->hide();
    ocr.copy->hide();
    ocr.title->setText("OCR · Распознаём текст…");
    positionOcr();

    auto process = new QProcess(this);
    ocr.process = process;
    auto finish = [this, process](QString error) {
        if (ocr.process != process)
            return;
        const QString text = QString::fromUtf8(process->readAllStandardOutput()).trimmed();
        ocr.process = nullptr;
        process->deleteLater();
        if (!error.isEmpty() || text.isEmpty()) {
            clearSelection();
            emit feedback(error.isEmpty() ? "Текст не найден. Выделите строку целиком." : error);
            return;
        }
        ocr.title->setText("OCR · Проверьте текст");
        ocr.preview->setPlainText(text);
        const int lines = qBound(2, text.count('\n') + 1, 5);
        ocr.preview->setFixedHeight(lines * ocr.preview->fontMetrics().lineSpacing() + 14);
        ocr.preview->show();
        ocr.copy->show();
        positionOcr();
        if (ocr.copyPending) {
            ocr.copyPending = false;
            copyOcr();
        }
    };
    connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish("Не удалось запустить Tesseract. Проверьте установку.");
    });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [finish](int code, QProcess::ExitStatus status) {
                finish(code == 0 && status == QProcess::NormalExit
                           ? QString()
                           : QString("Ошибка OCR. Проверьте языковые пакеты Tesseract."));
            });
    auto watcher = new QFutureWatcher<QByteArray>(process);
    connect(watcher, &QFutureWatcher<QByteArray>::finished, this, [this, process, watcher, finish] {
        if (ocr.process != process)
            return;
        const auto data = watcher->result();
        watcher->deleteLater();
        if (data.isEmpty()) {
            finish("Не удалось прочитать выделенную область");
            return;
        }
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("OMP_THREAD_LIMIT", "2");
        process->setProcessEnvironment(env);
        process->start("/usr/bin/tesseract",
                       {"stdin", "stdout", "-l", "rus+eng", "--psm", "6", "--dpi", "300"});
        process->write(data);
        process->closeWriteChannel();
        QTimer::singleShot(15000, process, [this, process, finish] {
            if (ocr.process == process) {
                process->kill();
                finish("OCR занял слишком много времени. Выделите меньшую область.");
            }
        });
    });
    watcher->setFuture(QtConcurrent::run(&renderThread, [doc = pdf, page = ocr.page, area = ocr.area] {
        return renderSelection(doc, page, area);
    }));
}
} // namespace Red
