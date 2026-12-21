#include "document.h"

// Validate addresses without resolving any network or file resource. Parsing
// in strict mode also rejects incomplete %-escapes instead of repairing them.
QString wordLinkUrl(const QString &input) {
    static const QRegularExpression unsafe(R"([\s\\\x00-\x1f\x7f]|%(?:[01][0-9a-f]|7f|5c))",
                                           QRegularExpression::CaseInsensitiveOption);
    if (input.isEmpty() || input.size() > 4096 || unsafe.match(input).hasMatch())
        return {};
    QUrl address(input, QUrl::StrictMode);
    if (!address.isValid() || !address.userInfo().isEmpty())
        return {};
    if (address.scheme() == "https" || address.scheme() == "http") {
        if (address.host().isEmpty() || address.authority().contains('@'))
            return {};
    } else if (address.scheme() == "mailto") {
        const auto recipient = address.path();
        if (!address.authority().isEmpty() || address.hasFragment() || recipient.count('@') != 1 ||
            recipient.startsWith('@') || recipient.endsWith('@') || recipient.contains('/') ||
            unsafe.match(recipient).hasMatch())
            return {};
    } else
        return {};
    const auto encoded = address.toEncoded(QUrl::FullyEncoded);
    return encoded.size() > 4096 ? QString() : QString::fromLatin1(encoded);
}

WordLinks wordLinks(const QTextBlock &block) {
    WordLinks found;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const auto piece = it.fragment();
        const auto fmt = piece.charFormat();
        if (!fmt.isAnchor() || fmt.anchorHref().isEmpty())
            continue;
        const int start = piece.position() - block.position();
        const auto id = fmt.stringProperty(paragraph::LinkId);
        if (!found.isEmpty() && found.last().end == start && found.last().id == id &&
            found.last().url == fmt.anchorHref())
            found.last().end += piece.length();
        else
            found.insert(start, WordLink{start, start + piece.length(), fmt.anchorHref(), id});
    }
    return found;
}

bool patchLinks(const WordLinks &before, const WordLinks &after, int paragraph,
                const QString &text, Array &edits) {
    if (before.isEmpty() && after.isEmpty())
        return true;
    // Keep distinct adjacent hyperlinks even if their targets coincide.
    auto all = before;
    for (auto it = after.cbegin(); it != after.cend(); ++it)
        all.insert(it.key(), it.value());
    int last = 0, offset = 0;
    for (const auto &link : all) {
        const auto old = before.value(link.start);
        const auto now = after.value(link.start);
        if ((old.end && now.end && old.end != now.end) || link.start < last || link.end > text.size())
            return false;
        int start = offset + text.mid(last, link.start - last).toUcs4().size();
        offset = start + text.mid(link.start, link.end - link.start).toUcs4().size();
        last = link.end;
        if (old.url == now.url)
            continue;
        if (paragraph < 0 || text.contains(QChar::ObjectReplacementCharacter) ||
            text.contains(QChar::LineSeparator))
            return false;
        Obj patch{{"op", "patch_link"}, {"paragraph", paragraph}, {"from", text},
                  {"start", start}, {"end", offset}};
        if (!old.url.isEmpty())
            patch["expected_url"] = old.url;
        if (now.url.isEmpty())
            patch["url"] = QJsonValue(QJsonValue::Null);
        else {
            const auto target = wordLinkUrl(now.url);
            if (target.isEmpty())
                return false;
            patch["url"] = target;
        }
        edits.append(patch);
    }
    return true;
}
