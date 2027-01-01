#include "InkLines.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

// The results have to be the same on every processor and with every compiler. So: no
// functions of the system other than sqrt, no sums that the compiler may reorder, and no
// fused multiply-add (-ffp-contract=off in CMakeLists.txt; see InkLinesTests.h).

namespace {

constexpr int Pts = 8;          // of each stroke the network sees so many points
constexpr int Near = 8;         // nearest ones
constexpr int Side = 2;         // and the next ones to the left and to the right, beyond its own letter
constexpr int Stack = 2;        // above and below
constexpr int Ranks = 2;        // written before and after
constexpr int FarRank = 8;      // the order is only told up to here
constexpr double SideReach = 9, StackReach = 4, Band = 1.5, Beyond = 0.6;  // in heights of writing
constexpr int D = 48, M = 32, Heads = 4, Layers = 4;         // size of the network
constexpr int Ear = 32;         // so many of the M each head listens to
constexpr int Heard = D + M + Heads * Ear;
constexpr int NV = InkLines::NodeValues, EV = InkLines::EdgeValues, K = InkLines::MaxNeighbours;
static_assert(Near + 2 * Side + 2 * Stack + 2 * Ranks == K, "neighbours");

// Binary logarithm, good to three digits, the same everywhere
inline float log2of(float v)
{
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    const int e = int(bits >> 23) - 127;
    bits = (bits & 0x7fffffu) | 0x3f800000u;
    float m;
    std::memcpy(&m, &bits, 4);
    return float(e) + (m - 1.0f) * (1.43f + m * (-0.53f + m * 0.1f));
}
// Far away is far away
inline float soft(double v) { return float(v / (1.0 + std::fabs(v) * 0.15)); }

// Four at a time (SSE, NEON), or eight where a PC has AVX2. The steps are the same everywhere,
// so the results are as well
#if defined(__GNUC__) || defined(__clang__)
#define INLINE inline __attribute__((always_inline))
#define INSIDE __attribute__((always_inline))
#pragma GCC diagnostic ignored "-Wpsabi"  // nothing with Eight is called from outside
typedef float Four __attribute__((vector_size(16)));
typedef float Eight __attribute__((vector_size(32)));
#else
#define INLINE inline
#define INSIDE
struct Four {
    float v[4];
    friend Four operator+(Four a, const Four& b) { for (int k = 0; k < 4; ++k) a.v[k] += b.v[k]; return a; }
    friend Four operator*(Four a, const Four& b) { for (int k = 0; k < 4; ++k) a.v[k] *= b.v[k]; return a; }
};
#endif
#if (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
#define WITH_AVX2
#endif
template <typename V> INLINE V get(const float* p) { V v; std::memcpy(&v, p, sizeof(v)); return v; }
template <typename V> INLINE void put(float* p, const V& v) { std::memcpy(p, &v, sizeof(v)); }
template <typename V> INLINE V all(float x)
{
    float a[sizeof(V) / sizeof(float)];
    for (float& v : a)
        v = x;
    return get<V>(a);
}
INLINE Four four(const float* p) { return get<Four>(p); }
INLINE Four same(float x) { return all<Four>(x); }

// y += W x. W lies in columns, so no sum depends on how wide the processor is.
// As many sums side by side as there is room for, because each has to wait for its last step
template <typename V, int Out, int Count>
INLINE void addBlock(const float* m, const float* x, int in, float* y)
{
    constexpr int N = int(sizeof(V) / sizeof(float));
    V sums[Count];
    for (int k = 0; k < Count; ++k)
        sums[k] = get<V>(y + k * N);
    for (int i = 0; i < in; ++i, m += Out) {
        const V v = all<V>(x[i]);
        for (int k = 0; k < Count; ++k)
            sums[k] = sums[k] + v * get<V>(m + k * N);
    }
    for (int k = 0; k < Count; ++k)
        put(y + k * N, sums[k]);
}
template <typename V, int Out>
INLINE void addMul(const float* w, const float* x, int in, float* y)
{
    constexpr int N = int(sizeof(V) / sizeof(float)), Count = Out / N <= 8 ? Out / N : Out % (8 * N) ? 4 : 8;
    static_assert(Out % (Count * N) == 0, "whole blocks");
    for (int o = 0; o < Out; o += Count * N)
        addBlock<V, Out, Count>(w + o, x, in, y + o);
}
template <int N>
INLINE void relu(float* v)
{
    for (int k = 0; k < N; ++k)
        v[k] = v[k] > 0.0f ? v[k] : 0.0f;
}
INLINE float sum(const Four& v)
{
    float a[4];
    put(a, v);
    return (a[0] + a[2]) + (a[1] + a[3]);
}
INLINE void normalize(const float* in, const float* gain, const float* bias, float* out)
{
    Four total = same(0);
    for (int k = 0; k < D; k += 4)
        total = total + four(in + k);
    const Four minus = same(-(sum(total) / float(D)));
    Four square = same(0);
    for (int k = 0; k < D; k += 4) {
        const Four v = four(in + k) + minus;
        square = square + v * v;
    }
    const Four s = same(1.0f / std::sqrt(sum(square) / float(D) + 1e-5f));
    for (int k = 0; k < D; k += 4)
        put(out + k, (four(in + k) + minus) * s * four(gain + k) + four(bias + k));
}
// What one stroke hears from another: self + other + what is known about the pair
template <typename V>
INLINE void hear(const float* self, const float* other, const float* how, const float* edge, float* m)
{
    for (int c = 0; c < M; c += int(sizeof(V) / sizeof(float)))
        put(m + c, get<V>(self + c) + get<V>(other + c) + get<V>(how + c) * get<V>(edge + c));
    relu<M>(m);
}

} // namespace

// ---------------------------------------------------------------------------- the network

struct InkLines::Model::Weights {
    // A matrix in columns, then its bias
    float nodeA[NV * D], nodeAb[D], nodeB[D * D], nodeBb[D];
    float edge[EV * M], edgeB[M];
    struct Layer {
        float gain[D], shift[D];
        float self[D * M], other[D * M], edge[M], bias[M];
        float up[Heard * 64], upB[64], down[64 * D], downB[D];
    } layer[Layers];
    float gain[D], shift[D];
    float self[D * M], other[D * M], pair[M], bias[M];
    float out[M * 2], outB[2];          // same line, same word
    float kindA[D * M], kindAb[M], kindB[M * 16], kindBb[16];
};

InkLines::Model::Model() : m_weights(new Weights) {}
InkLines::Model::~Model() = default;

std::shared_ptr<const InkLines::Model> InkLines::Model::read(const void* data, size_t bytes)
{
    // "InkLines1", then all weights as halves (16 bit), little end first
    static const char Magic[16] = "InkLines1";
    constexpr size_t Count = sizeof(Weights) / sizeof(float);
    if (!data || bytes != sizeof(Magic) + 2 * Count || std::memcmp(data, Magic, sizeof(Magic)) != 0)
        return nullptr;
    std::shared_ptr<Model> model(new Model);
    const uint8_t* in = static_cast<const uint8_t*>(data) + sizeof(Magic);
    float* out = reinterpret_cast<float*>(model->m_weights.get());
    for (size_t i = 0; i < Count; ++i) {
        const unsigned h = unsigned(in[2 * i]) | unsigned(in[2 * i + 1]) << 8;
        const int e = int(h >> 10 & 31), m = int(h & 1023);
        if (e == 31)
            return nullptr;  // not a number
        float v = e ? float(1024 + m) * (1.0f / 1024.0f) : float(m) * (1.0f / 1024.0f);
        for (int k = e ? e : 1; k < 15; ++k)
            v *= 0.5f;
        for (int k = 15; k < e; ++k)
            v *= 2.0f;
        out[i] = h & 0x8000u ? -v : v;
    }
    return model;
}

// ---------------------------------------------------------------------------- the strokes

namespace {
// Cells of a raster without limits. Empty ones are only dropped by clear()
class Cells {
public:
    void clear(size_t expected)
    {
        size_t room = 64;
        while (room < expected * 8)
            room *= 2;
        m_slots.assign(room, Slot{0, -1});
        m_lists.clear();
    }
    bool isEmpty() const { return m_lists.empty(); }
    std::vector<int>* find(int64_t x, int64_t y)
    {
        const uint64_t k = key(x, y);
        for (size_t i = place(k);; i = (i + 1) & (m_slots.size() - 1)) {
            if (m_slots[i].list < 0)
                return nullptr;
            if (m_slots[i].key == k)
                return &m_lists[size_t(m_slots[i].list)];
        }
    }
    std::vector<int>& make(int64_t x, int64_t y)
    {
        if (std::vector<int>* old = find(x, y))
            return *old;
        if ((m_lists.size() + 1) * 2 > m_slots.size()) {
            std::vector<Slot> all(m_slots.size() * 2, Slot{0, -1});
            all.swap(m_slots);
            for (const Slot& s : all) {
                if (s.list >= 0)
                    put(s);
            }
        }
        put({key(x, y), int(m_lists.size())});
        m_lists.emplace_back();
        return m_lists.back();
    }
private:
    struct Slot {
        uint64_t key;
        int list;
    };
    static uint64_t key(int64_t x, int64_t y) { return uint64_t(uint32_t(x)) << 32 | uint32_t(y); }
    size_t place(uint64_t k) const { return size_t((k * 0x9E3779B97F4A7C15ull) >> 32) & (m_slots.size() - 1); }
    void put(const Slot& s)
    {
        size_t i = place(s.key);
        while (m_slots[i].list >= 0)
            i = (i + 1) & (m_slots.size() - 1);
        m_slots[i] = s;
    }
    std::vector<Slot> m_slots = std::vector<Slot>(64, Slot{0, -1});
    std::vector<std::vector<int>> m_lists;
};
} // namespace

struct InkLines::Private {
    struct Stroke {
        double x0, y0, x1, y1, cx, cy;
        double own;              // how large it is itself
        double length;
        double order;
        float px[Pts], py[Pts];  // from its centre
        bool alive = false;
        int rank = 0;
        // What it looks at
        int count = 0;
        int to[K];
        double size = 1;         // of the writing around it
        double worstNear = 0;    // one that is nearer than this would change the list
        double worstSide[4] = {0, 0, 0, 0};
    };

    std::shared_ptr<const Model> model;
    std::vector<Stroke> strokes;
    std::vector<int> unused;
    std::vector<int> byRank;
    std::vector<int> added;
    std::vector<uint8_t> look;    // neighbours have to be found again
    std::vector<uint8_t> tell;    // what the network is told has changed
    // What the network thinks of each stroke after each layer, and what it says to others
    std::vector<float> state[Layers + 1], said[Layers + 1];
    std::vector<float> pair;      // for each neighbour: same line, same word (logits)
    std::vector<float> kind;
    std::vector<int> part;        // strokes that hang together have the same number
    std::vector<int> left;        // parts that lost a stroke
    std::vector<Line> lines;
    std::vector<int> partOfLine;
    bool changed = false;
    bool settled = true;          // neighbours are up to date
    size_t work = 0;

    // ---- a raster to find neighbours with. Its size changes the time, not the result
    double cell = 0;
    size_t cellsFor = 0;          // how many strokes there were when it was chosen
    Cells cells;
    std::vector<int> large;       // over too many cells
    std::vector<uint32_t> seen;
    uint32_t round = 0;
    double ax0 = 0, ay0 = 0, ax1 = 0, ay1 = 0;  // where there is ink

    int64_t at(double v) const
    {
        const double c = v / cell;
        const int64_t whole = int64_t(c);
        return whole - (double(whole) > c);  // down, also below zero
    }
    bool isLarge(const Stroke& s) const
    {
        return (s.x1 - s.x0) > 12 * cell || (s.y1 - s.y0) > 12 * cell;
    }
    void toCells(int i)
    {
        const Stroke& s = strokes[size_t(i)];
        ax0 = std::min(ax0, s.x0); ay0 = std::min(ay0, s.y0);
        ax1 = std::max(ax1, s.x1); ay1 = std::max(ay1, s.y1);
        if (isLarge(s)) {
            large.push_back(i);
            return;
        }
        for (int64_t y = at(s.y0); y <= at(s.y1); ++y) {
            for (int64_t x = at(s.x0); x <= at(s.x1); ++x)
                cells.make(x, y).push_back(i);
        }
    }
    void fromCells(int i)
    {
        const Stroke& s = strokes[size_t(i)];
        const auto drop = [i](std::vector<int>& v) { v.erase(std::remove(v.begin(), v.end(), i), v.end()); };
        if (isLarge(s)) {
            drop(large);
            return;
        }
        for (int64_t y = at(s.y0); y <= at(s.y1); ++y) {
            for (int64_t x = at(s.x0); x <= at(s.x1); ++x) {
                if (std::vector<int>* in = cells.find(x, y))
                    drop(*in);
            }
        }
    }
    void makeCells()
    {
        std::vector<double> sizes;
        for (const Stroke& s : strokes) {
            if (s.alive)
                sizes.push_back(s.own);
        }
        cells.clear(sizes.size());
        large.clear();
        cellsFor = sizes.size();
        ax0 = ay0 = std::numeric_limits<double>::max();
        ax1 = ay1 = -std::numeric_limits<double>::max();
        if (sizes.empty())
            return;
        std::nth_element(sizes.begin(), sizes.begin() + std::ptrdiff_t(sizes.size() / 2), sizes.end());
        cell = std::max(1.0, sizes[sizes.size() / 2] * 3);
        for (size_t i = 0; i < strokes.size(); ++i) {
            if (strokes[i].alive)
                toCells(int(i));
        }
    }
    void nextRound()
    {
        seen.resize(strokes.size(), 0);
        if (++round == 0) {
            std::fill(seen.begin(), seen.end(), 0u);
            round = 1;
        }
    }
    /// All strokes in the cells of a rectangle that weren't seen in this round, and maybe others
    template <typename F>
    void each(double x0, double y0, double x1, double y1, const F& f)
    {
        x0 = std::max(x0, ax0); y0 = std::max(y0, ay0);
        x1 = std::min(x1, ax1); y1 = std::min(y1, ay1);
        if (x1 < x0 || y1 < y0)
            return;
        if (((x1 - x0) / cell + 1) * ((y1 - y0) / cell + 1) > 4.0 * double(byRank.size()) + 64) {
            for (const int j : byRank) {  // little ink on much space
                if (seen[size_t(j)] != round) {
                    seen[size_t(j)] = round;
                    f(j);
                }
            }
            return;
        }
        const int64_t left = at(x0), right = at(x1), bottom = at(y1);
        for (int64_t y = at(y0); y <= bottom; ++y) {
            for (int64_t x = left; x <= right; ++x) {
                const std::vector<int>* in = cells.find(x, y);
                if (!in)
                    continue;
                for (const int j : *in) {
                    if (seen[size_t(j)] != round) {
                        seen[size_t(j)] = round;
                        f(j);
                    }
                }
            }
        }
    }

    // ---- how far apart two are. `across`: what counts more, for the ones at the sides
    static double gapX(const Stroke& a, const Stroke& b) { return std::max(0.0, std::max(a.x0, b.x0) - std::min(a.x1, b.x1)); }
    static double gapY(const Stroke& a, const Stroke& b) { return std::max(0.0, std::max(a.y0, b.y0) - std::min(a.y1, b.y1)); }
    static double apart(const Stroke& a, const Stroke& b)
    {
        const double x = gapX(a, b), y = gapY(a, b), u = a.cx - b.cx, v = a.cy - b.cy;
        return x * x + y * y + 0.05 * (u * u + v * v);
    }
    /// 0 left, 1 right, 2 above, 3 below. Negative: not on that side, or out of reach
    static double aside(const Stroke& a, const Stroke& b, int side)
    {
        const double x = gapX(a, b), y = gapY(a, b), u = b.cx - a.cx, v = b.cy - a.cy;
        if (side < 2) {
            if ((side == 0 ? -u : u) < Beyond * a.size || y > Band * a.size || x > SideReach * a.size)
                return -1;
            return x * x + 9 * y * y + 0.05 * (u * u + v * v) + 0.5 * v * v;
        }
        if ((side == 2 ? -v : v) < Beyond * a.size || x > Band * a.size || y > StackReach * a.size)
            return -1;
        return y * y + 9 * x * x + 0.05 * (u * u + v * v) + 0.5 * u * u;
    }

    struct Found {
        double d;
        int i;
    };
    bool closer(const Found& a, const Found& b) const
    {
        return a.d != b.d ? a.d < b.d : strokes[size_t(a.i)].rank < strokes[size_t(b.i)].rank;
    }
    template <int N>
    void keep(Found (&best)[N], int& n, const Found& f) const
    {
        if (n == N && !closer(f, best[N - 1]))
            return;
        int k = n < N ? n++ : N - 1;
        for (; k > 0 && closer(f, best[k - 1]); --k)
            best[k] = best[k - 1];
        best[k] = f;
    }

    void findNeighbours(int i)
    {
        Stroke& s = strokes[size_t(i)];
        Found best[Near];
        int n = 0;
        // Rings of growing size, until nothing nearer can come
        nextRound();
        seen[size_t(i)] = round;
        const auto take = [&](int j) { keep(best, n, {apart(s, strokes[size_t(j)]), j}); };
        for (const int j : large) {
            if (seen[size_t(j)] != round) {
                seen[size_t(j)] = round;
                take(j);
            }
        }
        for (double r = cell * 0.5;; r *= 2) {
            each(s.x0 - r, s.y0 - r, s.x1 + r, s.y1 + r, take);
            if ((n == Near && best[Near - 1].d <= r * r) || (s.x0 - r <= ax0 && s.y0 - r <= ay0 && s.x1 + r >= ax1 && s.y1 + r >= ay1))
                break;
        }
        s.worstNear = n == Near ? best[Near - 1].d : std::numeric_limits<double>::max();

        double sizes[Near + 1];
        sizes[0] = s.own;
        for (int k = 0; k < n; ++k)
            sizes[k + 1] = strokes[size_t(best[k].i)].own;
        std::sort(sizes, sizes + n + 1);
        s.size = std::max(0.5, sizes[n - n / 3]);

        s.count = 0;
        for (int k = 0; k < n; ++k)
            s.to[s.count++] = best[k].i;

        // The next ones to the sides, above and below, as far as they aren't among them. First what
        // is close, for all four at once, then further out where that wasn't enough
        Found next[4][Side > Stack ? Side : Stack];
        int m[4] = {0, 0, 0, 0};
        nextRound();
        seen[size_t(i)] = round;
        for (int k = 0; k < s.count; ++k)
            seen[size_t(s.to[k])] = round;
        const auto sides = [&](int j) {
            const Stroke& o = strokes[size_t(j)];
            const int across = o.cx < s.cx ? 0 : 1, along = o.cy < s.cy ? 2 : 3;
            const double a = aside(s, o, across), b = aside(s, o, along);
            if (a >= 0)
                keep(next[across], m[across], {a, j});
            if (b >= 0)
                keep(next[along], m[along], {b, j});
        };
        for (const int j : large) {
            if (seen[size_t(j)] != round) {
                seen[size_t(j)] = round;
                sides(j);
            }
        }
        const double band = Band * s.size, first = 2 * s.size;
        each(s.x0 - first, s.y0 - first, s.x1 + first, s.y1 + first, sides);
        for (int side = 0; side < 4; ++side) {
            const int want = side < 2 ? Side : Stack;
            const double reach = (side < 2 ? SideReach : StackReach) * s.size;
            for (double r = first; r < reach && !(m[side] >= want && next[side][want - 1].d <= r * r);) {
                r = std::min(reach, r * 2);
                double x0 = s.x0 - band, x1 = s.x1 + band, y0 = s.y0 - band, y1 = s.y1 + band;
                if (side == 0) { x0 = s.x0 - r; x1 = s.cx; }
                if (side == 1) { x0 = s.cx; x1 = s.x1 + r; }
                if (side == 2) { y0 = s.y0 - r; y1 = s.cy; }
                if (side == 3) { y0 = s.cy; y1 = s.y1 + r; }
                each(x0, y0, x1, y1, sides);
            }
        }
        // One of them can be both beside and above, so this comes after all were looked for
        for (int side = 0; side < 4; ++side) {
            const int want = side < 2 ? Side : Stack, n_ = std::min(m[side], want);
            s.worstSide[side] = n_ == want ? next[side][want - 1].d : std::numeric_limits<double>::max();
            for (int k = 0; k < n_; ++k) {
                if (std::find(s.to, s.to + s.count, next[side][k].i) == s.to + s.count)
                    s.to[s.count++] = next[side][k].i;
            }
        }

        for (int step = -Ranks; step <= Ranks; ++step) {
            const int r = s.rank + step;
            if (step == 0 || r < 0 || r >= int(byRank.size()))
                continue;
            const int j = byRank[size_t(r)];
            if (std::find(s.to, s.to + s.count, j) == s.to + s.count)
                s.to[s.count++] = j;
        }
    }

    void tellNode(int i, float* f) const
    {
        const Stroke& s = strokes[size_t(i)];
        const float k = float(1.0 / s.size);
        for (int p = 0; p < Pts; ++p) {
            f[2 * p] = soft(double(s.px[p] * k));
            f[2 * p + 1] = soft(double(s.py[p] * k));
        }
        const double w = s.x1 - s.x0, h = s.y1 - s.y0;
        f[16] = soft(w / s.size);
        f[17] = soft(h / s.size);
        f[18] = soft(s.length / s.size);
        f[19] = log2of(float(std::max(s.own, 0.01) / s.size));
        const float bends = float(s.length / (w + h + 1e-3) * 0.5);
        f[20] = soft(double(bends));
        const double ex = double(s.px[Pts - 1]) - double(s.px[0]), ey = double(s.py[Pts - 1]) - double(s.py[0]);
        f[21] = float(std::sqrt(ex * ex + ey * ey) / (s.length + 1e-3));
        f[22] = bends > 8.0f ? 1.0f : bends * 0.125f;
        f[23] = float(s.count) * (1.0f / float(K));
    }
    void tellEdge(int i, int j, float* f) const
    {
        const Stroke& a = strokes[size_t(i)];
        const Stroke& b = strokes[size_t(j)];
        const double k = 1.0 / a.size;
        f[0] = soft((b.cx - a.cx) * k);
        f[1] = soft((b.cy - a.cy) * k);
        f[2] = soft((b.y0 - a.y0) * k);
        f[3] = soft((b.y1 - a.y1) * k);
        f[4] = soft((b.x0 - a.x1) * k);
        f[5] = soft((a.x0 - b.x1) * k);
        f[6] = log2of(float(b.size / a.size));
        f[7] = log2of(float(std::max(b.own, 0.01) / std::max(a.own, 0.01))) * 0.5f;
        const int step = b.rank - a.rank;
        f[8] = float(std::max(-FarRank, std::min(FarRank, step))) * (1.0f / float(FarRank));
        f[9] = step == 1 ? 1.0f : 0.0f;
        f[10] = step == -1 ? 1.0f : 0.0f;
        f[11] = soft(std::sqrt(apart(a, b)) * k);
    }

    // ------------------------------------------------------------------------ thinking

    /// Layers of the network for the strokes in `dirty`, and for those that hear of them
    template <typename V>
    INLINE void thinkWith(std::vector<uint8_t>& dirty)
    {
        constexpr int Step = int(sizeof(V) / sizeof(float));
        const Model::Weights& w = model->weights();
        const size_t n = strokes.size();
        for (int l = 0; l <= Layers; ++l) {
            state[l].resize(n * D);
            said[l].resize(n * M);
        }
        pair.resize(n * K * 2);
        kind.resize(n * 4);

        // What is told about each pair stays the same through the layers
        std::vector<int> place(n, -1);
        std::vector<float> told;
        size_t pairs = 0;
        for (size_t i = 0; i < n; ++i)
            pairs += dirty[i] ? size_t(strokes[i].count) : 0;
        told.reserve(pairs * M * 5 / 4 + 4096);
        const auto edges = [&](int i) INSIDE -> const float* {
            int& p = place[size_t(i)];
            const Stroke& s = strokes[size_t(i)];
            if (p < 0) {
                p = int(told.size());
                told.resize(told.size() + size_t(s.count) * M);
                for (int k = 0; k < s.count; ++k) {
                    float f[EV];
                    tellEdge(i, s.to[k], f);
                    float* e = told.data() + p + k * M;
                    std::memcpy(e, w.edgeB, sizeof(w.edgeB));
                    addMul<V, M>(w.edge, f, EV, e);
                    relu<M>(e);
                }
            }
            return told.data() + p;
        };
        const auto say = [&](int i, int l) INSIDE {
            const bool last = l == Layers;
            float h[D];
            const float* in = state[l].data() + size_t(i) * D;
            normalize(in, last ? w.gain : w.layer[l].gain, last ? w.shift : w.layer[l].shift, h);
            float* out = said[l].data() + size_t(i) * M;
            std::memset(out, 0, M * sizeof(float));
            addMul<V, M>(last ? w.other : w.layer[l].other, h, D, out);
        };

        for (size_t i = 0; i < n; ++i) {
            if (!dirty[i])
                continue;
            ++work;
            float f[NV], a[D];
            tellNode(int(i), f);
            std::memcpy(a, w.nodeAb, sizeof(a));
            addMul<V, D>(w.nodeA, f, NV, a);
            relu<D>(a);
            float* h = state[0].data() + i * D;
            std::memcpy(h, w.nodeBb, D * sizeof(float));
            addMul<V, D>(w.nodeB, a, D, h);
            say(int(i), 0);
        }
        std::vector<uint8_t> before;
        for (int l = 0; l <= Layers; ++l) {
            // Who hears of a change is changed as well
            before = dirty;
            for (size_t i = 0; i < n; ++i) {
                const Stroke& s = strokes[i];
                if (!s.alive || before[i])
                    continue;
                for (int k = 0; k < s.count; ++k) {
                    if (before[size_t(s.to[k])]) {
                        dirty[i] = 1;
                        ++work;
                        break;
                    }
                }
            }
            for (size_t i = 0; i < n; ++i) {
                if (!dirty[i])
                    continue;
                const Stroke& s = strokes[i];
                const float* old = state[l].data() + i * D;
                const float* e = edges(int(i));
                float h[D], mine[M];
                if (l == Layers) {
                    normalize(old, w.gain, w.shift, h);
                    std::memcpy(mine, w.bias, sizeof(mine));
                    addMul<V, M>(w.self, h, D, mine);
                    for (int k = 0; k < s.count; ++k) {
                        float m[M];
                        const float* other = said[l].data() + size_t(s.to[k]) * M;
                        hear<V>(mine, other, w.pair, e + k * M, m);
                        for (int q = 0; q < 2; ++q) {
                            Four a = same(0);
                            for (int c = 0; c < M; c += 4)
                                a = a + four(w.out + q * M + c) * four(m + c);
                            pair[(i * K + size_t(k)) * 2 + size_t(q)] = w.outB[q] + sum(a);
                        }
                    }
                    float a[M], o[16];
                    std::memcpy(a, w.kindAb, sizeof(a));
                    addMul<V, M>(w.kindA, h, D, a);
                    relu<M>(a);
                    std::memcpy(o, w.kindBb, sizeof(o));
                    addMul<V, 16>(w.kindB, a, M, o);
                    std::memcpy(kind.data() + i * 4, o, 4 * sizeof(float));
                    continue;
                }
                const auto& y = w.layer[l];
                normalize(old, y.gain, y.shift, h);
                std::memcpy(mine, y.bias, sizeof(mine));
                addMul<V, M>(y.self, h, D, mine);
                float heard[Heard] = {};
                std::memcpy(heard, h, sizeof(h));
                float weight[Heads] = {};
                for (int k = 0; k < s.count; ++k) {
                    float m[M];
                    const float* other = said[l].data() + size_t(s.to[k]) * M;
                    hear<V>(mine, other, y.edge, e + k * M, m);
                    for (int c = 0; c < M; c += Step)
                        put(heard + D + c, get<V>(heard + D + c) + get<V>(m + c));
                    for (int a = 0; a < Heads; ++a) {
                        // The first ones of what is said also say how much it counts
                        const float q = m[a] * m[a] + 0.001f;
                        weight[a] += q;
                        float* to = heard + D + M + a * Ear;
                        const float* from = m + a * Ear % M;
                        const V much = all<V>(q);
                        for (int c = 0; c < Ear; c += Step)
                            put(to + c, get<V>(to + c) + much * get<V>(from + c));
                    }
                }
                const float share = s.count ? 1.0f / float(s.count) : 0.0f;
                for (int c = 0; c < M; ++c)
                    heard[D + c] *= share;
                for (int a = 0; a < Heads; ++a) {
                    const float q = s.count ? 1.0f / weight[a] : 0.0f;
                    float* to = heard + D + M + a * Ear;
                    for (int c = 0; c < Ear; ++c)
                        to[c] *= q;
                }
                float u[64];
                std::memcpy(u, y.upB, sizeof(u));
                addMul<V, 64>(y.up, heard, Heard, u);
                relu<64>(u);
                float* next = state[l + 1].data() + i * D;
                for (int c = 0; c < D; ++c)
                    next[c] = old[c] + y.downB[c];
                addMul<V, D>(y.down, u, 64, next);
            }
            if (l < Layers) {
                for (size_t i = 0; i < n; ++i) {
                    if (dirty[i])
                        say(int(i), l + 1);
                }
            }
        }
    }
#ifdef WITH_AVX2
    __attribute__((target("avx2"))) void thinkWide(std::vector<uint8_t>& dirty) { thinkWith<Eight>(dirty); }
#endif
    void think(std::vector<uint8_t>& dirty)
    {
#ifdef WITH_AVX2
        static const bool wide = __builtin_cpu_supports("avx2");
        if (wide) {
            thinkWide(dirty);
            return;
        }
#endif
        thinkWith<Four>(dirty);
    }

    // ------------------------------------------------------------------------ joining

    /// Between 0 and 1, growing with the logit. Not the usual curve, which needs exp()
    static float sure(float v) { return 0.5f + 0.5f * v / (1.0f + std::fabs(v)); }

    /// How sure both strokes of a pair are together. `twice`: both look at each other
    float together(int i, int k, int what, bool& twice) const
    {
        const int j = strokes[size_t(i)].to[k];
        const Stroke& t = strokes[size_t(j)];
        const float v = sure(pair[(size_t(i) * K + size_t(k)) * 2 + size_t(what)]);
        int back = 0;
        while (back < t.count && t.to[back] != i)
            ++back;
        twice = back < t.count;
        return twice ? (v + sure(pair[(size_t(j) * K + size_t(back)) * 2 + size_t(what)])) * 0.5f : v;
    }

    struct Bond {
        float sum;
        int count;      // 0: gone
        int a, b;       // the groups
        float mean() const { return sum / float(count); }
    };
    struct End {
        int group, bond;
    };
    struct Offer {
        float v;
        int bond;
        bool operator<(const Offer& o) const { return v != o.v ? v < o.v : bond > o.bond; }
    };
    mutable std::vector<Bond> bonds;            // these are only here to keep their memory
    mutable std::vector<std::vector<End>> ends;
    mutable std::vector<End> theirs;
    mutable std::vector<Offer> offers;
    /// Joins what belongs together, the likeliest first. Two groups join if the pairs between
    /// them agree for the most part, so one mistake doesn't join two lines. `part`: strokes
    /// that hang together, by rank. Gives a number for each
    std::vector<int> join(const std::vector<int>& part, int what, std::vector<int>& index) const
    {
        const int n = int(part.size());
        for (int a = 0; a < n; ++a)
            index[size_t(part[size_t(a)])] = a;
        if (ends.size() < size_t(n))
            ends.resize(size_t(n));
        for (int a = 0; a < n; ++a)
            ends[size_t(a)].clear();
        bonds.clear();
        offers.clear();
        for (int a = 0; a < n; ++a) {
            const int i = part[size_t(a)];
            const Stroke& s = strokes[size_t(i)];
            for (int k = 0; k < s.count; ++k) {
                const int b = index[size_t(s.to[k])];
                if (b < 0)
                    continue;
                bool twice;
                const float v = together(i, k, what, twice);
                if (twice && b < a)
                    continue;  // came with the other one
                const int number = int(bonds.size());
                bonds.push_back({v, 1, a, b});
                ends[size_t(a)].push_back({b, number});
                ends[size_t(b)].push_back({a, number});
                if (v >= 0.5f)
                    offers.push_back({v, number});
            }
        }
        std::make_heap(offers.begin(), offers.end());
        std::vector<int> in(static_cast<size_t>(n));
        for (int a = 0; a < n; ++a)
            in[size_t(a)] = a;
        while (!offers.empty()) {
            std::pop_heap(offers.begin(), offers.end());
            const Offer o = offers.back();
            offers.pop_back();
            Bond& now = bonds[size_t(o.bond)];
            if (!now.count || now.mean() != o.v)
                continue;
            now.count = 0;
            // The one with fewer neighbours goes into the other
            int a = now.a, b = now.b;
            if (ends[size_t(a)].size() < ends[size_t(b)].size())
                std::swap(a, b);
            in[size_t(b)] = a;
            auto& mine = ends[size_t(a)];
            for (End& e : mine) {
                if (e.group == b) {
                    e = mine.back();
                    mine.pop_back();
                    break;
                }
            }
            theirs.clear();
            theirs.swap(ends[size_t(b)]);
            for (const End& e : theirs) {
                if (e.group == a)
                    continue;
                // What the third one has with both becomes one
                auto& others = ends[size_t(e.group)];
                size_t withA = others.size(), withB = others.size();
                for (size_t k = 0; k < others.size(); ++k) {
                    if (others[k].group == a)
                        withA = k;
                    else if (others[k].group == b)
                        withB = k;
                }
                Bond& bond = bonds[size_t(e.bond)];
                if (withA == others.size()) {
                    others[withB].group = a;
                    (bond.a == b ? bond.a : bond.b) = a;
                    mine.push_back(e);
                    continue;
                }
                const int number = others[withA].bond;
                Bond& both = bonds[size_t(number)];
                both.sum += bond.sum;
                both.count += bond.count;
                bond.count = 0;
                others[withB] = others.back();
                others.pop_back();
                if (both.mean() >= 0.5f) {
                    offers.push_back({both.mean(), number});
                    std::push_heap(offers.begin(), offers.end());
                }
            }
        }
        for (int a = 0; a < n; ++a) {
            int r = a;
            while (in[size_t(r)] != r)
                r = in[size_t(r)];
            in[size_t(a)] = r;
        }
        for (int a = 0; a < n; ++a)
            index[size_t(part[size_t(a)])] = -1;
        return in;
    }

    void describe(Line& line, std::vector<int>& index) const
    {
        // Its direction: a straight line through the middles, where larger strokes count more
        double sw = 0, sx = 0, sy = 0, x0 = 1e300, x1 = -1e300;
        for (const int i : line.strokes) {
            const Stroke& s = strokes[size_t(i)];
            sw += s.own; sx += s.own * s.cx; sy += s.own * s.cy;
            x0 = std::min(x0, s.x0);
            x1 = std::max(x1, s.x1);
        }
        sw = std::max(sw, 1e-9);
        line.x = sx / sw;
        line.y = sy / sw;
        double xx = 0, xy = 0, size = 0;
        for (const int i : line.strokes) {
            const Stroke& s = strokes[size_t(i)];
            xx += s.own * (s.cx - line.x) * (s.cx - line.x);
            xy += s.own * (s.cx - line.x) * (s.cy - line.y);
            size = std::max(size, s.size);
        }
        line.slope = 0;
        if (line.strokes.size() > 2 && xx > 0) {
            // Short ones say little about it
            const double wide = (x1 - x0) / size, trust = std::max(0.0, std::min(1.0, (wide - 2.0) / 3.0));
            line.slope = xy / xx * trust;
        }
        double top = 1e300, low = -1e300;
        for (const int i : line.strokes) {
            const Stroke& s = strokes[size_t(i)];
            for (int p = 0; p < Pts; ++p) {
                const double v = s.cy + double(s.py[p]) - line.slope * (s.cx + double(s.px[p]) - line.x);
                top = std::min(top, v);
                low = std::max(low, v);
            }
        }
        line.height = low - top;

        line.words.clear();
        if (line.kind == Ruling || line.kind == Drawing)
            return;
        const std::vector<int> in = join(line.strokes, 1, index);
        struct Part {
            double x0, x1;
            std::vector<int> strokes;
        };
        std::vector<Part> parts;
        std::vector<int> at(in.size(), -1);
        for (size_t a = 0; a < in.size(); ++a) {
            int& p = at[size_t(in[a])];
            const Stroke& s = strokes[size_t(line.strokes[a])];
            if (p < 0) {
                p = int(parts.size());
                parts.push_back({s.x0, s.x1, {}});
            }
            Part& q = parts[size_t(p)];
            q.x0 = std::min(q.x0, s.x0);
            q.x1 = std::max(q.x1, s.x1);
            q.strokes.push_back(line.strokes[a]);
        }
        std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.x0 < b.x0; });
        // Above each other can't be two words: a dot of an i, or a fraction
        std::vector<Part> apartOnes;
        for (Part& p : parts) {
            if (!apartOnes.empty()) {
                Part& q = apartOnes.back();
                const double over = q.x1 - p.x0;
                if (over > 0.4 * std::min(p.x1 - p.x0, q.x1 - q.x0) && over > 0) {
                    q.x1 = std::max(q.x1, p.x1);
                    q.strokes.insert(q.strokes.end(), p.strokes.begin(), p.strokes.end());
                    continue;
                }
            }
            apartOnes.push_back(std::move(p));
        }
        for (Part& p : apartOnes) {
            std::sort(p.strokes.begin(), p.strokes.end(), [this](int a, int b) { return strokes[size_t(a)].rank < strokes[size_t(b)].rank; });
            line.words.push_back({std::move(p.strokes)});
        }
    }

    Kind kindOf(const std::vector<int>& members) const
    {
        float sum[4] = {};
        for (const int i : members) {
            const float* k = kind.data() + size_t(i) * 4;
            float top = k[0];
            for (int c = 1; c < 4; ++c)
                top = std::max(top, k[c]);
            for (int c = 0; c < 4; ++c)
                sum[c] += std::max(-4.0f, k[c] - top);
        }
        // When in doubt, it is writing
        const float n = float(members.size()), words = std::max(sum[Writing], sum[Math]) + 1.0f * n;
        if (sum[Drawing] > words || sum[Ruling] > words)
            return sum[Drawing] > sum[Ruling] ? Drawing : Ruling;
        return sum[Math] > sum[Writing] + 0.5f * n ? Math : Writing;
    }

    void joinAll(const std::vector<uint8_t>& dirty)
    {
        const size_t n = strokes.size();
        // What hangs together by at least one likely pair is a part. Nothing else can become one
        // line, so only parts are done again that somebody left, came to or thinks differently in
        part.resize(n, -1);
        std::vector<uint8_t> again(n, 0);
        for (const int p : left)
            again[size_t(p)] = 1;
        left.clear();
        std::vector<int> fresh;
        for (const int i : byRank) {
            if (!dirty[size_t(i)])
                continue;
            if (part[size_t(i)] >= 0)
                again[size_t(part[size_t(i)])] = 1;
            const Stroke& s = strokes[size_t(i)];
            for (int k = 0; k < s.count; ++k) {
                if (part[size_t(s.to[k])] >= 0)
                    again[size_t(part[size_t(s.to[k])])] = 1;
            }
        }
        for (const int i : byRank) {
            if (part[size_t(i)] < 0 || again[size_t(part[size_t(i)])])
                fresh.push_back(i);
        }
        std::vector<int> top(n, 0);
        for (const int i : fresh)
            top[size_t(i)] = i;
        const auto root = [&top](int i) {
            while (top[size_t(i)] != i) {
                top[size_t(i)] = top[size_t(top[size_t(i)])];
                i = top[size_t(i)];
            }
            return i;
        };
        for (const int i : fresh) {
            const Stroke& s = strokes[size_t(i)];
            for (int k = 0; k < s.count; ++k) {
                const int j = s.to[k];
                bool twice;
                if (together(i, k, 0, twice) >= 0.5f) {
                    const int a = root(i), b = root(j);
                    if (a != b)
                        top[size_t(a)] = b;
                }
            }
        }
        std::vector<Line> result;
        std::vector<int> partOf;      // of each line. A part is called like one of its strokes
        for (size_t l = 0; l < lines.size(); ++l) {
            if (!again[size_t(partOfLine[l])]) {
                result.push_back(std::move(lines[l]));
                partOf.push_back(partOfLine[l]);
            }
        }
        std::vector<int> number(n, -1), index(n, -1);
        std::vector<std::vector<int>> parts;
        for (const int i : fresh) {
            const int r = root(i);
            part[size_t(i)] = r;
            int& p = number[size_t(r)];
            if (p < 0) {
                p = int(parts.size());
                parts.emplace_back();
            }
            parts[size_t(p)].push_back(i);
        }
        for (const auto& all : parts) {
            const std::vector<int> in = join(all, 0, index);
            std::vector<int> at(all.size(), -1);
            const size_t first = result.size();
            for (size_t a = 0; a < all.size(); ++a) {
                int& p = at[size_t(in[a])];
                if (p < 0) {
                    p = int(result.size());
                    result.emplace_back();
                    partOf.push_back(part[size_t(all[a])]);
                }
                result[size_t(p)].strokes.push_back(all[a]);
            }
            for (size_t l = first; l < result.size(); ++l) {
                result[l].kind = kindOf(result[l].strokes);
                describe(result[l], index);
            }
        }
        // From the first written to the last, whatever came before
        std::vector<int> sorted(result.size());
        for (size_t k = 0; k < sorted.size(); ++k)
            sorted[k] = int(k);
        std::sort(sorted.begin(), sorted.end(), [&](int a, int b) {
            return strokes[size_t(result[size_t(a)].strokes.front())].rank < strokes[size_t(result[size_t(b)].strokes.front())].rank;
        });
        lines.clear();
        partOfLine.clear();
        for (const int k : sorted) {
            lines.push_back(std::move(result[size_t(k)]));
            partOfLine.push_back(partOf[size_t(k)]);
        }
    }

    // ------------------------------------------------------------------------ changes

    bool earlier(int a, int b) const
    {
        const Stroke& s = strokes[size_t(a)];
        const Stroke& t = strokes[size_t(b)];
        if (s.order != t.order) return s.order < t.order;
        if (s.y0 != t.y0) return s.y0 < t.y0;
        if (s.x0 != t.x0) return s.x0 < t.x0;
        if (s.y1 != t.y1) return s.y1 < t.y1;
        if (s.x1 != t.x1) return s.x1 < t.x1;
        if (s.length != t.length) return s.length < t.length;
        for (int p = 0; p < Pts; ++p) {
            if (s.px[p] != t.px[p]) return s.px[p] < t.px[p];
            if (s.py[p] != t.py[p]) return s.py[p] < t.py[p];
        }
        return a < b;
    }

    void findAll()
    {
        const size_t n = strokes.size();
        settled = true;
        look.resize(n, 0);
        tell.resize(n, 0);
        // The order, and who stands beside somebody else in it now
        if (!added.empty()) {
            std::sort(added.begin(), added.end(), [this](int a, int b) { return earlier(a, b); });
            std::vector<int> all(byRank.size() + added.size());
            std::merge(byRank.begin(), byRank.end(), added.begin(), added.end(), all.begin(), [this](int a, int b) { return earlier(a, b); });
            byRank.swap(all);
        }
        std::vector<uint8_t> moved(n, 0);
        {
            // Steps to the ones around are what counts, not the number itself
            std::vector<int> old(byRank.size());
            for (size_t r = 0; r < byRank.size(); ++r)
                old[r] = strokes[size_t(byRank[r])].rank;
            std::vector<uint8_t> isNew(n, 0);
            for (const int i : added)
                isNew[size_t(i)] = 1;
            for (size_t r = 0; r + 1 < byRank.size(); ++r) {
                if (isNew[size_t(byRank[r])] || isNew[size_t(byRank[r + 1])] || old[r + 1] != old[r] + 1) {
                    for (size_t q = r >= size_t(FarRank) ? r - size_t(FarRank) : 0; q <= std::min(byRank.size() - 1, r + 1 + size_t(FarRank)); ++q)
                        moved[size_t(byRank[q])] = 1;
                }
            }
            for (size_t r = 0; r < byRank.size(); ++r)
                strokes[size_t(byRank[r])].rank = int(r);
        }
        for (const int i : byRank) {
            if (moved[size_t(i)])
                look[size_t(i)] = 1;
        }
        // Who would have a new one among their neighbours
        for (const int x : added)
            look[size_t(x)] = 1;
        std::vector<int> others;
        for (const int i : byRank) {
            if (added.size() * 4 > byRank.size())
                look[size_t(i)] = 1;  // nearly everybody
            else if (!look[size_t(i)])
                others.push_back(i);
        }
        for (const int x : added) {
            const Stroke& b = strokes[size_t(x)];
            for (const int i : others) {
                if (look[size_t(i)])
                    continue;
                const Stroke& a = strokes[size_t(i)];
                bool yes = apart(a, b) <= a.worstNear;
                for (int side = 0; side < 4 && !yes; ++side) {
                    const double d = aside(a, b, side);
                    yes = d >= 0 && d <= a.worstSide[side];
                }
                if (yes)
                    look[size_t(i)] = 1;
            }
        }
        const size_t many = added.size();
        if (cells.isEmpty() || many * 4 > byRank.size() || byRank.size() > 2 * cellsFor)
            makeCells();
        else
            for (const int i : added)
                toCells(i);
        added.clear();
        std::vector<uint8_t> grown(n, 0);
        for (const int i : byRank) {
            if (!look[size_t(i)])
                continue;
            const double before = strokes[size_t(i)].size;
            const bool fresh = strokes[size_t(i)].count < 0;
            findNeighbours(i);
            grown[size_t(i)] = fresh || strokes[size_t(i)].size != before;
            tell[size_t(i)] = 1;
            look[size_t(i)] = 0;
        }
        for (const int i : byRank) {
            const Stroke& s = strokes[size_t(i)];
            for (int k = 0; k < s.count && !tell[size_t(i)]; ++k)
                tell[size_t(i)] = grown[size_t(s.to[k])];
        }
    }
};

// ---------------------------------------------------------------------------- outside

InkLines::InkLines(std::shared_ptr<const Model> model) : d(new Private) { d->model = std::move(model); }
InkLines::~InkLines() = default;

int InkLines::add(const Point* points, size_t count, double order)
{
    Private::Stroke s;
    constexpr double Limit = 1e9;
    std::vector<Point> p;
    p.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        // Comparisons with "not a number" are false
        if (points[i].x >= -Limit && points[i].x <= Limit && points[i].y >= -Limit && points[i].y <= Limit)
            p.push_back(points[i]);
    }
    if (p.empty())
        return -1;
    s.x0 = s.x1 = p[0].x;
    s.y0 = s.y1 = p[0].y;
    std::vector<double> way(p.size(), 0.0);
    for (size_t i = 1; i < p.size(); ++i) {
        s.x0 = std::min(s.x0, p[i].x); s.x1 = std::max(s.x1, p[i].x);
        s.y0 = std::min(s.y0, p[i].y); s.y1 = std::max(s.y1, p[i].y);
        const double u = p[i].x - p[i - 1].x, v = p[i].y - p[i - 1].y;
        way[i] = way[i - 1] + std::sqrt(u * u + v * v);
    }
    s.length = way.back();
    s.cx = (s.x0 + s.x1) * 0.5;
    s.cy = (s.y0 + s.y1) * 0.5;
    s.own = std::max(s.y1 - s.y0, 0.35 * (s.x1 - s.x0));
    s.order = order >= -1e300 && order <= 1e300 ? order : 0.0;
    size_t i = 0;
    for (int k = 0; k < Pts; ++k) {
        const double want = s.length * double(k) / double(Pts - 1);
        while (i + 1 < p.size() && way[i + 1] < want)
            ++i;
        double x = p[i].x, y = p[i].y;
        if (i + 1 < p.size() && way[i + 1] > way[i]) {
            const double t = std::min(1.0, (want - way[i]) / (way[i + 1] - way[i]));
            x += (p[i + 1].x - x) * t;
            y += (p[i + 1].y - y) * t;
        }
        s.px[k] = float(x - s.cx);
        s.py[k] = float(y - s.cy);
    }
    s.alive = true;
    s.count = -1;
    s.rank = -1;
    int id;
    if (!d->unused.empty()) {
        id = d->unused.back();
        d->unused.pop_back();
        d->strokes[size_t(id)] = s;
    } else {
        id = int(d->strokes.size());
        d->strokes.push_back(s);
    }
    if (size_t(id) < d->part.size())
        d->part[size_t(id)] = -1;
    d->added.push_back(id);
    d->changed = true;
    d->settled = false;
    return id;
}

void InkLines::remove(int id)
{
    if (id < 0 || size_t(id) >= d->strokes.size() || !d->strokes[size_t(id)].alive)
        return;
    Private::Stroke& s = d->strokes[size_t(id)];
    d->changed = true;
    d->settled = false;
    const auto fresh = std::find(d->added.begin(), d->added.end(), id);
    if (fresh != d->added.end()) {
        d->added.erase(fresh);
    } else {
        d->fromCells(id);
        // The ranks are made new in findAll(), which sees the hole in them
        d->byRank.erase(std::lower_bound(d->byRank.begin(), d->byRank.end(), s.rank, [this](int i, int rank) { return d->strokes[size_t(i)].rank < rank; }));
        d->look.resize(d->strokes.size(), 0);
        for (const int i : d->byRank) {
            Private::Stroke& t = d->strokes[size_t(i)];
            if (std::find(t.to, t.to + std::max(0, t.count), id) != t.to + std::max(0, t.count))
                d->look[size_t(i)] = 1;
        }
        if (size_t(id) < d->part.size() && d->part[size_t(id)] >= 0)
            d->left.push_back(d->part[size_t(id)]);
    }
    s.alive = false;
    s.count = 0;
    d->unused.push_back(id);
}

void InkLines::clear()
{
    auto model = std::move(d->model);
    d.reset(new Private);
    d->model = std::move(model);
}

size_t InkLines::size() const { return d->byRank.size() + d->added.size(); }
size_t InkLines::lastWork() const { return d->work; }

uint64_t InkLines::fingerprint() const
{
    uint64_t h = 0xcbf29ce484222325ull;
    const auto take = [&h](float v) {
        uint32_t bits;
        std::memcpy(&bits, &v, 4);
        if (bits == 0x80000000u)
            bits = 0;  // minus zero is zero
        for (int k = 0; k < 4; ++k)
            h = (h ^ (bits >> (8 * k) & 255u)) * 0x100000001b3ull;
    };
    for (const int i : d->byRank) {
        for (int k = 0; k < 2 * d->strokes[size_t(i)].count; ++k)
            take(d->pair[size_t(i) * K * 2 + size_t(k)]);
        for (int k = 0; k < 4; ++k)
            take(d->kind[size_t(i) * 4 + size_t(k)]);
    }
    return h;
}

const std::vector<InkLines::Line>& InkLines::lines()
{
    if (!d->changed || !d->model)
        return d->lines;
    d->changed = false;
    d->work = 0;
    d->findAll();
    std::vector<uint8_t> dirty(d->strokes.size(), 0);
    dirty.swap(d->tell);
    d->think(dirty);
    d->joinAll(dirty);
    return d->lines;
}

int InkLines::features(int stroke, float* node, int* neighbours, float* edges)
{
    if (!d->settled)
        d->findAll();
    const auto& s = d->strokes[size_t(stroke)];
    d->tellNode(stroke, node);
    for (int k = 0; k < s.count; ++k) {
        neighbours[k] = s.to[k];
        d->tellEdge(stroke, s.to[k], edges + k * EdgeValues);
    }
    return s.count;
}
