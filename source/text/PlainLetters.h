#pragma once

#include <QString>

/// The text with Latin letters that have lost their dots and accents: ä and é as a and e. As long as before, so that
/// places in one are places in the other. For searching: dots are easily missed by who reads handwriting, and by who types
inline QString plainLetters(QString text)
{
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar letter = text.at(i);
        if (letter.unicode() < 0xC0 || letter.script() != QChar::Script_Latin) {
            continue;
        }
        QString parts = letter.decomposition();
        while (!parts.isEmpty() && parts.at(0).unicode() >= 0xC0 && letter.decompositionTag() == QChar::Canonical) {
            const QString more = parts.at(0).decomposition();  // ǖ is ü with a bar
            if (more.isEmpty()) {
                break;
            }
            parts = more;
        }
        if (letter.decompositionTag() == QChar::Canonical && !parts.isEmpty()) {
            text[i] = parts.at(0);
        }
    }
    return text;
}
