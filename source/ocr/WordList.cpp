#include "WordList.h"

#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kLast = 1u << 8, kEnds = 1u << 9;
constexpr int kToNode = 10;
constexpr size_t kLongest = 32;

// A way through the list, with the chance that the columns so far say just that. What ends with
// nothing and what ends with its last letter is counted apart, as "ll" needs something between
struct Way {
    int from = -1;            // the one that it goes on from
    uint32_t edge = 0;
    uint32_t before = 0;      // words before this one
    char16_t letter = 0;
    int length = 0;
    double nothing = 0, sign = 0;
    double nextNothing = 0, nextSign = 0;
    int child = -1, sibling = -1;
    bool isNext = false;
    double all() const { return nothing + sign; }
};

} // namespace

std::unique_ptr<WordList> WordList::make(const unsigned char* data, size_t size)
{
    constexpr size_t kHead = 20;
    if (!data || size < kHead || std::memcmp(data, "SNW1", 4) != 0) {
        return nullptr;
    }
    const size_t letters = qFromLittleEndian<quint32>(data + 4), edges = qFromLittleEndian<quint32>(data + 8), words = qFromLittleEndian<quint32>(data + 12);
    if (letters == 0 || letters > 255 || edges == 0 || edges > (1u << 22) || words > (1u << 24) || size != kHead + 2 * letters + 4 * edges + words) {
        return nullptr;
    }
    std::unique_ptr<WordList> list(new WordList);
    for (size_t i = 0; i < letters; ++i) {
        list->m_letters.push_back(qFromLittleEndian<quint16>(data + kHead + 2 * i));
    }
    list->m_edges.resize(edges);
    for (size_t i = 0; i < edges; ++i) {
        list->m_edges[i] = qFromLittleEndian<quint32>(data + kHead + 2 * letters + 4 * i);
    }
    const unsigned char* const rare = data + kHead + 2 * letters + 4 * edges;
    list->m_rare.assign(rare, rare + words);
    return std::is_sorted(list->m_letters.begin(), list->m_letters.end()) && list->count() ? std::move(list) : nullptr;
}

/// How many words begin with each edge. False if the file is broken: then nothing else may look at it
bool WordList::count()
{
    const size_t size = m_edges.size();
    if (!(m_edges.back() & kLast)) {
        return false;  // so that no node goes on behind the end
    }
    constexpr uint32_t kOpen = 0xffffffff;
    m_words.assign(size, 0);  // 0: not looked at yet
    std::vector<uint32_t> open;
    // (not by calling itself: a broken file could lead deep)
    for (size_t start = 0; start < size; ++start) {
        if (m_words[start] != 0) {
            continue;
        }
        open.push_back(uint32_t(start));
        while (!open.empty()) {
            const uint32_t edge = open.back(), to = m_edges[edge] >> kToNode;
            if (to >= size || (m_edges[edge] & 0xff) >= m_letters.size() || open.size() > 4096) {
                return false;
            }
            m_words[edge] = kOpen;
            uint64_t words = m_edges[edge] & kEnds ? 1 : 0;
            bool isReady = true;
            for (uint32_t next = to; to != 0; ++next) {
                if (next - to >= m_letters.size()) {
                    return false;  // more edges than letters
                }
                if (m_words[next] == kOpen) {
                    return false;  // in a circle
                }
                if (m_words[next] == 0) {
                    open.push_back(next);
                    isReady = false;
                    break;
                }
                words += m_words[next];
                if (m_edges[next] & kLast) {
                    break;
                }
            }
            if (isReady) {
                if (words == 0 || words > m_rare.size()) {
                    return false;
                }
                m_words[edge] = uint32_t(words);
                open.pop_back();
            }
        }
    }
    uint64_t all = 0;
    for (size_t i = 0;; ++i) {
        all += m_words[i];
        if (m_edges[i] & kLast) {
            break;
        }
    }
    return all == m_rare.size();
}

int WordList::numberOf(char16_t letter) const
{
    const auto it = std::lower_bound(m_letters.begin(), m_letters.end(), letter);
    return it != m_letters.end() && *it == letter ? int(it - m_letters.begin()) : -1;
}

int WordList::follow(uint32_t node, int letter, uint32_t& before) const
{
    for (uint32_t edge = node;; ++edge) {
        if (int(m_edges[edge] & 0xff) == letter) {
            return int(edge);
        }
        if (m_edges[edge] & kLast) {
            return -1;
        }
        before += m_words[edge];
    }
}

double WordList::usual(QStringView word) const
{
    uint32_t node = 0, before = 0;
    for (qsizetype i = 0; i < word.size(); ++i) {
        const int letter = numberOf(word[i].unicode());
        const int edge = letter < 0 ? -1 : follow(node, letter, before);
        if (edge < 0) {
            return 1;
        }
        const uint32_t own = m_edges[size_t(edge)];
        if (i + 1 == word.size()) {
            return own & kEnds ? -0.5 * m_rare[before] : 1;
        }
        before += own & kEnds ? 1 : 0;
        node = own >> kToNode;
        if (node == 0) {
            return 1;
        }
    }
    return 1;
}

double WordList::seen(const std::vector<Column>& columns, QStringView word)
{
    // For each part of the word from its beginning: ends with nothing, ends with its last letter
    const size_t size = size_t(word.size());
    std::vector<double> nothing(size + 1, 0), sign(size + 1, 0);
    nothing[0] = 1;
    double scale = 0;
    for (const Column& column : columns) {
        const auto sure = [&column](char16_t letter) {
            double all = letter ? 0 : 1e-6;
            for (const Letter& own : column) {
                all += own.letter == letter ? double(own.sure) : 0.0;
            }
            return all;
        };
        const double none = sure(0);
        double most = 0;
        for (size_t i = size; i > 0; --i) {
            const char16_t letter = word[qsizetype(i) - 1].unicode();
            const bool twice = i > 1 && word[qsizetype(i) - 2].unicode() == letter;
            const double ended = nothing[i] + sign[i];
            sign[i] = (sign[i] + nothing[i - 1] + (twice ? 0 : sign[i - 1])) * sure(letter);
            nothing[i] = ended * none;
            most = std::max(most, sign[i] + nothing[i]);
        }
        nothing[0] *= none;
        most = std::max(most, nothing[0]);
        if (most <= 0) {
            return -1e9;
        }
        for (size_t i = 0; i <= size; ++i) {
            nothing[i] /= most;
            sign[i] /= most;
        }
        scale += std::log(most);
    }
    const double all = nothing[size] + sign[size];
    return all > 0 ? scale + std::log(all) : -1e9;
}

std::vector<WordList::Found> WordList::find(const std::vector<Column>& columns) const
{
    constexpr size_t kWays = 48;
    constexpr double kTooFew = 1e-7;
    std::vector<Way> ways(1);
    ways.reserve(1024);
    ways[0].nothing = 1;
    std::vector<int> now{0}, next;
    double scale = 0;
    for (const Column& column : columns) {
        double none = 1e-6;
        std::vector<std::pair<int, Letter>> letters;
        for (const Letter& own : column) {
            if (own.letter == 0) {
                none += double(own.sure);
            } else if (const int number = numberOf(own.letter); number >= 0) {
                letters.push_back({number, own});
            }
        }
        next.clear();
        const auto take = [&](int way) -> Way& {
            if (!ways[size_t(way)].isNext) {
                ways[size_t(way)].isNext = true;
                next.push_back(way);
            }
            return ways[size_t(way)];
        };
        for (const int own : now) {
            const Way way = ways[size_t(own)];  // (the vector may grow)
            take(own).nextNothing += way.all() * none;
            const uint32_t node = own == 0 ? 0 : m_edges[way.edge] >> kToNode;
            for (const auto& [number, letter] : letters) {
                const bool same = way.letter == letter.letter;
                if (same) {
                    take(own).nextSign += way.sign * double(letter.sure);
                }
                const double chance = (same ? way.nothing : way.all()) * double(letter.sure);
                if (chance <= 0 || (own != 0 && node == 0) || way.length >= int(kLongest)) {
                    continue;
                }
                int child = ways[size_t(own)].child;
                while (child >= 0 && ways[size_t(child)].letter != letter.letter) {
                    child = ways[size_t(child)].sibling;
                }
                if (child < 0) {
                    Way longer;
                    longer.before = way.before + (own != 0 && (m_edges[way.edge] & kEnds) ? 1 : 0);
                    const int edge = follow(node, number, longer.before);
                    if (edge < 0) {
                        continue;
                    }
                    longer.from = own;
                    longer.edge = uint32_t(edge);
                    longer.letter = letter.letter;
                    longer.length = way.length + 1;
                    longer.sibling = ways[size_t(own)].child;
                    child = int(ways.size());
                    ways.push_back(longer);
                    ways[size_t(own)].child = child;
                }
                take(child).nextSign += chance;
            }
        }
        double most = 0;
        for (const int way : next) {
            most = std::max(most, ways[size_t(way)].nextNothing + ways[size_t(way)].nextSign);
        }
        for (const int own : now) {
            ways[size_t(own)].nothing = ways[size_t(own)].sign = 0;
        }
        for (const int own : next) {
            Way& way = ways[size_t(own)];
            way.nothing = way.nextNothing / most;
            way.sign = way.nextSign / most;
            way.nextNothing = way.nextSign = 0;
            way.isNext = false;
        }
        scale += std::log(most);
        next.erase(std::remove_if(next.begin(), next.end(), [&](int way) { return ways[size_t(way)].all() < kTooFew; }), next.end());
        if (next.size() > kWays) {
            std::nth_element(next.begin(), next.begin() + kWays, next.end(), [&](int a, int b) {
                const double x = ways[size_t(a)].all(), y = ways[size_t(b)].all();
                return x != y ? x > y : a < b;
            });
            for (size_t i = kWays; i < next.size(); ++i) {
                ways[size_t(next[i])].nothing = ways[size_t(next[i])].sign = 0;
            }
            next.resize(kWays);
        }
        now.swap(next);
    }
    std::vector<Found> found;
    for (const int own : now) {
        const Way& way = ways[size_t(own)];
        if (own == 0 || !(m_edges[way.edge] & kEnds)) {
            continue;
        }
        Found word;
        for (int at = own; at > 0; at = ways[size_t(at)].from) {
            word.word.prepend(QChar(ways[size_t(at)].letter));
        }
        word.seen = scale + std::log(way.all());
        word.usual = -0.5 * m_rare[way.before];
        found.push_back(word);
    }
    return found;
}
