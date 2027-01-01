#include "InkCorrection.h"

#include "../core/NewId.h"
#include "../core/Page.h"
#include "InkPieces.h"
#include "InkWords.h"

#include <algorithm>
#include <limits>
#include <map>

namespace {

using InkWords::Span;

/// For each new word the old one it stays, or -1. As many as possible
QVector<int> unchanged(const QStringList& now, const QStringList& before)
{
    const qsizetype n = now.size(), m = before.size();
    QVector<int> most((n + 1) * (m + 1), 0);
    const auto at = [&](qsizetype i, qsizetype j) -> int& { return most[i * (m + 1) + j]; };
    for (qsizetype i = n - 1; i >= 0; --i) {
        for (qsizetype j = m - 1; j >= 0; --j) {
            at(i, j) = now[i] == before[j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
        }
    }
    QVector<int> stays(n, -1);
    for (qsizetype i = 0, j = 0; i < n && j < m;) {
        if (now[i] == before[j]) {
            stays[i++] = int(j++);
        } else {
            at(i + 1, j) >= at(i, j + 1) ? ++i : ++j;
        }
    }
    return stays;
}

/// Where each word is: as before, or a part of what the changed ones had
QVector<Span> placesOf(const QStringList& words, const InkLine& line, const QVector<Span>& strokes)
{
    QStringList before;
    for (const InkWord& word : line.words) {
        before.append(word.text.trimmed());
    }
    QStringList now;
    for (const QString& word : words) {
        now.append(word.trimmed());
    }
    const QVector<int> stays = unchanged(now, before);
    QVector<Span> places;
    int old = 0;  // the first one that isn't used yet
    for (int i = 0; i < words.size();) {
        if (stays[i] >= 0) {
            places.append({line.words[stays[i]].from, line.words[stays[i]].to});
            old = stays[i++] + 1;
            continue;
        }
        int end = i;
        while (end < words.size() && stays[end] < 0) {
            ++end;
        }
        const int oldEnd = end < words.size() ? stays[end] : int(line.words.size());
        Span whole;
        if (old < oldEnd) {
            whole = {line.words[old].from, line.words[oldEnd - 1].to};
        } else {  // one more: between two others
            whole.first = old > 0 ? line.words[old - 1].to : line.words.first().from;
            whole.second = oldEnd < line.words.size() ? line.words[oldEnd].from : whole.first;
            whole.second = std::max(whole.first, whole.second);
        }
        QVector<Span> inside;
        for (const Span& stroke : strokes) {
            const double middle = (stroke.first + stroke.second) / 2;
            if (middle >= whole.first && middle <= whole.second) {
                inside.append(stroke);
            }
        }
        places += InkWords::guess(words.mid(i, end - i), inside, whole);
        old = oldEnd;
        i = end;
    }
    return places;
}

} // namespace

std::optional<UndoAction> InkCorrection::correct(Document& document, int page, const InkOnCanvas::Line& line, const QString& text)
{
    const bool isCanvas = document.isEdgeless();
    const QString typed = text.simplified();
    if (line.line.words.isEmpty() || typed == line.line.text()) {
        return {};
    }

    // ----- Its strokes, as they were written -----
    QHash<QString, Document::TileCoord> wanted;  // and where they have been
    for (const QString& id : line.line.strokes) {
        wanted.insert(id, line.tile);
    }
    std::map<InkPieces::Tile, InkPieces::Container> containers;
    Page* const home = isCanvas ? document.getTile(line.tile.first, line.tile.second) : document.page(page);
    if (!home) {
        return {};
    }
    containers[isCanvas ? line.tile : InkPieces::Tile(0, 0)] = InkPieces::Container::of(*home);
    if (isCanvas && !line.line.beside.isEmpty()) {
        for (const InkText::Tile& tile : home->inkText.with) {
            if (const Page* other = document.getTile(tile.first, tile.second)) {
                containers[tile] = InkPieces::Container::of(*other);
            }
        }
        for (const QString& id : line.line.beside) {
            wanted.insert(id, {});
        }
    }
    QVector<InkPieces::Stroke> strokes = InkPieces::join(containers, isCanvas);
    strokes.erase(std::remove_if(strokes.begin(), strokes.end(), [&](const InkPieces::Stroke& stroke) {
        return std::none_of(stroke.pieces.cbegin(), stroke.pieces.cend(), [&](const InkPieces::Piece& piece) { return wanted.contains(piece.id); });
    }), strokes.end());
    for (const InkPieces::Stroke& stroke : std::as_const(strokes)) {
        for (const InkPieces::Piece& piece : stroke.pieces) {
            wanted.remove(piece.id);
        }
    }
    if (strokes.isEmpty() || !wanted.isEmpty()) {
        return {};  // something was erased meanwhile
    }

    // ----- Which of them is which word -----
    QVector<Span> spans;
    for (const InkPieces::Stroke& stroke : std::as_const(strokes)) {
        Span span{std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest()};
        for (const StrokePoint& point : stroke.ink.points) {
            const double at = line.line.place(point.pos).x();
            span = {std::min(span.first, at), std::max(span.second, at)};
        }
        spans.append(span);
    }
    QStringList words = InkWords::split(typed);
    QVector<int> wordOf(strokes.size(), 0);
    QVector<InkWord> shown;
    if (words.isEmpty()) {
        words.append(QString());  // not writing
    } else {
        QVector<Span> places = placesOf(words, line.line, spans);
        wordOf = InkWords::assign(spans, places);
        // A word without ink goes with the one before it, or after it
        QVector<int> ink(words.size(), 0);
        for (const int word : std::as_const(wordOf)) {
            ++ink[word];
        }
        QStringList together;
        QVector<Span> where;
        QVector<int> becomes(words.size(), 0);
        QString waiting;
        const auto join = [](const QString& a, const QString& b) { return InkText::isApart(a, b) ? a + QLatin1Char(' ') + b : a + b; };
        for (int i = 0; i < words.size(); ++i) {
            if (ink[i] > 0) {
                becomes[i] = int(together.size());
                together.append(waiting.isEmpty() ? words[i] : join(std::exchange(waiting, {}), words[i]));
                where.append(places[i]);
            } else if (together.isEmpty()) {
                waiting = waiting.isEmpty() ? words[i] : join(waiting, words[i]);
            } else {
                together.last() = join(together.last(), words[i]);
            }
        }
        for (int& word : wordOf) {
            word = becomes[word];
        }
        words = together;
        where = InkWords::fitted(where, spans, wordOf);
        for (int i = 0; i < words.size(); ++i) {
            InkWord word;
            word.text = words[i];
            word.from = where[i].first;
            word.to = where[i].second;
            word.typed = true;
            shown.append(word);
        }
    }

    // ----- Into the strokes -----
    UndoAction action;
    action.type = UndoAction::CorrectInk;
    QVector<Says> says;
    const QString together = NewId::make();
    for (const QString& word : std::as_const(words)) {
        says.append({word, Says::wordIn(together, int(says.size())), 0, together});
    }
    for (const int word : std::as_const(wordOf)) {
        ++says[word].strokes;
    }
    for (qsizetype i = 0; i < strokes.size(); ++i) {
        for (const InkPieces::Piece& piece : std::as_const(strokes[i].pieces)) {
            Page* const in = isCanvas ? document.getTile(piece.tile.first, piece.tile.second) : home;
            for (int layer = 0; in && layer < in->layerCount(); ++layer) {
                QVector<VectorStroke>& all = in->layer(layer)->strokes();
                const auto it = std::find_if(all.begin(), all.end(), [&](const VectorStroke& stroke) { return stroke.id == piece.id; });
                if (it == all.end()) {
                    continue;
                }
                UndoAction::StrokeSegment segment;
                segment.pageIndex = page;
                segment.tileCoord = piece.tile;
                segment.layerIndex = layer;
                segment.stroke.id = piece.id;
                action.segments.append(segment);
                action.saysBefore.append(Says::of(*it));
                action.saysAfter.append(says[wordOf[i]]);
                says[wordOf[i]].writeTo(*it);
                isCanvas ? document.markTileDirty(piece.tile) : document.markPageDirty(page);
                break;
            }
        }
    }
    for (InkLine& own : home->inkText.lines) {
        if (own.strokes == line.line.strokes) {
            own.words = shown;
            break;
        }
    }
    if (shown.isEmpty()) {
        home->inkText.lines.erase(std::remove_if(home->inkText.lines.begin(), home->inkText.lines.end(), [](const InkLine& own) { return own.words.isEmpty(); }),
                                  home->inkText.lines.end());
    }
    return action;
}
