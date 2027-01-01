#include "LinePicture.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

constexpr double kPen = 1.6;     // pixels
constexpr double kPad = 3;       // pixels without ink at the edges
constexpr double kCore = 0.2;    // above and below the small letters is that part of the ink each
constexpr double kWidest = 24;   // in heights. A longer line is read in parts

struct Span {
    double from = std::numeric_limits<double>::max(), to = std::numeric_limits<double>::lowest();
    void add(double value)
    {
        from = std::min(from, value);
        to = std::max(to, value);
    }
    double size() const { return to - from; }
};

/// How much ink there is at each height
class Heights
{
public:
    explicit Heights(const std::vector<LinePicture::Stroke>& line)
    {
        for (const auto& stroke : line) {
            for (const auto& point : stroke) {
                m_all.add(point.y);
            }
        }
        m_step = std::max(m_all.size() / kSteps, 1e-9);
        for (const auto& stroke : line) {
            if (stroke.size() == 1) {
                add(stroke[0].y, m_step);
            }
            for (size_t i = 1; i < stroke.size(); ++i) {
                const auto& a = stroke[i - 1];
                const auto& b = stroke[i];
                const double length = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
                const int parts = 1 + int(std::min(std::abs(b.y - a.y) / m_step, double(kSteps)));
                for (int k = 0; k < parts; ++k) {
                    add(a.y + (b.y - a.y) * (k + 0.5) / parts, length / parts);
                }
            }
        }
    }
    const Span& all() const { return m_all; }
    /// Above this is that part of the ink
    double at(double part) const
    {
        double left = part * m_sum;
        for (int i = 0; i < kSteps; ++i) {
            if (left <= m_ink[i]) {
                return m_all.from + m_step * (i + (m_ink[i] > 0 ? left / m_ink[i] : 0));
            }
            left -= m_ink[i];
        }
        return m_all.to;
    }

private:
    static constexpr int kSteps = 512;
    void add(double y, double ink)
    {
        m_ink[std::clamp(int((y - m_all.from) / m_step), 0, kSteps - 1)] += ink;
        m_sum += ink;
    }
    Span m_all;
    double m_step = 1, m_sum = 0;
    double m_ink[kSteps] = {};
};

/// Cuts the line at its widest gaps until no part is wider than @p widest
void cut(std::vector<std::pair<Span, size_t>> strokes, double widest, double least, std::vector<std::vector<size_t>>& parts)
{
    double end = strokes.front().first.to, best = least;
    size_t at = 0;
    Span all = strokes.front().first;
    for (size_t i = 1; i < strokes.size(); ++i) {
        const double gap = strokes[i].first.from - end;
        if (gap > best) {
            best = gap;
            at = i;
        }
        end = std::max(end, strokes[i].first.to);
        all.add(strokes[i].first.to);
    }
    if (at == 0 || all.size() <= widest) {
        std::vector<size_t> part;
        for (const auto& stroke : strokes) {
            part.push_back(stroke.second);
        }
        std::sort(part.begin(), part.end());
        parts.push_back(part);
        return;
    }
    cut({strokes.begin(), strokes.begin() + long(at)}, widest, least, parts);
    cut({strokes.begin() + long(at), strokes.end()}, widest, least, parts);
}

/// A line with round ends. What is nearer to it than half the pen is ink
void draw(LinePicture& picture, double ax, double ay, double bx, double by)
{
    const double reach = (kPen + 1) / 2;
    const int x0 = std::max(0, int(std::floor(std::min(ax, bx) - reach))), x1 = std::min(picture.width - 1, int(std::ceil(std::max(ax, bx) + reach)));
    const int y0 = std::max(0, int(std::floor(std::min(ay, by) - reach))), y1 = std::min(LinePicture::kHeight - 1, int(std::ceil(std::max(ay, by) + reach)));
    const double dx = bx - ax, dy = by - ay, length = dx * dx + dy * dy;
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const double px = x + 0.5 - ax, py = y + 0.5 - ay;
            const double t = length > 0 ? std::clamp((px * dx + py * dy) / length, 0.0, 1.0) : 0;
            const double ex = px - t * dx, ey = py - t * dy;
            const double ink = std::min(1.0, reach - std::sqrt(ex * ex + ey * ey));
            float& pixel = picture.ink[size_t(y) * size_t(picture.width) + size_t(x)];
            pixel = std::max(pixel, float(ink));
        }
    }
}

} // namespace

LinePicture::Small LinePicture::smallLetters(const std::vector<Stroke>& line)
{
    const Heights heights(line);
    return {heights.at(kCore), heights.at(1 - kCore)};
}

std::vector<LinePicture> LinePicture::of(const std::vector<Stroke>& line, double reach)
{
    std::vector<std::pair<Span, size_t>> strokes;
    for (size_t i = 0; i < line.size(); ++i) {
        Span span;
        for (const Point& point : line[i]) {
            span.add(point.x);
        }
        if (!line[i].empty()) {
            strokes.push_back({span, i});
        }
    }
    if (strokes.empty()) {
        return {};
    }
    std::sort(strokes.begin(), strokes.end(), [](const auto& a, const auto& b) {
        return a.first.from != b.first.from ? a.first.from < b.first.from : a.second < b.second;
    });

    const double height = smallLetters(line).height() * (1 + 2 * reach);
    std::vector<std::vector<size_t>> parts;
    cut(strokes, kWidest * height, 0.15 * height, parts);

    std::vector<LinePicture> pictures;
    for (const std::vector<size_t>& part : parts) {
        std::vector<Stroke> own;
        Span width;
        for (const size_t i : part) {
            own.push_back(line[i]);
            for (const Point& point : line[i]) {
                width.add(point.x);
            }
        }
        const Heights heights(own);
        const Small small{heights.at(kCore), heights.at(1 - kCore)};
        const double beyond = small.height() * reach;
        double top = std::max(heights.all().from, small.top - beyond), bottom = std::min(heights.all().to, small.bottom + beyond);
        if (bottom - top < 0.03 * width.size()) {  // only a dash
            const double middle = (top + bottom) / 2;
            top = middle - width.size();
            bottom = middle + width.size();
        }

        LinePicture picture;
        picture.strokes.assign(part.begin(), part.end());
        picture.scale = std::min((kHeight - 2 * kPad) / std::max(bottom - top, 1e-6), 60.0);
        constexpr double kSide = kPad + 3;
        picture.width = int(std::clamp(std::floor(width.size() * picture.scale + 0.5) + 2 * kSide, 16.0, 4096.0));
        picture.left = width.from - kSide / picture.scale;
        picture.ink.assign(size_t(picture.width) * kHeight, 0.f);
        for (const Stroke& stroke : own) {
            const auto x = [&](const Point& p) { return (p.x - picture.left) * picture.scale; };
            const auto y = [&](const Point& p) { return (p.y - top) * picture.scale + kPad; };
            if (stroke.size() == 1) {
                draw(picture, x(stroke[0]), y(stroke[0]), x(stroke[0]), y(stroke[0]));
            }
            for (size_t i = 1; i < stroke.size(); ++i) {
                draw(picture, x(stroke[i - 1]), y(stroke[i - 1]), x(stroke[i]), y(stroke[i]));
            }
        }
        pictures.push_back(std::move(picture));
    }
    return pictures;
}
