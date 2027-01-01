#include "InkWords.h"

#include "CjkText.h"
#include "InkText.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace InkWords {

QStringList split(const QString& text)
{
    QStringList words;
    bool space = false;
    const auto begin = [&](const QString& word) {
        if (space && !words.isEmpty() && !InkText::isApart(words.last(), word)) {
            words.last() += QLatin1Char(' ');
        }
        words.append(word);
        space = false;
    };
    QString word;
    const auto finish = [&] {
        if (!word.isEmpty()) {
            begin(word);
            word.clear();
        }
    };
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text[i];
        if (ch.isSpace()) {
            finish();
            space = true;
        } else if (isCjkLikeChar(ch)) {
            finish();
            const bool pair = ch.isHighSurrogate() && i + 1 < text.size();
            begin(text.mid(i, pair ? 2 : 1));
            i += pair;
        } else {
            word += ch;
        }
    }
    finish();
    return words;
}

QVector<Span> guess(const QStringList& words, const QVector<Span>& strokes, const Span& whole)
{
    QVector<double> ends;  // of each word, and the beginning of the next
    double sum = 0;
    for (qsizetype i = 0; i < words.size(); ++i) {
        for (const QChar ch : words[i]) {
            sum += isCjkLikeChar(ch) ? 2 : 1;
        }
        const bool apart = i + 1 < words.size() && InkText::isApart(words[i], words[i + 1]);
        ends.append(sum + (apart ? 0.5 : 0));
        sum += apart ? 1 : 0;
    }
    const double scale = sum > 0 ? (whole.second - whole.first) / sum : 0;
    for (double& end : ends) {
        end = whole.first + end * scale;
    }

    // Where there is no ink
    QVector<Span> sorted = strokes;
    std::sort(sorted.begin(), sorted.end());
    QVector<Span> gaps;
    double reach = sorted.isEmpty() ? 0 : sorted.first().second;
    for (const Span& stroke : std::as_const(sorted)) {
        if (stroke.first > reach) {
            gaps.append({reach, stroke.first});
        }
        reach = std::max(reach, stroke.second);
    }
    QVector<Span> places;
    double from = whole.first;
    for (qsizetype i = 0; i < words.size(); ++i) {
        double to = whole.second;
        if (i + 1 < words.size()) {
            to = std::max(ends[i], from);
            const double slack = std::min(to - from, ends[i + 1] - to) * 0.6;
            double best = 0;
            const Span* gap = nullptr;
            for (const Span& g : std::as_const(gaps)) {
                const double away = std::max({0.0, g.first - to, to - g.second});
                const double good = (g.second - g.first) - away * 0.4;
                if (g.first >= from && away <= slack && (!gap || good > best)) {
                    best = good;
                    gap = &g;
                }
            }
            if (gap) {
                places.append({from, gap->first});
                from = gap->second;
                continue;
            }
        }
        places.append({from, std::max(from, to)});
        from = std::max(from, to);
    }
    return places;
}

QVector<int> assign(const QVector<Span>& strokes, const QVector<Span>& words)
{
    QVector<int> wordOf;
    wordOf.reserve(strokes.size());
    for (const Span& stroke : strokes) {
        const double middle = (stroke.first + stroke.second) / 2;
        int best = 0;
        double away = std::numeric_limits<double>::max();
        for (int i = 0; i < words.size(); ++i) {
            const double d = std::max({0.0, words[i].first - middle, middle - words[i].second});
            if (d < away) {
                away = d;
                best = i;
            }
        }
        wordOf.append(best);
    }
    return wordOf;
}

QVector<Span> fitted(const QVector<Span>& words, const QVector<Span>& strokes, const QVector<int>& wordOf)
{
    QVector<Span> places(words.size(), {0, -1});
    for (qsizetype i = 0; i < strokes.size(); ++i) {
        Span& place = places[wordOf[i]];
        place = place.second < place.first ? strokes[i]
                                           : Span(std::min(place.first, strokes[i].first), std::max(place.second, strokes[i].second));
    }
    for (qsizetype i = 0; i < words.size(); ++i) {
        if (places[i].second < places[i].first) {
            places[i] = words[i];
        }
    }
    return places;
}

} // namespace InkWords
