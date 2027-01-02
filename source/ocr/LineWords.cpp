#include "LineWords.h"

#include "CjkText.h"

#include <QFile>

#include <algorithm>
#include <cmath>
#include <numeric>

// Found by trying, on notes that were traced from photos and on made-up pages (docs/2.0_rework/05_OCR.md).
// All are natural logarithms.
namespace {

constexpr double kUsual = 0.7;       // how much it counts that a word is usual
constexpr double kLetter = 2;        // for each letter of a word. Without this, short words win
constexpr double kStrange = -8;      // what is in no list
constexpr double kStrangeLetter = 0.5;
constexpr double kLeastSpace = 1e-3;
constexpr double kOwnLanguage = 0.5; // of its letters that many have to be in words of the list

constexpr double kPair = 0.5;        // how much it counts that a pair of Chinese signs is usual

bool isChinese(const QString& text) { return text.size() == 1 && text[0].unicode() >= 0x3400 && text[0].unicode() < 0xa000; }
bool isLetter(const QString& text) { return !text.isEmpty() && text[0].isLetter() && !isCjkLikeChar(text[0]); }
/// A letter in small. İ would become two
QString small(const QString& letter) { return letter.toLower().left(letter.size()); }
bool isApostrophe(const QString& text) { return text == QLatin1String("'") || text == QString(QChar(0x2019)); }

} // namespace

LineWords::LineWords(const QStringList& signs)
{
    m_small.resize(size_t(signs.size()), 0);
    m_isLarge.resize(size_t(signs.size()), false);
    m_chinese.resize(size_t(signs.size()), 0);
    for (qsizetype i = 0; i < signs.size(); ++i) {
        const QString& text = signs[i];
        if (text == QLatin1String(" ")) {
            m_space = int(i);
        } else if (isChinese(text)) {
            m_chinese[size_t(i)] = text[0].unicode();
        } else if (isApostrophe(text)) {
            m_small[size_t(i)] = u'\'';
        } else if (text.size() == 1 && isLetter(text)) {
            m_small[size_t(i)] = small(text)[0].unicode();
            m_isLarge[size_t(i)] = small(text) != text;
        }
    }
    for (const char* language : {"en", "de", "fr", "es", "pt", "it", "nl"}) {
        QFile file(QStringLiteral(":/ocr/words/%1.words").arg(QLatin1String(language)));
        const QByteArray data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        if (std::unique_ptr<WordList> list = WordList::make(reinterpret_cast<const unsigned char*>(data.constData()), size_t(data.size()))) {
            m_lists.push_back(std::move(list));
        } else {
            qWarning("The words of \"%s\" can't be read", language);
        }
    }
    QFile file(QStringLiteral(":/ocr/words/zh.pairs"));
    const QByteArray data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    m_pairs = SignPairs::make(reinterpret_cast<const unsigned char*>(data.constData()), size_t(data.size()));
    if (!m_pairs) {
        qWarning("The pairs of Chinese signs can't be read");
    }
}

WordList::Column LineWords::column(const std::vector<Choice>& choices) const
{
    WordList::Column all;
    for (const Choice& choice : choices) {
        const char16_t letter = m_small[size_t(choice.sign)];
        if (letter == 0 && choice.sign != 0) {
            continue;
        }
        const auto same = std::find_if(all.begin(), all.end(), [letter](const WordList::Letter& own) { return own.letter == letter; });
        if (same == all.end()) {
            all.push_back({letter, choice.sure});
        } else {
            same->sure += choice.sure;  // large and small
        }
    }
    return all;
}

double LineWords::space(const std::vector<Choice>& choices) const
{
    const auto it = std::find_if(choices.begin(), choices.end(), [this](const Choice& choice) { return choice.sign == m_space; });
    return it == choices.end() ? 0 : double(it->sure);
}

/// The likeliest words, the best first. With `own` itself, if it isn't empty
std::vector<LineWords::Guess> LineWords::guesses(const WordList& list, const std::vector<WordList::Column>& columns, const QString& own, double seen)
{
    std::vector<Guess> all;
    bool isKnown = false;
    for (const WordList::Found& found : list.find(columns)) {
        all.push_back({found.seen + kUsual * found.usual + kLetter * double(found.word.size()), found.word, true});
        isKnown = isKnown || found.word == own;
    }
    if (!own.isEmpty()) {
        if (const double usual = isKnown ? 1 : list.usual(own); usual <= 0) {
            all.push_back({seen + kUsual * usual + kLetter * double(own.size()), own, true});
            isKnown = true;
        }
        const double strange = seen + kStrange + kStrangeLetter * double(own.size());
        if (!isKnown) {
            all.push_back({strange, own, false});
        }
    }
    std::sort(all.begin(), all.end(), [](const Guess& a, const Guess& b) { return a.score != b.score ? a.score > b.score : a.text < b.text; });
    if (all.size() > 6) {
        all.resize(6);
    }
    return all;
}

/// Where the letters of a text are, and whether they are large
std::vector<LineWords::Sign> LineWords::signsOf(const QString& text, const std::vector<std::vector<Choice>>& columns, int begin, int end, bool isLarge) const
{
    // The likeliest way through the columns: nothing, letter, nothing, letter, ... nothing
    const int letters = int(text.size()), states = 2 * letters + 1, wide = end - begin;
    const auto sure = [&](int t, int state, bool large, bool any) {
        double all = state % 2 == 0 ? 1e-6 : 1e-9;
        for (const Choice& choice : columns[size_t(t)]) {
            const size_t sign = size_t(choice.sign);
            const QChar letter = state % 2 == 0 ? QChar() : text[state / 2];
            const bool same = state % 2 == 0 ? choice.sign == 0
                : letter == QLatin1Char(' ') ? choice.sign == m_space
                                             : m_small[sign] == letter.unicode() && (any || m_isLarge[sign] == large);
            all += same ? double(choice.sure) : 0.0;
        }
        return all;
    };
    std::vector<double> best(size_t(states), -1e18), next;
    std::vector<std::vector<int>> from;
    best[0] = 0;  // (as if there were a column of nothing before)
    for (int t = begin; t < end; ++t) {
        next.assign(size_t(states), -1e18);
        from.emplace_back(size_t(states), 0);
        for (int state = 0; state < states; ++state) {
            const bool skips = state >= 2 && state % 2 == 1 && text[state / 2] != text[state / 2 - 1];
            for (int step = 0; step <= (skips ? 2 : 1) && step <= state; ++step) {
                if (best[size_t(state - step)] > next[size_t(state)]) {
                    next[size_t(state)] = best[size_t(state - step)];
                    from.back()[size_t(state)] = state - step;
                }
            }
            next[size_t(state)] += std::log(sure(t, state, false, true));
        }
        best.swap(next);
    }
    std::vector<Sign> signs(static_cast<size_t>(letters));
    for (Sign& sign : signs) {
        sign.first = -1;
    }
    int state = states - 1;
    if (letters > 0 && best[size_t(states - 2)] > best[size_t(states - 1)]) {
        state = states - 2;
    }
    for (int t = wide - 1; t >= 0; --t) {
        if (state % 2 == 1) {
            Sign& sign = signs[size_t(state / 2)];
            sign.last = sign.first < 0 ? begin + t : sign.last;
            sign.first = begin + t;
        }
        state = from[size_t(t)][size_t(state)];
    }
    int last = begin;
    for (int i = 0; i < letters; ++i) {
        Sign& sign = signs[size_t(i)];
        if (sign.first < 0) {
            sign.first = sign.last = std::min(last, std::max(begin, end - 1));  // more letters than columns
        }
        last = sign.last;
        double large = 0, small = 0;
        sign.sure = 0;
        for (int t = sign.first; t <= sign.last && t < end; ++t) {
            large += sure(t, 2 * i + 1, true, false);
            small += sure(t, 2 * i + 1, false, false);
            sign.sure = std::max(sign.sure, std::min(1.0, sure(t, 2 * i + 1, false, true)));
        }
        const bool begins = i == 0 || text[i - 1] == QLatin1Char(' ');
        const QString larger = QString(text[i]).toUpper();
        sign.text = larger.size() == 1 && (isLarge || (begins && large > small)) ? larger : QString(text[i]);
    }
    return signs;
}

/// A word, as the network sees it
struct LineWords::Piece {
    Word word;
    int begin = 0, end = 0;  // columns
    QString own;             // in small letters
    double seen = 0;
    bool isLarge = false;    // all its letters are
    std::vector<WordList::Column> columns;
    struct Gap {
        int from, to;        // columns
        double sure;
    };
    std::vector<Gap> gaps;   // where a space may be, the likeliest first
};

std::vector<LineWords::Word> LineWords::of(const std::vector<Part>& line) const
{
    std::vector<Word> words = latin(line);
    addChinese(line, words);
    std::stable_sort(words.begin(), words.end(), [](const Word& a, const Word& b) { return a.part != b.part ? a.part < b.part : a.from < b.from; });
    return words;
}

void LineWords::addChinese(const std::vector<Part>& line, std::vector<Word>& words) const
{
    const auto isKana = [](const Sign& sign) { return sign.text[0].unicode() >= 0x3040 && sign.text[0].unicode() < 0x3100; };
    for (const Part& part : line) {
        if (!m_pairs || std::any_of(part.signs.begin(), part.signs.end(), isKana)) {
            return;  // Japanese has other pairs
        }
    }
    struct Option {
        char16_t sign;
        double seen;       // natural logarithm
        double best = 0;   // of all ways that lead here
        int from = 0;      // the one before it
    };
    for (size_t p = 0; p < line.size(); ++p) {
        const std::vector<Sign>& signs = line[p].signs;
        for (size_t begin = 0; begin < signs.size(); ++begin) {
            size_t end = begin;
            while (end < signs.size() && isChinese(signs[end].text)) {
                ++end;
            }
            if (end < begin + 2) {
                begin = std::max(begin, end);
                continue;
            }
            // What may be at each place, and the likeliest way through
            std::vector<std::vector<Option>> places;
            for (size_t i = begin; i < end; ++i) {
                std::vector<Option> options;
                for (int t = signs[i].first; t <= signs[i].last; ++t) {
                    for (const Choice& choice : (*line[p].columns)[size_t(t)]) {
                        const char16_t sign = m_chinese[size_t(choice.sign)];
                        if (sign == 0) {
                            continue;
                        }
                        const double seen = std::log(double(choice.sure));
                        const auto same = std::find_if(options.begin(), options.end(), [sign](const Option& own) { return own.sign == sign; });
                        if (same == options.end()) {
                            options.push_back({sign, seen});
                        } else {
                            same->seen = std::max(same->seen, seen);
                        }
                    }
                }
                for (Option& option : options) {
                    option.best = option.seen;
                    if (places.empty()) {
                        option.best += kPair * m_pairs->usual(option.sign);
                        continue;
                    }
                    double most = -1e18;
                    for (size_t k = 0; k < places.back().size(); ++k) {
                        const Option& before = places.back()[k];
                        if (const double way = before.best + kPair * m_pairs->usual(option.sign, before.sign); way > most) {
                            most = way;
                            option.from = int(k);
                        }
                    }
                    option.best += most;
                }
                places.push_back(std::move(options));
            }
            std::vector<int> way(places.size());
            way.back() = int(std::max_element(places.back().begin(), places.back().end(), [](const Option& a, const Option& b) { return a.best < b.best; }) - places.back().begin());
            for (size_t i = places.size() - 1; i > 0; --i) {
                way[i - 1] = places[i][size_t(way[i])].from;
            }
            for (size_t i = 0; i < places.size(); ++i) {
                // How sure, between its neighbours
                std::vector<std::pair<double, char16_t>> order;
                for (const Option& option : places[i]) {
                    double score = option.seen;
                    score += kPair * (i > 0 ? m_pairs->usual(option.sign, places[i - 1][size_t(way[i - 1])].sign) : m_pairs->usual(option.sign));
                    score += i + 1 < places.size() ? kPair * m_pairs->usual(places[i + 1][size_t(way[i + 1])].sign, option.sign) : 0;
                    order.push_back({score, option.sign});
                }
                const double own = order[size_t(way[i])].first;
                const char16_t sign = order[size_t(way[i])].second;
                std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
                double all = 0;
                for (const auto& [score, other] : order) {
                    all += std::exp(score - own);
                }
                Word word;
                word.part = int(p);
                word.from = int(begin + i);
                word.to = word.from + 1;
                word.isKnown = true;
                // (what is nothing, or no Chinese, isn't among the options)
                const double seen = std::min(1.0, std::accumulate(places[i].begin(), places[i].end(), 0.0, [](double sum, const Option& option) { return sum + std::exp(option.seen); }));
                word.sure = seen / all;
                if (QString(QChar(sign)) != signs[begin + i].text) {
                    word.isNew = true;
                    word.signs = {{QString(QChar(sign)), signs[begin + i].first, signs[begin + i].last, word.sure}};
                }
                for (const auto& [score, other] : order) {
                    if (other != sign && word.others.size() < 3 && std::exp(score - own) > 0.01) {
                        word.others.append(QString(QChar(other)));
                    }
                }
                words.push_back(std::move(word));
            }
            begin = end;
        }
    }
}

/// Of letters
std::vector<LineWords::Word> LineWords::latin(const std::vector<Part>& line) const
{
    std::vector<Piece> pieces;
    for (size_t p = 0; p < line.size(); ++p) {
        const std::vector<Sign>& signs = line[p].signs;
        const int count = int(signs.size());
        for (int i = 0; i < count;) {
            if (!isLetter(signs[size_t(i)].text)) {
                ++i;
                continue;
            }
            int to = i + 1;
            while (to < count && (isLetter(signs[size_t(to)].text) || (isApostrophe(signs[size_t(to)].text) && to + 1 < count && isLetter(signs[size_t(to) + 1].text)))) {
                ++to;
            }
            const auto isDigit = [&signs, count](int at) { return at >= 0 && at < count && signs[size_t(at)].text[0].isDigit(); };
            if (!isDigit(i - 1) && !isDigit(to)) {  // otherwise a number of something, or a unit
                Piece piece;
                piece.word.part = int(p);
                piece.word.from = i;
                piece.word.to = to;
                piece.begin = i > 0 ? signs[size_t(i) - 1].last + 1 : 0;
                piece.end = to < count ? signs[size_t(to)].first : int(line[p].columns->size());
                int letters = 0, large = 0;
                for (int k = i; k < to; ++k) {
                    const Sign& sign = signs[size_t(k)];
                    piece.own += isApostrophe(sign.text) ? QStringLiteral("'") : small(sign.text);
                    piece.word.sure = std::min(piece.word.sure, sign.sure);
                    letters += sign.text[0].isLetter();
                    large += sign.text[0].isUpper();
                }
                piece.isLarge = letters > 1 && large * 5 >= letters * 4;
                std::vector<double> spaces;
                for (int t = piece.begin; t < piece.end; ++t) {
                    const std::vector<Choice>& choices = (*line[p].columns)[size_t(t)];
                    piece.columns.push_back(column(choices));
                    spaces.push_back(space(choices));
                }
                while (piece.gaps.size() < 2 && spaces.size() > 2) {
                    const auto best = std::max_element(spaces.begin() + 1, spaces.end() - 1);
                    if (*best <= kLeastSpace) {
                        break;
                    }
                    // It may go over several columns
                    auto from = best, to = best;
                    while (from > spaces.begin() + 1 && *(from - 1) > 0.3 * *best) {
                        --from;
                    }
                    while (to + 1 < spaces.end() - 1 && *(to + 1) > 0.3 * *best) {
                        ++to;
                    }
                    piece.gaps.push_back({piece.begin + int(from - spaces.begin()), piece.begin + int(to - spaces.begin()), *best});
                    std::fill(from, to + 1, 0.0);
                }
                piece.seen = WordList::seen(piece.columns, piece.own);
                pieces.push_back(std::move(piece));
            }
            i = to;
        }
    }

    // ----- In each language, and which one fits the line best -----
    struct Answer {
        std::vector<Guess> guesses;
        bool joined = false;  // with the next one, which then has no guesses
    };
    std::vector<Answer> best;
    double most = -1e18;
    for (const std::unique_ptr<WordList>& list : m_lists) {
        std::vector<Answer> answers(pieces.size());
        double sum = 0;
        for (size_t n = 0; n < pieces.size(); ++n) {
            const Piece& piece = pieces[n];
            std::vector<Guess>& all = answers[n].guesses;
            if (piece.own.size() < 2) {
                // A single letter stays what it is
                const double usual = list->usual(piece.own);
                const double strange = piece.seen + kStrange + kStrangeLetter;
                const double known = usual <= 0 ? piece.seen + kUsual * usual + kLetter : -1e18;
                all = {{std::max(strange, known), piece.own, known > strange}};
            } else {
                all = guesses(*list, piece.columns, piece.own, piece.seen);
            }
            if (piece.own.size() > 2) {
                for (const Piece::Gap& gap : piece.gaps) {
                    const auto middle = piece.columns.begin() + (gap.from - piece.begin), after = piece.columns.begin() + (gap.to + 1 - piece.begin);
                    const std::vector<Guess> left = guesses(*list, {piece.columns.begin(), middle}, {}, 0), right = guesses(*list, {after, piece.columns.end()}, {}, 0);
                    if (!left.empty() && !right.empty()) {
                        const Guess two{left[0].score + right[0].score + std::log(gap.sure), left[0].text + QLatin1Char(' ') + right[0].text, true};
                        const auto same = std::find_if(all.begin(), all.end(), [&](const Guess& own) { return own.text == two.text; });
                        if (same != all.end() && same->score >= two.score) {
                            continue;
                        }
                        if (same != all.end()) {
                            all.erase(same);
                        }
                        all.insert(std::find_if(all.begin(), all.end(), [&](const Guess& own) { return own.score < two.score; }), two);
                    }
                }
            }
            sum += all.front().score;
        }
        for (size_t n = 0; n + 1 < pieces.size(); ++n) {
            const Piece &left = pieces[n], &right = pieces[n + 1];
            if (left.word.part != right.word.part || right.word.from != left.word.to + 1 || left.own.size() + right.own.size() < 4) {
                continue;
            }
            const Part& part = line[size_t(left.word.part)];
            if (part.signs[size_t(left.word.to)].text != QLatin1String(" ")) {
                continue;
            }
            std::vector<WordList::Column> columns = left.columns;
            double apart = answers[n].guesses.front().score + answers[n + 1].guesses.front().score;
            for (int t = left.end; t < right.begin; ++t) {
                const std::vector<Choice>& choices = (*part.columns)[size_t(t)];
                columns.push_back(column(choices));
                apart += std::log(std::max(1e-6, space(choices)));
            }
            columns.insert(columns.end(), right.columns.begin(), right.columns.end());
            std::vector<Guess> one = guesses(*list, columns, {}, 0);
            if (!one.empty() && one[0].score > apart) {
                sum += one[0].score - answers[n].guesses.front().score - answers[n + 1].guesses.front().score;
                answers[n] = {std::move(one), true};
                answers[n + 1].guesses.clear();
                ++n;
            }
        }
        if (sum > most) {
            most = sum;
            best = std::move(answers);
        }
    }
    size_t letters = 0, known = 0;
    for (size_t n = 0; n < best.size(); ++n) {
        const size_t own = size_t(pieces[n].own.size());
        letters += own > 2 ? own : 0;
        known += own > 2 && (best[n].guesses.empty() || best[n].guesses.front().isKnown) ? own : 0;
    }
    if (double(known) < kOwnLanguage * double(letters)) {
        return {};  // Polish, for example: its words would become English ones
    }

    // ----- What that says -----
    std::vector<Word> words;
    for (size_t n = 0; n < best.size(); ++n) {
        if (best[n].guesses.empty()) {
            continue;
        }
        Piece& piece = pieces[n];
        Word word = piece.word;
        int end = piece.end;
        QString own = piece.own;
        if (best[n].joined) {
            word.to = pieces[n + 1].word.to;
            end = pieces[n + 1].end;
            own.clear();
        }
        const std::vector<Guess>& all = best[n].guesses;
        const std::vector<std::vector<Choice>>& columns = *line[size_t(word.part)].columns;
        const QString& text = all.front().text;
        word.isKnown = all.front().isKnown;
        word.isNew = text != own;
        if (word.isNew) {
            word.signs = signsOf(text, columns, piece.begin, end, piece.isLarge);
        }
        double rest = 0;
        for (size_t i = 1; i < all.size(); ++i) {
            rest += std::exp(all[i].score - all.front().score);
        }
        if (word.isKnown) {
            // So that it means the same as what the network says of its signs: 95 % are 0.6
            word.sure = std::pow(1 / (1 + rest), 10);
        }
        const bool begins = word.isNew ? word.signs.front().text[0].isUpper() : line[size_t(word.part)].signs[size_t(word.from)].text[0].isUpper();
        for (size_t i = 1; i < all.size() && word.others.size() < 3; ++i) {
            if (all[i].score > all.front().score - 6) {
                QString other = all[i].text;
                other = piece.isLarge ? other.toUpper() : begins ? other.left(1).toUpper() + other.mid(1) : other;
                word.others.append(other);
            }
        }
        words.push_back(std::move(word));
    }
    return words;
}
