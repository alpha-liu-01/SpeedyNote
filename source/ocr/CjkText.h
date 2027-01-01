#pragma once

#include <QChar>

/// Writing without spaces between words: Chinese, Japanese, and what belongs to them
inline bool isCjkLikeChar(QChar ch)
{
    const ushort u = ch.unicode();
    return (u >= 0x2E80 && u <= 0x9FFF)  // radicals, punctuation, kana, ideographs
        || (u >= 0xF900 && u <= 0xFAFF)  // compatibility ideographs
        || (u >= 0xFE30 && u <= 0xFE4F)  // compatibility forms
        || (u >= 0xFF00 && u <= 0xFFEF)  // fullwidth forms, halfwidth katakana
        || ch.isSurrogate();             // rare ideographs (and emoji)
}
