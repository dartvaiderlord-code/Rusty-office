#pragma once
#include "document.h"
#include <QtWidgets>
#include <algorithm>

// Work with plain text runs only. Their offsets and formatting are recorded
// before writing because the document may join adjacent fragments on edit.
namespace editing {
struct Span {
    int start, end;
    QTextCharFormat style;
};

inline QVector<Span> spans(const QTextCursor &selection) {
    QVector<Span> result;
    if (selection.hasComplexSelection())
        return result;
    const int first = selection.selectionStart(), last = selection.selectionEnd();
    for (auto block = selection.document()->findBlock(first);
         block.isValid() && block.position() < last; block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto part = it.fragment();
            const auto fmt = part.charFormat();
            const int start = qMax(first, part.position());
            const int end = qMin(last, part.position() + part.length());
            if (start < end && fmt.objectType() == QTextFormat::NoObject)
                result.append({start, end, fmt});
        }
    }
    return result;
}

inline QTextCursor target(QTextCursor c) {
    if (!c.hasSelection())
        c.select(QTextCursor::WordUnderCursor);
    if (c.hasComplexSelection() || c.selectedText().trimmed().isEmpty())
        c.clearSelection();
    return c;
}

struct Sample {
    QTextCharFormat font;
    std::optional<QTextBlockFormat> paragraph;
};

inline std::optional<Sample> sample(QTextCursor c) {
    if (c.hasComplexSelection())
        return {};
    auto first = c.document()->findBlock(c.selectionStart());
    auto last = c.document()->findBlock(c.hasSelection() ? c.selectionEnd() - 1 : c.position());
    auto fmt = c.charFormat();
    if (c.hasSelection()) {
        auto parts = spans(c);
        if (parts.isEmpty())
            return {};
        fmt = parts.first().style;
    }
    if (fmt.objectType() != QTextFormat::NoObject)
        return {};
    // Copy only supported visible properties. Never copy a hyperlink,
    // revision, list identity or comment into another paragraph.
    Sample copy{character(fontInfo(fmt)), {}};
    if (c.hasSelection() && c.selectionStart() == first.position() &&
        c.selectionEnd() >= last.position() + last.length() - 1 &&
        !c.currentTable() && !first.textList()) {
        const auto src = first.blockFormat();
        QTextBlockFormat dest;
        dest.setAlignment(src.alignment());
        dest.setLeftMargin(src.leftMargin());
        dest.setRightMargin(src.rightMargin());
        dest.setTopMargin(src.topMargin());
        dest.setBottomMargin(src.bottomMargin());
        dest.setTextIndent(src.textIndent());
        dest.setLineHeight(src.lineHeight(), src.lineHeightType());
        copy.paragraph = dest;
    }
    return copy;
}

inline bool applySample(QTextCursor c, const Sample &sample) {
    const auto parts = spans(c);
    if (parts.isEmpty())
        return false;
    auto tool = c;
    tool.beginEditBlock();
    for (const auto &part : parts) {
        auto fmt = sample.font;
        for (int property : {int(QTextFormat::IsAnchor), int(QTextFormat::AnchorHref),
                             int(QTextFormat::AnchorName), int(paragraph::LinkId),
                             int(paragraph::Comment)}) {
            if (part.style.hasProperty(property))
                fmt.setProperty(property, part.style.property(property));
        }
        tool.setPosition(part.start);
        tool.setPosition(part.end, QTextCursor::KeepAnchor);
        tool.setCharFormat(fmt);
    }
    if (sample.paragraph) {
        for (auto block = c.document()->findBlock(c.selectionStart());
             block.isValid() && block.position() < c.selectionEnd(); block = block.next()) {
            QTextCursor at(block);
            if (!at.currentTable() && !block.textList())
                at.mergeBlockFormat(*sample.paragraph);
        }
    }
    tool.endEditBlock();
    return true;
}

enum class LetterCase { Lower, Upper, Title, Cycle };

inline QString titleCase(QString text, bool &start) {
    QString out;
    out.reserve(text.size());
    const auto points = text.toUcs4();
    for (uint ch : points) {
        if (QChar::isLetter(ch)) {
            ch = start ? QChar::toTitleCase(ch) : QChar::toLower(ch);
            start = false;
        } else if (!QChar::isMark(ch)) {
            start = !QChar::isNumber(ch);
        }
        out.append(QString::fromUcs4(&ch, 1));
    }
    return out;
}

inline QTextCursor changeCase(QTextCursor c, LetterCase mode) {
    const auto parts = spans(c);
    const int start = c.selectionStart();
    int end = c.selectionEnd();
    if (mode == LetterCase::Cycle) {
        const auto text = c.selectedText();
        bool initial = true;
        mode = text == text.toUpper() ? LetterCase::Lower
               : text == titleCase(text, initial) ? LetterCase::Upper : LetterCase::Title;
    }
    struct Change {
        Span span;
        QString text;
    };
    QVector<Change> changes;
    int previous = -1;
    bool initial = true;
    auto tool = c;
    for (const auto &part : parts) {
        if (part.start != previous)
            initial = true;
        previous = part.end;
        tool.setPosition(part.start);
        tool.setPosition(part.end, QTextCursor::KeepAnchor);
        const auto text = tool.selectedText();
        const auto value = mode == LetterCase::Upper ? text.toUpper()
                         : mode == LetterCase::Lower ? text.toLower() : titleCase(text, initial);
        if (value != text) {
            changes.append({part, value});
            end += value.size() - text.size();
        }
    }
    // Backwards so expanding case mappings (e.g. ß to SS) cannot shift
    // pending spans. Keep original formatting and paragraph boundaries.
    tool.beginEditBlock();
    for (auto it = changes.crbegin(); it != changes.crend(); ++it) {
        tool.setPosition(it->span.start);
        tool.setPosition(it->span.end, QTextCursor::KeepAnchor);
        tool.insertText(it->text, it->span.style);
    }
    tool.endEditBlock();
    c.setPosition(start);
    c.setPosition(end, QTextCursor::KeepAnchor);
    return c;
}

inline void changeSize(QTextEdit *edit, int delta) {
    auto c = edit->textCursor();
    if (edit->isReadOnly() || c.hasComplexSelection())
        return;
    auto size = [delta](QTextCharFormat fmt) {
        QTextCharFormat next;
        next.setFontPointSize(qBound(1., fontInfo(fmt)["points"].toDouble() + delta, 500.));
        return next;
    };
    if (!c.hasSelection()) {
        edit->mergeCurrentCharFormat(size(edit->currentCharFormat()));
        return;
    }
    const auto parts = spans(c);
    c.beginEditBlock();
    for (const auto &part : parts) {
        c.setPosition(part.start);
        c.setPosition(part.end, QTextCursor::KeepAnchor);
        c.mergeCharFormat(size(part.style));
    }
    c.endEditBlock();
}

inline void indent(QTextEdit *edit, int direction) {
    auto c = edit->textCursor();
    if (edit->isReadOnly() || c.hasComplexSelection())
        return;
    const auto frame = c.document()->rootFrame()->frameFormat();
    const double width = edit->viewport()->width() - frame.leftMargin() - frame.rightMargin();
    const int end = c.hasSelection() ? c.selectionEnd() - 1 : c.position();
    c.beginEditBlock();
    for (auto block = c.document()->findBlock(c.selectionStart());
         block.isValid() && block.position() <= end; block = block.next()) {
        QTextCursor at(block);
        if (at.currentTable() || block.textList())
            continue;
        const auto old = block.blockFormat();
        const auto margin = old.leftMargin();
        const double left = qMax(0., -old.textIndent());
        const double right = width - old.rightMargin() - qMax(0., old.textIndent()) - 38.;
        if (left > right)
            continue;
        const auto next = qBound(left, margin + 48. * direction, right);
        if ((next - margin) * direction > 0) {
            QTextBlockFormat fmt;
            fmt.setLeftMargin(next);
            at.mergeBlockFormat(fmt);
        }
    }
    c.endEditBlock();
}
} // namespace editing
