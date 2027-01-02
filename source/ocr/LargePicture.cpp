#include "LargePicture.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

constexpr int kWidest = 1792, kHighest = 1792;  // pixels. What is larger is drawn smaller

struct Box {
    double left = std::numeric_limits<double>::max(), right = std::numeric_limits<double>::lowest(), top = left, bottom = right;
    void add(const LinePicture::Point& p)
    {
        left = std::min(left, p.x);
        right = std::max(right, p.x);
        top = std::min(top, p.y);
        bottom = std::max(bottom, p.y);
    }
};

/// A line with round ends, darkest where it was darkest
void draw(LargePicture& picture, double ax, double ay, double bx, double by, double pen)
{
    const double reach = (pen + 1) / 2;
    const int x0 = std::max(0, int(std::floor(std::min(ax, bx) - reach))), x1 = std::min(picture.width - 1, int(std::ceil(std::max(ax, bx) + reach)));
    const int y0 = std::max(0, int(std::floor(std::min(ay, by) - reach))), y1 = std::min(picture.height - 1, int(std::ceil(std::max(ay, by) + reach)));
    const double dx = bx - ax, dy = by - ay, length = dx * dx + dy * dy;
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const double px = x + 0.5 - ax, py = y + 0.5 - ay;
            const double t = length > 0 ? std::clamp((px * dx + py * dy) / length, 0.0, 1.0) : 0;
            const double ex = px - t * dx, ey = py - t * dy;
            const double ink = std::clamp(reach - std::sqrt(ex * ex + ey * ey), 0.0, 1.0);
            uint8_t& pixel = picture.gray[size_t(y) * size_t(picture.width) + size_t(x)];
            pixel = std::min(pixel, uint8_t(255.5 - 255 * ink));
        }
    }
}

} // namespace

LargePicture LargePicture::of(const std::vector<std::vector<LinePicture::Stroke>>& lines, double letters)
{
    struct Placed {
        const std::vector<LinePicture::Stroke>* line;
        double scale, x, y;
    };
    std::vector<Placed> all;
    double width = 0, height = 0;
    for (const auto& line : lines) {
        Box box;
        size_t points = 0;
        for (const auto& stroke : line) {
            for (const auto& point : stroke) {
                box.add(point);
                ++points;
            }
        }
        if (points == 0) {
            continue;
        }
        // A dash has no small letters, a single tall sign hardly
        const LinePicture::Small small = LinePicture::smallLetters(line);
        const double least = std::max({0.02 * (box.right - box.left), 0.15 * (box.bottom - box.top), 1e-3});
        const double scale = letters / std::max(small.height(), least);
        height += all.empty() ? 0 : 0.9 * letters;
        all.push_back({&line, scale, -box.left * scale, height - box.top * scale});
        width = std::max(width, (box.right - box.left) * scale);
        height += (box.bottom - box.top) * scale;
    }
    LargePicture picture;
    if (all.empty()) {
        return picture;
    }
    const double edge = 0.8 * letters;
    const double fit = std::min({1.0, (kWidest - 2 * edge) / std::max(width, 1e-3), (kHighest - 2 * edge) / std::max(height, 1e-3)});
    const auto patches = [edge](double size) { return std::max(1, int(std::ceil((size + 2 * edge) / kPatch))) * kPatch; };
    picture.width = patches(width * fit);
    picture.height = patches(height * fit);
    picture.gray.assign(size_t(picture.width) * size_t(picture.height), 255);
    const double left = (picture.width - width * fit) / 2, top = (picture.height - height * fit) / 2;
    const double pen = std::max(1.0, letters * 0.14 * fit);
    for (const Placed& placed : all) {
        const auto x = [&](const LinePicture::Point& p) { return left + (p.x * placed.scale + placed.x) * fit; };
        const auto y = [&](const LinePicture::Point& p) { return top + (p.y * placed.scale + placed.y) * fit; };
        for (const auto& stroke : *placed.line) {
            if (stroke.size() == 1) {
                draw(picture, x(stroke[0]), y(stroke[0]), x(stroke[0]), y(stroke[0]), pen);
            }
            for (size_t i = 1; i < stroke.size(); ++i) {
                draw(picture, x(stroke[i - 1]), y(stroke[i - 1]), x(stroke[i]), y(stroke[i]), pen);
            }
        }
    }
    return picture;
}
