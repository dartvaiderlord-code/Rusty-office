#include "document.h"

// A change of font may split one Word comment into many Qt fragments.
// Adjacent fragments with the same id still describe one comment range.
WordComments wordComments(const QTextBlock &block) {
    WordComments result;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        auto piece = it.fragment();
        auto note = piece.charFormat().property(paragraph::Comment).toJsonObject();
        int id = note.value("id").toInt(-1);
        if (id < 0)
            continue;
        int offset = piece.position() - block.position();
        auto &entry = result[id];
        if (entry.isEmpty()) {
            entry = note;
            entry["start"] = offset;
        } else if (entry.value("end").toInt() != offset || entry.value("text") != note.value("text"))
            entry["disjoint"] = true;
        entry["end"] = offset + piece.length();
    }
    return result;
}

bool patchComments(const WordComments &before, const WordComments &after, int paragraph,
                   const QString &oldText, const QString &text, Array &edits) {
    if (before == after)
        return true;
    if (paragraph < 0 || text.contains(QChar::ObjectReplacementCharacter) ||
        text.contains(QChar::LineSeparator))
        return false;
    auto all = before;
    for (auto it = after.cbegin(); it != after.cend(); ++it)
        all.insert(it.key(), it.value());
    for (auto it = all.cbegin(); it != all.cend(); ++it) {
        const auto old = before.value(it.key());
        const auto now = after.value(it.key());
        if (it.value().value("disjoint").toBool())
            return false;
        int start = it.value().value("start").toInt();
        int end = it.value().value("end").toInt();
        if (now.isEmpty() && oldText != text) {
            // Deleting an annotation after typing elsewhere is safe only
            // when its original position can still be established.
            if (oldText.left(end) != text.left(end)) {
                if (!text.endsWith(oldText.mid(start)))
                    return false;
                const int shift = text.size() - oldText.size();
                start += shift;
                end += shift;
            }
        }
        if (start < 0 || end <= start || end > text.size())
            return false;
        if (!old.isEmpty() && !now.isEmpty()) {
            // Text edits retain original range markers. Do not silently
            // move an annotation if the actual text hasn't changed.
            if (oldText == text && (old["start"] != start || old["end"] != end))
                return false;
            if (old["text"] == now["text"])
                continue;
        }
        Obj patch{{"op", "patch_comment"}, {"paragraph", paragraph}, {"from", text},
                  {"start", text.left(start).toUcs4().size()}, {"end", text.left(end).toUcs4().size()},
                  {"id", it.key()}, {"text", now.isEmpty() ? QJsonValue(QJsonValue::Null) : now["text"]}};
        if (!old.isEmpty())
            patch["expected_text"] = old["text"];
        else
            patch["author"] = now["author"];
        edits.append(patch);
    }
    return true;
}
