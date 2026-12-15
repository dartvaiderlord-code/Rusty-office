#pragma once
#include <QtGui>

// Never resolve linked images, style sheets or other external resources
// when reading the system clipboard.
class ClipboardDocument : public QTextDocument {
    QVariant loadResource(int, const QUrl &) override { return {}; }

public:
    bool load(const QString &html) {
        if (html.isEmpty() || html.size() > 2 * 1024 * 1024)
            return false;
        // Very large table spans can cause disproportionate allocations
        // inside the HTML importer. Fallback to the clipboard's plain text.
        static const QRegularExpression unsafeSpan(R"((rowspan|colspan)\s*=\s*['"]?\s*[0-9]{3})",
                                                   QRegularExpression::CaseInsensitiveOption);
        if (unsafeSpan.match(html).hasMatch())
            return false;
        setHtml(html);
        return true;
    }
};
