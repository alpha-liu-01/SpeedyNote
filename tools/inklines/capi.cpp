// capi.cpp : InkLines for the training scripts (ctypes). Built by build.sh
#include "../../source/ocr/InkLines.h"
#include <chrono>
#include <cstring>

static std::shared_ptr<const InkLines::Model> model;

static void fill(InkLines& ink, int n, const int* from, const double* xy, const double* order)
{
    for (int i = 0; i < n; ++i)
        ink.add(reinterpret_cast<const InkLines::Point*>(xy) + from[i], size_t(from[i + 1] - from[i]), order[i]);
}

extern "C" {
int weights(const void* data, size_t bytes)
{
    auto m = InkLines::Model::read(data, bytes);
    if (!m)
        return 0;
    model = m;
    return 1;
}
// What the network sees. Neighbours that don't exist are -1. Strokes have to have usable points
void features(int n, const int* from, const double* xy, const double* order, float* node, int* to, float* edge)
{
    InkLines ink(nullptr);
    fill(ink, n, from, xy, order);
    constexpr int K = InkLines::MaxNeighbours;
    for (int i = 0; i < n; ++i) {
        for (int k = ink.features(i, node + i * InkLines::NodeValues, to + i * K, edge + i * K * InkLines::EdgeValues); k < K; ++k)
            to[i * K + k] = -1;
    }
}
// Line, kind and word of each stroke, and slope, x, y, height of each line. Gives the milliseconds
double lines(int n, const int* from, const double* xy, const double* order, int* line, int* kind, int* word, double* about)
{
    const auto t = std::chrono::steady_clock::now();
    InkLines ink(model);
    fill(ink, n, from, xy, order);
    const auto& all = ink.lines();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
    int words = 0;
    for (size_t l = 0; l < all.size(); ++l) {
        for (const int i : all[l].strokes) {
            line[i] = int(l);
            kind[i] = all[l].kind;
            word[i] = -1;
        }
        for (const auto& w : all[l].words) {
            for (const int i : w.strokes)
                word[i] = words;
            ++words;
        }
        const double a[4] = {all[l].slope, all[l].x, all[l].y, all[l].height};
        std::memcpy(about + 4 * l, a, sizeof(a));
    }
    return ms;
}
}
