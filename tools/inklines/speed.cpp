// speed.cpp <weights.bin> <strokes from "train.py export"> : how long a full page takes, and one more stroke on it.
// The fingerprint at the end has to be the same on every processor
#include "../../source/ocr/InkLines.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

int main(int argc, char** argv)
{
    std::ifstream f(argv[1], std::ios::binary);
    const std::vector<char> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const auto model = InkLines::Model::read(b.data(), b.size());
    if (!model || argc < 3)
        return 1;
    std::vector<std::vector<InkLines::Point>> ink;
    std::ifstream pages(argv[2]);
    for (std::string line; std::getline(pages, line);) {
        std::istringstream in(line);
        ink.emplace_back();
        for (InkLines::Point p; in >> p.x >> p.y;)
            ink.back().push_back(p);
    }
    const int n = int(ink.size());
    const auto ms = [](auto t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); };
    std::vector<double> all, one, other;
    double work[2] = {0, 0};
    unsigned long long print = 0;
    for (int r = 0; r < 7; ++r) {
        InkLines w(model);
        for (int i = 0; i < n; ++i)
            w.add(ink[size_t(i)].data(), ink[size_t(i)].size(), i);
        auto t = std::chrono::steady_clock::now();
        if (w.lines().empty())
            return 1;
        all.push_back(ms(t));
        print = w.fingerprint();
        for (int k = 0; k < 20; ++k) {
            // Writing goes on where it was, or something is added elsewhere
            const bool on = k % 2;
            auto p = ink[size_t(on ? n - 1 - k : (k * 997 + r * 131) % n)];
            for (auto& q : p)
                q.x += 9, q.y += 3;
            t = std::chrono::steady_clock::now();
            const int id = w.add(p.data(), p.size(), n + k);
            w.lines();
            (on ? one : other).push_back(ms(t));
            work[on] += double(w.lastWork()) / 70;
            w.remove(id);
            w.lines();
        }
    }
    for (auto* v : {&all, &one, &other})
        std::sort(v->begin(), v->end());
    printf("%d strokes: %.1f ms. One more: %.2f ms (slowest %.2f, %.0f looked at). One elsewhere: %.2f ms (slowest %.2f, %.0f looked at). %016llx\n", n, all[all.size() / 2],
           one[one.size() / 2], one.back(), work[1], other[other.size() / 2], other.back(), work[0], print);
}
