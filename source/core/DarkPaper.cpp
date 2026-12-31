// ============================================================================
// DarkPaper - Implementation
// ============================================================================

#include "DarkPaper.h"

#include "Page.h"

#include <algorithm>
#include <cmath>

namespace {

/// White paper in the dark. Black would be hard on the eyes beside white ink, and around the
/// pages it is a little darker than this.
constexpr qreal kDarkest = 0.165;

bool isLight(const QColor& paper) { return paper.isValid() && paper.alpha() > 0 && paper.lightness() >= 128; }

/// Another lightness (HSL) with the same tint. The saturation would make it much
/// stronger: near white and near black it says little.
QColor withLightness(const QColor& color, qreal lightness)
{
    const QColor rgb = color.toRgb();
    const qreal high = std::max({rgb.redF(), rgb.greenF(), rgb.blueF()});
    const qreal low = std::min({rgb.redF(), rgb.greenF(), rgb.blueF()});
    const qreal room = 1.0 - std::abs(2.0 * lightness - 1.0);
    const qreal strength = room > 0.0 ? std::min(1.0, (high - low) / room) : 0.0;
    return QColor::fromHslF(std::max<qreal>(0.0, color.hslHueF()), strength, lightness, color.alphaF());
}

qreal lightnessOf(const QColor& color) { return color.lightnessF(); }

} // namespace

QColor DarkPaper::turned(const QColor& color)
{
    if (!color.isValid()) {
        return color;
    }
    // The same amount on all three keeps the hue and the strength. In whole numbers, so
    // that nothing is lost by rounding.
    const QColor c = color.toRgb();
    const int by = 255 - std::max({c.red(), c.green(), c.blue()}) - std::min({c.red(), c.green(), c.blue()});
    return QColor(c.red() + by, c.green() + by, c.blue() + by, c.alpha());
}

QColor DarkPaper::ink(const QColor& color)
{
    if (!color.isValid() || color.alpha() == 255) {
        return turned(color);
    }
    const qreal bright = 0.299 * color.redF() + 0.587 * color.greenF() + 0.114 * color.blueF();
    const qreal alpha = color.alphaF();
    QColor shown = color;
    shown.setAlpha(qRound(255.0 * alpha * (1.0 - 0.9 * (1.0 - alpha) * bright)));
    return shown;
}

QColor DarkPaper::ground(const QColor& color)
{
    const QColor dark = turned(color);
    return dark.isValid() && lightnessOf(dark) < kDarkest ? withLightness(dark, kDarkest) : dark;
}

QColor DarkPaper::paper(const QColor& color)
{
    return isLight(color) ? withLightness(color, kDarkest + 0.35 * (1.0 - lightnessOf(color))) : color;
}

QColor DarkPaper::lines(const QColor& color)
{
    return color.isValid() ? withLightness(color, kDarkest + 0.75 * (1.0 - lightnessOf(color))) : color;
}

PaperLook PaperLook::ofPaper(const QColor& paper, DarkMode mode)
{
    const bool light = isLight(paper);
    return {!light || mode.paper, light && mode.paper};
}

PaperLook PaperLook::of(const Page& page, DarkMode mode)
{
    if (page.backgroundType == Page::BackgroundType::PDF) {
        PaperLook look = ofPdf(mode);
        look.turned &= !page.inkForDark;
        return look;
    }
    if (page.backgroundType == Page::BackgroundType::Custom && !page.customBackground.isNull()) {
        return {};  // a picture, shown as it is
    }
    return ofPaper(page.backgroundColor, mode);
}
