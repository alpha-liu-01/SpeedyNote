// ============================================================================
// ToolState, ToolChoice - Implementation
// ============================================================================

#include "ToolState.h"
#include "../core/DarkPaper.h"
#include "../theme/ThemeManager.h"

#include "Settings.h"

#include <QColor>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPalette>

#include <algorithm>

namespace {

constexpr int kClassic = 3;  // presets SpeedyNote 1.x has of each

// Where a kit is stored. A preset's number, from 1, follows its name.
struct Place {
    QString color;
    QString width;
    QString minWidth;
    QString pickedColor;
    QString pickedWidth;
};

const Place& place(Kit kit)
{
    static const std::array<Place, kKits> places = {{
        {QStringLiteral("pen/color"), QStringLiteral("pen/thickness"), QStringLiteral("pen/minWidth"),
         QStringLiteral("pen/selectedColor"), QStringLiteral("pen/selectedThickness")},
        {QStringLiteral("marker/color"), QStringLiteral("marker/thickness"), {},
         QStringLiteral("marker/selectedColor"), QStringLiteral("marker/selectedThickness")},
        {QStringLiteral("marker/color"), {}, {}, QStringLiteral("highlighter/selectedColor"), {}},
        {{}, QStringLiteral("eraser/whole/size"), {}, {}, QStringLiteral("eraser/whole/selectedSize")},
        {{}, QStringLiteral("eraser/partial/size"), {}, {}, QStringLiteral("eraser/partial/selectedSize")},
        {QStringLiteral("laser/color"), {}, {}, QStringLiteral("laser/selectedColor"), {}},
    }};
    return places[int(kit)];
}

Setting<QColor> colorSetting(Kit kit, int index)
{
    return {place(kit).color + QString::number(index + 1)};
}

Setting<double> numberSetting(const QString& name, int index)
{
    return {name + QString::number(index + 1)};
}

Setting<int> countSetting(const QString& name)
{
    return {name + QStringLiteral("Count"), kClassic};
}

const Setting<int> kEraserMode{QStringLiteral("eraser/eraserMode"), 0};
// 1: whole 0 and lasso 1, one set of sizes. 2: partial is 1, lasso 2. 3: sizes for each.
const Setting<int> kEraserVersion{QStringLiteral("eraser/eraserModeVersion"), 1};
const Setting<QString> kHighlightStyle{QStringLiteral("highlighter/autoHighlight"), QStringLiteral("1")};
const Setting<int> kHighlightStyleNumber{QStringLiteral("highlighter/autoHighlight"), 1};
const Setting<bool> kHighlightOnRelease{QStringLiteral("highlighter/highlightOnRelease"), true};
const Setting<int> kHighlighterMode{QStringLiteral("highlighter/selectionSource"), 0};
const Setting<double> kOldMinWidth{QStringLiteral("tools/minStrokeWidth"), 0.3};  // once for all pens
const Setting<QString> kFavorites{QStringLiteral("tools/favorites")};
const Setting<int> kPickedFavorite{QStringLiteral("tools/pickedFavorite"), -1};

// Colours are as they look on such a page: "light" or "dark". Older versions had one for both.
const Setting<QString> kPensFor{QStringLiteral("tools/colorsFor")};

QList<QColor> defaultColors(Kit kit, bool dark)
{
    if (kit == Kit::Marker) {
        return {QColor(0xFF, 0xAA, 0xAA), QColor(0xFF, 0xFF, 0x00), QColor(0xAA, 0xAA, 0xFF)};
    }
    if (kit == Kit::Laser) {
        return {QColor(0xFF, 0x20, 0x20), QColor(0x00, 0xC8, 0x53), QColor(0x29, 0x79, 0xFF)};
    }
    if (kit != Kit::Pen) {
        return {};
    }
    return dark ? QList<QColor>{QColor(0xFF, 0x77, 0x55), QColor(0x66, 0xCC, 0xFF), QColor(0xFF, 0xFF, 0xFF)}
                : QList<QColor>{QColor(0xFF, 0x00, 0x00), QColor(0x00, 0x00, 0xFF), QColor(0x00, 0x00, 0x00)};
}

QList<qreal> defaultWidths(Kit kit)
{
    switch (kit) {
    case Kit::Pen:
        return {2.0, 5.0, 10.0};
    case Kit::Marker:
        return {8.0, 16.0, 32.0};
    case Kit::WholeEraser:
        return {5.0, 15.0, 40.0};
    case Kit::PartialEraser:
        return {8.0, 15.0, 25.0};  // large enough to cut a stroke cleanly
    case Kit::Highlighter:
    case Kit::Laser:
        break;
    }
    return {};
}

constexpr std::array<Kit, kKits> kAll = {Kit::Pen, Kit::Marker, Kit::Highlighter, Kit::WholeEraser,
                                         Kit::PartialEraser, Kit::Laser};
constexpr const char* kKitNames[kKits] = {"pen", "marker", "highlighter", "eraser", "partialEraser", "laser"};

} // namespace

// ============================================================================
// ToolState
// ============================================================================

ToolState& ToolState::instance()
{
    static ToolState* const state = new ToolState;
    return *state;
}

ToolState::ToolState()
{
    load();
}

std::optional<Kit> ToolState::kitFor(ToolType tool, EraserMode mode)
{
    switch (tool) {
    case ToolType::Pen:
        return Kit::Pen;
    case ToolType::Marker:
        return Kit::Marker;
    case ToolType::Highlighter:
        return Kit::Highlighter;
    case ToolType::Eraser:
        // The lassos have no size
        return mode == EraserMode::Normal    ? std::optional(Kit::WholeEraser)
               : mode == EraserMode::Partial ? std::optional(Kit::PartialEraser)
                                             : std::nullopt;
    case ToolType::Laser:
        return Kit::Laser;
    default:
        return std::nullopt;
    }
}

ToolState::Width ToolState::allowed(Kit kit, const Width& width)
{
    if (kit == Kit::WholeEraser || kit == Kit::PartialEraser) {
        return {qBound(kMinEraser, width.width, kMaxEraser), 0};
    }
    return {width.width, kit == Kit::Pen ? qBound(0.0, width.min, width.width) : 0.0};
}

void ToolState::load()
{
    migrateEraser();
    lookWhatPensAreFor();
    const double oldMinWidth = Settings::get(kOldMinWidth);
    for (Kit kit : kAll) {
        const Place& where = place(kit);
        QList<QColor>& colors = m_colors[int(kit)];
        colors = kit == colorKit(kit) ? defaultColors(kit, m_pensForDark) : QList<QColor>();
        if (!colors.isEmpty()) {
            const int count = qMax(1, Settings::get(countSetting(where.color)));
            const QColor extra = colors.last();
            colors.resize(count, extra);
            for (int i = 0; i < count; ++i) {
                const QColor stored = Settings::get(colorSetting(kit, i), colors[i]);
                colors[i] = stored.isValid() ? stored : colors[i];
            }
        }

        QList<Width>& widths = m_widths[int(kit)];
        widths.clear();
        const QList<qreal> usual = defaultWidths(kit);
        if (!usual.isEmpty()) {
            const int count = qMax(1, Settings::get(countSetting(where.width)));
            for (int i = 0; i < count; ++i) {
                Width width;
                width.width = Settings::get(numberSetting(where.width, i), usual[qMin(i, int(usual.size()) - 1)]);
                if (kit == Kit::Pen) {
                    width.min = Settings::get(numberSetting(where.minWidth, i), oldMinWidth);
                }
                widths.append(allowed(kit, width));
            }
        }

        const bool eraser = kit == Kit::WholeEraser || kit == Kit::PartialEraser;
        m_last.color[int(kit)] = where.pickedColor.isEmpty()
            ? 0 : Settings::get(Setting<int>{where.pickedColor, kit == Kit::Pen ? 2 : 0});
        m_last.width[int(kit)] = where.pickedWidth.isEmpty()
            ? 0 : Settings::get(Setting<int>{where.pickedWidth, eraser ? 1 : 0});
    }

    m_eraserMode = EraserMode(qBound(0, Settings::get(kEraserMode), int(EraserMode::LassoPartial)));

    // It was on or off once, and later a style with 0 for off
    const QString style = Settings::get(kHighlightStyle);
    m_highlightStyle = style == QLatin1String("true")
        ? HighlightStyle::Cover
        : HighlightStyle(qBound(0, style.toInt(), int(HighlightStyle::DottedUnderline)));
    m_highlightOnRelease = Settings::get(kHighlightOnRelease, m_highlightStyle != HighlightStyle::None);
    if (m_highlightStyle == HighlightStyle::None) {
        m_highlightStyle = HighlightStyle::Cover;
    }
    m_highlighterMode = Settings::get(kHighlighterMode) == 1 ? HighlighterMode::Ocr : HighlighterMode::Pdf;

    m_favorites.clear();
    const QJsonArray favorites = QJsonDocument::fromJson(Settings::get(kFavorites).toUtf8()).array();
    for (const QJsonValue& value : favorites) {
        const QJsonObject stored = value.toObject();
        const QString name = stored.value(QLatin1String("tool")).toString();
        const auto known = std::find_if(kAll.begin(), kAll.end(),
                                        [&](Kit kit) { return name == QLatin1String(kKitNames[int(kit)]); });
        if (known != kAll.end()) {
            m_favorites.append({*known, QColor(stored.value(QLatin1String("color")).toString()),
                                stored.value(QLatin1String("width")).toDouble(),
                                stored.value(QLatin1String("minWidth")).toDouble()});
        }
    }
    m_last.ownColor.fill({});
    m_last.ownWidth.fill({});
    m_last.favorite = qMin(Settings::get(kPickedFavorite), int(m_favorites.size()) - 1);
    emit changed();
}

void ToolState::migrateEraser()
{
    const int version = Settings::get(kEraserVersion);
    if (version >= 3) {
        return;
    }
    const Settings::Together together;
    // The one set of sizes there was belongs to the whole-stroke eraser
    const Place& whole = place(Kit::WholeEraser);
    for (int i = 0; i < kClassic; ++i) {
        const Setting<double> old = numberSetting(QStringLiteral("eraser/size"), i);
        if (Settings::has(old)) {
            Settings::set(numberSetting(whole.width, i), Settings::get(old));
        }
    }
    const Setting<int> oldPicked{QStringLiteral("eraser/selectedSize")};
    if (Settings::has(oldPicked)) {
        Settings::set(Setting<int>{whole.pickedWidth}, Settings::get(oldPicked));
    }
    if (version < 2 && Settings::get(kEraserMode) == 1) {
        Settings::set(kEraserMode, int(EraserMode::Lasso));
    }
    Settings::set(kEraserVersion, 3);
}

/// Whoever had a dark app until now chose the colours for that, or for the paper they had chosen.
void ToolState::lookWhatPensAreFor()
{
    if (!Settings::has(kPensFor)) {
        const QColor paper(Settings::get(Option::paperColor));
        const bool dark = Settings::has(Option::paperColor) && paper.isValid() ? paper.lightnessF() < 0.5
                                                                               : ThemeManager::instance().isDark();
        Settings::set(kPensFor, dark ? QStringLiteral("dark") : QStringLiteral("light"));
    }
    m_pensForDark = Settings::get(kPensFor) == QLatin1String("dark");
}

QColor ToolState::seen(Kit kit, const QColor& color, bool onDark) const
{
    return kit == Kit::Pen && onDark != m_pensForDark ? DarkPaper::turned(color) : color;
}

// ===== Presets =====

const QList<QColor>& ToolState::colors(Kit kit) const
{
    return m_colors[int(colorKit(kit))];
}

void ToolState::storeCount(const QString& name, int count)
{
    if (count == kClassic) {
        Settings::remove(countSetting(name));
    } else {
        Settings::set(countSetting(name), count);
    }
}

void ToolState::storeColors(Kit kit) const
{
    const Settings::Together together;
    const QList<QColor>& list = colors(kit);
    const Setting<int> count = countSetting(place(kit).color);
    for (int i = list.size(), before = Settings::get(count); i < before; ++i) {
        Settings::remove(colorSetting(kit, i));
    }
    for (int i = 0; i < list.size(); ++i) {
        Settings::set(colorSetting(kit, i), list[i]);
    }
    storeCount(place(kit).color, list.size());
}

void ToolState::storeWidth(Kit kit, int index) const
{
    const Width& width = widths(kit)[index];
    Settings::set(numberSetting(place(kit).width, index), width.width);
    if (kit == Kit::Pen) {
        Settings::set(numberSetting(place(kit).minWidth, index), width.min);
    }
}

void ToolState::storeWidths(Kit kit) const
{
    const Settings::Together together;
    const Place& where = place(kit);
    const Setting<int> count = countSetting(where.width);
    for (int i = widths(kit).size(), before = Settings::get(count); i < before; ++i) {
        Settings::remove(numberSetting(where.width, i));
        if (kit == Kit::Pen) {
            Settings::remove(numberSetting(where.minWidth, i));
        }
    }
    for (int i = 0; i < widths(kit).size(); ++i) {
        storeWidth(kit, i);
    }
    storeCount(where.width, widths(kit).size());
}

void ToolState::setColor(Kit kit, int index, const QColor& color)
{
    QList<QColor>& list = m_colors[int(colorKit(kit))];
    if (index < 0 || index >= list.size() || !color.isValid() || list[index] == color) {
        return;
    }
    list[index] = color;
    Settings::set(colorSetting(kit, index), color);
    emit changed();
}

void ToolState::addColor(Kit kit, const QColor& color)
{
    QList<QColor>& list = m_colors[int(colorKit(kit))];
    if (list.isEmpty() || !color.isValid()) {
        return;
    }
    list.append(color);
    storeColors(kit);
    emit changed();
}

void ToolState::removeColor(Kit kit, int index)
{
    QList<QColor>& list = m_colors[int(colorKit(kit))];
    if (index < 0 || index >= list.size() || list.size() == 1) {
        return;
    }
    list.removeAt(index);
    storeColors(kit);
    emit colorRemoved(colorKit(kit), index);
    emit changed();
}

void ToolState::setWidth(Kit kit, int index, const Width& width)
{
    QList<Width>& list = m_widths[int(kit)];
    if (index < 0 || index >= list.size() || list[index] == allowed(kit, width)) {
        return;
    }
    list[index] = allowed(kit, width);
    const Settings::Together together;
    storeWidth(kit, index);
    emit changed();
}

void ToolState::addWidth(Kit kit, const Width& width)
{
    QList<Width>& list = m_widths[int(kit)];
    if (list.isEmpty()) {
        return;
    }
    list.append(allowed(kit, width));
    storeWidths(kit);
    emit changed();
}

void ToolState::removeWidth(Kit kit, int index)
{
    QList<Width>& list = m_widths[int(kit)];
    if (index < 0 || index >= list.size() || list.size() == 1) {
        return;
    }
    list.removeAt(index);
    storeWidths(kit);
    emit widthRemoved(kit, index);
    emit changed();
}

void ToolState::setFavorites(const QList<FavoriteTool>& favorites)
{
    if (m_favorites == favorites) {
        return;
    }
    m_favorites = favorites;
    QJsonArray stored;
    for (const FavoriteTool& favorite : favorites) {
        stored.append(QJsonObject{{QStringLiteral("tool"), QLatin1String(kKitNames[int(favorite.kit)])},
                                  {QStringLiteral("color"), favorite.color.name()},
                                  {QStringLiteral("width"), favorite.width},
                                  {QStringLiteral("minWidth"), favorite.minWidth}});
    }
    Settings::set(kFavorites, QString::fromUtf8(QJsonDocument(stored).toJson(QJsonDocument::Compact)));
    emit changed();
}

void ToolState::makeFavorites()
{
    if (!m_favorites.isEmpty() || Settings::has(kFavorites)) {
        return;
    }
    QList<FavoriteTool> all;
    const Width pen = widths(Kit::Pen).first();
    for (const QColor& color : colors(Kit::Pen)) {
        if (all.size() < kClassic) {
            all.append({Kit::Pen, color, pen.width, pen.min});
        }
    }
    const QList<QColor>& bright = colors(Kit::Marker);
    all.append({Kit::Marker, bright[qMin(1, int(bright.size()) - 1)], widths(Kit::Marker).first().width, 0});
    setFavorites(all);
}

void ToolState::setFavorite(int index, const FavoriteTool& favorite)
{
    if (index >= 0 && index < m_favorites.size()) {
        QList<FavoriteTool> all = m_favorites;
        all[index] = favorite;
        setFavorites(all);
    }
}

void ToolState::addFavorite(const FavoriteTool& favorite)
{
    setFavorites(m_favorites + QList<FavoriteTool>{favorite});
}

void ToolState::removeFavorite(int index)
{
    if (index >= 0 && index < m_favorites.size() && m_favorites.size() > 1) {
        QList<FavoriteTool> all = m_favorites;
        all.removeAt(index);
        emit favoriteRemoved(index);  // before anybody looks at the new list
        setFavorites(all);
    }
}

// ===== The same in all views =====

void ToolState::setEraserMode(EraserMode mode)
{
    if (m_eraserMode != mode) {
        m_eraserMode = mode;
        Settings::set(kEraserMode, int(mode));
        emit changed();
    }
}

void ToolState::setHighlightStyle(HighlightStyle style)
{
    if (m_highlightStyle != style && style != HighlightStyle::None) {
        m_highlightStyle = style;
        Settings::set(kHighlightStyleNumber, int(style));
        emit changed();
    }
}

void ToolState::setHighlightOnRelease(bool on)
{
    if (m_highlightOnRelease != on) {
        m_highlightOnRelease = on;
        Settings::set(kHighlightOnRelease, on);
        emit changed();
    }
}

void ToolState::setHighlighterMode(HighlighterMode mode)
{
    if (m_highlighterMode != mode) {
        m_highlighterMode = mode;
        Settings::set(kHighlighterMode, int(mode));
        emit changed();
    }
}

// ============================================================================
// ToolChoice
// ============================================================================

ToolChoice::ToolChoice(QObject* parent)
    : QObject(parent)
    , m_picked(ToolState::instance().m_last)
{
    followFavorite();
    ToolState& tools = ToolState::instance();
    const auto closeGap = [](int& picked, int removed) {
        if (picked > removed) {
            --picked;
        }
    };
    connect(&tools, &ToolState::colorRemoved, this, [this, closeGap](Kit kit, int index) {
        closeGap(m_picked.color[int(kit)], index);
        if (kit == Kit::Marker) {
            closeGap(m_picked.color[int(Kit::Highlighter)], index);
        }
    });
    connect(&tools, &ToolState::widthRemoved, this,
            [this, closeGap](Kit kit, int index) { closeGap(m_picked.width[int(kit)], index); });
    connect(&tools, &ToolState::favoriteRemoved, this, [this](int index) {
        if (m_picked.favorite == index) {
            m_picked.favorite = -1;  // what is in the hand stays there
        } else if (m_picked.favorite > index) {
            --m_picked.favorite;
        }
    });
    connect(&tools, &ToolState::changed, this, [this] {
        followFavorite();
        emit changed();
    });
}

/// A finished pen that was changed is so in the hand, too.
void ToolChoice::followFavorite()
{
    const QList<FavoriteTool>& all = ToolState::instance().favorites();
    if (m_picked.favorite >= all.size()) {
        m_picked.favorite = -1;
    }
    if (m_picked.favorite >= 0) {
        const FavoriteTool& now = all[m_picked.favorite];
        m_picked.ownColor[int(now.kit)] = now.color;
        m_picked.ownWidth[int(now.kit)] = ToolState::Width{now.width, now.minWidth};
    }
}

/// Another colour or width was picked for this tool.
void ToolChoice::leaveFavorite(Kit kit)
{
    const QList<FavoriteTool>& all = ToolState::instance().favorites();
    if (m_picked.favorite >= 0 && all.value(m_picked.favorite).kit == kit) {
        m_picked.favorite = -1;
        Settings::remove(kPickedFavorite);
    }
}

void ToolChoice::pickFavorite(int index)
{
    if (index < 0 || index >= ToolState::instance().favorites().size()) {
        return;
    }
    m_picked.favorite = index;
    followFavorite();
    makeLast();
    Settings::set(kPickedFavorite, index);
    emit changed();
}

int ToolChoice::colorIndex(Kit kit) const
{
    if (const auto& own = m_picked.ownColor[int(kit)]) {
        return int(ToolState::instance().colors(kit).indexOf(*own));
    }
    return qBound(0, m_picked.color[int(kit)], qMax(0, int(ToolState::instance().colors(kit).size()) - 1));
}

int ToolChoice::widthIndex(Kit kit) const
{
    if (const auto& own = m_picked.ownWidth[int(kit)]) {
        return int(ToolState::instance().widths(kit).indexOf(*own));
    }
    return qBound(0, m_picked.width[int(kit)], qMax(0, int(ToolState::instance().widths(kit).size()) - 1));
}

void ToolChoice::pickColor(Kit kit, int index)
{
    if (index < 0 || index >= ToolState::instance().colors(kit).size()
        || (m_picked.color[int(kit)] == index && !m_picked.ownColor[int(kit)])) {
        return;
    }
    m_picked.color[int(kit)] = index;
    m_picked.ownColor[int(kit)].reset();
    leaveFavorite(kit);
    makeLast();
    Settings::set(Setting<int>{place(kit).pickedColor}, index);
    emit changed();
}

void ToolChoice::pickWidth(Kit kit, int index)
{
    if (index < 0 || index >= ToolState::instance().widths(kit).size()
        || (m_picked.width[int(kit)] == index && !m_picked.ownWidth[int(kit)])) {
        return;
    }
    m_picked.width[int(kit)] = index;
    m_picked.ownWidth[int(kit)].reset();
    leaveFavorite(kit);
    makeLast();
    Settings::set(Setting<int>{place(kit).pickedWidth}, index);
    emit changed();
}

void ToolChoice::nextColor(Kit kit)
{
    if (const int count = ToolState::instance().colors(kit).size()) {
        pickColor(kit, (colorIndex(kit) + 1) % count);
    }
}

void ToolChoice::nextWidth(Kit kit)
{
    if (const int count = ToolState::instance().widths(kit).size()) {
        pickWidth(kit, (widthIndex(kit) + 1) % count);
    }
}

QColor ToolChoice::color(Kit kit) const
{
    const QList<QColor>& colors = ToolState::instance().colors(kit);
    if (colors.isEmpty()) {
        return {};
    }
    QColor color = m_picked.ownColor[int(kit)].value_or(colors[qBound(0, m_picked.color[int(kit)], int(colors.size()) - 1)]);
    if (kit == Kit::Marker || kit == Kit::Highlighter) {
        color.setAlpha(ToolState::kMarkerAlpha);
    }
    return color;
}

ToolState::Width ToolChoice::width(Kit kit) const
{
    const QList<ToolState::Width>& widths = ToolState::instance().widths(kit);
    if (widths.isEmpty()) {
        return {};
    }
    return m_picked.ownWidth[int(kit)].value_or(widths[qBound(0, m_picked.width[int(kit)], int(widths.size()) - 1)]);
}

void ToolChoice::take(const ToolChoice& other)
{
    m_picked = other.m_picked;
    makeLast();
    emit changed();
}

void ToolChoice::makeLast() const
{
    ToolState::instance().m_last = m_picked;
}
