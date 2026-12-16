#pragma once
#include "conversion.h"
#include <QImage>
#include <atomic>

namespace Red {
struct PrintFile {
    QString path, rendered, error, range;
    int count = 0;
    bool djvu = false;
    qint64 size = 0, modified = 0;
    std::shared_ptr<QTemporaryDir> temporary;
};
struct PrintOptions {
    QString printer, output;
    QString paper = "A4";
    int copies = 1, sides = 0, orientation = 0;
    bool mono = false, originalSize = false;
};
struct PrintResult {
    int job = 0, pages = 0;
    QString error;
};
struct PrintProgress {
    enum Phase { Working, Cancelled, Sending };
    std::atomic<int> phase{Working}, done{0};
    void stop() {
        int work = Working;
        phase.compare_exchange_strong(work, Cancelled);
    }
};
using ProgressPtr = std::shared_ptr<PrintProgress>;
QStringList printers(QString &defaultPrinter);
QVector<int> printPages(const QString &spec, int count);
PrintFile preparePrint(const QString &path, Options options, const QByteArray &current = {});
QImage printPreview(const PrintFile &file, int index, const PrintOptions &settings, QString &error);
PrintResult printQueue(const QVector<PrintFile> &queue, const PrintOptions &settings,
                       const ProgressPtr &progress);
} // namespace Red
