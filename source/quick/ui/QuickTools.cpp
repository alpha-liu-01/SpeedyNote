// ============================================================================
// QuickTools - Implementation
// ============================================================================

#include "QuickTools.h"

#include "../../app/AppState.h"
#include "../../app/Settings.h"

namespace {

using View = DocumentViewport;

struct Named {
    const char* name;
    ToolType tool;
};
constexpr Named kTools[] = {
    {"pen", ToolType::Pen},         {"marker", ToolType::Marker}, {"highlighter", ToolType::Highlighter},
    {"eraser", ToolType::Eraser},   {"lasso", ToolType::Lasso},   {"hand", ToolType::Pan},
    {"laser", ToolType::Laser},
};

// What can be in the tray, in the usual order
constexpr const char* kTray[] = {"pen", "marker", "highlighter", "eraser", "lasso", "hand", "laser", "text", "image"};

ToolType toolOf(Kit kit) { return kit == Kit::Marker ? ToolType::Marker : ToolType::Pen; }
QString nameOf(Kit kit) { return kit == Kit::Marker ? QStringLiteral("marker") : QStringLiteral("pen"); }

bool hasColors(Kit kit) { return kit != Kit::WholeEraser && kit != Kit::PartialEraser; }

} // namespace

QuickTools::QuickTools(AppState* app, QObject* parent)
    : QObject(parent)
    , m_app(app)
{
    connect(app, &AppState::changed, this, &QuickTools::changed);
    connect(app, &AppState::viewChanged, this, &QuickTools::follow);
    connect(&ToolState::instance(), &ToolState::changed, this, &QuickTools::changed);
    app->follow(&View::straightLineModeChanged, this, [this] { emit changed(); });
    // The pens at the edge are made anew when the list is another one, so not each time
    // something else about the tools changes
    const auto look = [this] {
        if (const QVariantList now = pens(); m_pens != now) {
            m_pens = now;
            emit pensChanged();
        }
    };
    ToolState::instance().makeFavorites();
    m_pens = pens();
    connect(&ToolState::instance(), &ToolState::changed, this, look);
    Settings::instance().onChange(Option::trayTools, this, [this] { emit trayChanged(); });
    follow();
}

/// Each view has a choice of its own.
void QuickTools::follow()
{
    disconnect(m_followed);
    if (ToolChoice* now = choice()) {
        m_followed = connect(now, &ToolChoice::changed, this, &QuickTools::changed);
    }
    emit changed();
}

ToolChoice* QuickTools::choice() const { return m_app->view() ? m_app->view()->toolChoice() : nullptr; }

std::optional<Kit> QuickTools::kit() const
{
    return ToolState::kitFor(m_app->tool(), ToolState::instance().eraserMode());
}

QString QuickTools::tool() const
{
    const ToolType now = m_app->tool();
    if (now == ToolType::ObjectSelect) {
        return m_app->view()->objectInsertMode() == View::ObjectInsertMode::Text ? QStringLiteral("text")
                                                                                 : QStringLiteral("image");
    }
    for (const Named& named : kTools) {
        if (named.tool == now) {
            return QLatin1String(named.name);
        }
    }
    return {};
}

void QuickTools::pick(const QString& tool)
{
    View* view = m_app->view();
    if (!view) {
        return;
    }
    if (tool == QLatin1String("text") || tool == QLatin1String("image")) {
        m_app->pickTool(ToolType::ObjectSelect);
        view->setObjectInsertMode(tool == QLatin1String("text") ? View::ObjectInsertMode::Text
                                                                : View::ObjectInsertMode::Image);
        view->setObjectActionMode(View::ObjectActionMode::Create);
        return;
    }
    for (const Named& named : kTools) {
        if (tool == QLatin1String(named.name)) {
            m_app->pickTool(named.tool);
        }
    }
}

QColor QuickTools::colorOf(const QString& tool) const
{
    const ToolChoice* now = choice();
    for (const Named& named : kTools) {
        if (now && tool == QLatin1String(named.name)) {
            const auto kit = ToolState::kitFor(named.tool, EraserMode::Normal);
            if (kit && hasColors(*kit)) {
                QColor color = now->color(*kit);
                color.setAlpha(255);
                return color;
            }
        }
    }
    return {};
}

QVariantList QuickTools::limits() const
{
    switch (kit().value_or(Kit::Pen)) {
    case Kit::Marker:
    case Kit::Highlighter:
        return {2.0, 60.0};
    case Kit::WholeEraser:
    case Kit::PartialEraser:
        return {ToolState::kMinEraser, ToolState::kMaxEraser};
    case Kit::Pen:
    case Kit::Laser:
        break;
    }
    return {0.5, 20.0};
}

// ===== Colours =====

QVariantList QuickTools::colors() const
{
    QVariantList list;
    if (const auto now = kit(); now && hasColors(*now)) {
        for (const QColor& color : ToolState::instance().colors(*now)) {
            list += color;
        }
    }
    return list;
}

int QuickTools::color() const { return kit() && choice() ? choice()->colorIndex(*kit()) : -1; }

void QuickTools::pickColor(int index)
{
    if (kit() && choice()) {
        choice()->pickColor(*kit(), index);
    }
}

void QuickTools::setColor(int index, const QColor& color)
{
    if (kit()) {
        ToolState::instance().setColor(*kit(), index, color);
    }
}

void QuickTools::addColor(const QColor& color)
{
    if (kit()) {
        ToolState::instance().addColor(*kit(), color);
        pickColor(int(ToolState::instance().colors(*kit()).size()) - 1);
    }
}

void QuickTools::removeColor(int index)
{
    if (kit()) {
        ToolState::instance().removeColor(*kit(), index);
    }
}

// ===== Widths =====

QVariantList QuickTools::widths() const
{
    QVariantList list;
    if (const auto now = kit()) {
        for (const ToolState::Width& width : ToolState::instance().widths(*now)) {
            list += width.width;
        }
    }
    return list;
}

int QuickTools::width() const { return kit() && choice() ? choice()->widthIndex(*kit()) : -1; }

void QuickTools::pickWidth(int index)
{
    if (kit() && choice()) {
        choice()->pickWidth(*kit(), index);
    }
}

void QuickTools::setWidth(int index, qreal width)
{
    if (!kit() || index < 0 || index >= widths().size()) {
        return;
    }
    // Where no pressure ends stays the same part of it
    ToolState::Width now = ToolState::instance().widths(*kit()).at(index);
    now.min = now.width > 0 ? now.min * width / now.width : 0;
    now.width = width;
    ToolState::instance().setWidth(*kit(), index, now);
}

void QuickTools::addWidth(qreal width)
{
    if (kit()) {
        ToolState::instance().addWidth(*kit(), {width, 0});
        pickWidth(int(widths().size()) - 1);
    }
}

void QuickTools::removeWidth(int index)
{
    if (kit()) {
        ToolState::instance().removeWidth(*kit(), index);
    }
}

// ===== More of a tool =====

int QuickTools::eraserMode() const { return int(ToolState::instance().eraserMode()); }

void QuickTools::setEraserMode(int mode)
{
    ToolState::instance().setEraserMode(EraserMode(qBound(0, mode, int(EraserMode::LassoPartial))));
}

bool QuickTools::creates() const
{
    return m_app->view() && m_app->view()->objectActionMode() == View::ObjectActionMode::Create;
}

void QuickTools::setCreates(bool on)
{
    if (m_app->view()) {
        m_app->view()->setObjectActionMode(on ? View::ObjectActionMode::Create : View::ObjectActionMode::Select);
    }
}

bool QuickTools::isStraight() const { return m_app->view() && m_app->view()->straightLineMode(); }

void QuickTools::setStraight(bool on)
{
    if (m_app->view()) {
        m_app->view()->setStraightLineMode(on);
    }
}

int QuickTools::highlight() const
{
    const ToolState& tools = ToolState::instance();
    return tools.highlightOnRelease() ? int(tools.highlightStyle()) : 0;
}

void QuickTools::setHighlight(int style)
{
    ToolState& tools = ToolState::instance();
    tools.setHighlightOnRelease(style > 0);
    if (style > 0) {
        tools.setHighlightStyle(HighlightStyle(qMin(style, int(HighlightStyle::DottedUnderline))));
    }
}

// ===== Finished pens =====

QVariantList QuickTools::pens() const
{
    QVariantList list;
    for (const FavoriteTool& pen : ToolState::instance().favorites()) {
        list += QVariantMap{{QStringLiteral("tool"), nameOf(pen.kit)},
                            {QStringLiteral("color"), pen.color},
                            {QStringLiteral("width"), pen.width}};
    }
    return list;
}

int QuickTools::pen() const
{
    const int index = choice() ? choice()->favorite() : -1;
    const QList<FavoriteTool>& all = ToolState::instance().favorites();
    return index >= 0 && index < all.size() && toolOf(all[index].kit) == m_app->tool() ? index : -1;
}

void QuickTools::pickPen(int index)
{
    const QList<FavoriteTool>& all = ToolState::instance().favorites();
    if (choice() && index >= 0 && index < all.size()) {
        m_app->pickTool(toolOf(all[index].kit));
        choice()->pickFavorite(index);
    }
}

void QuickTools::takeUpPen()
{
    const ToolType tool = m_app->tool();
    if (choice() && pen() < 0 && (tool == ToolType::Pen || tool == ToolType::Marker)) {
        const int last = choice()->favorite();
        pickPen(last >= 0 ? last : 0);
    }
}

void QuickTools::changePen(int index, const QString& what, const QVariant& value)
{
    const QList<FavoriteTool>& all = ToolState::instance().favorites();
    if (index < 0 || index >= all.size()) {
        return;
    }
    FavoriteTool pen = all[index];
    if (what == QLatin1String("color")) {
        pen.color = value.value<QColor>();
    } else if (what == QLatin1String("width")) {
        // Where no pressure ends stays the same part of it
        const qreal width = value.toReal();
        pen.minWidth = pen.width > 0 ? pen.minWidth * width / pen.width : 0;
        pen.width = width;
    } else if (const Kit kit = value.toString() == QLatin1String("marker") ? Kit::Marker : Kit::Pen; kit != pen.kit) {
        const ToolState::Width usual = ToolState::instance().widths(kit).first();
        pen.kit = kit;
        pen.width = usual.width;
        pen.minWidth = usual.min;
    }
    const bool inHand = choice() && choice()->favorite() == index;
    ToolState::instance().setFavorite(index, pen);
    if (inHand) {
        pickPen(index);  // it may be another tool now
    }
}

void QuickTools::addPen()
{
    ToolState& tools = ToolState::instance();
    if (tools.favorites().size() >= kMostPens) {
        return;
    }
    FavoriteTool pen = tools.favorites().value(qMax(0, this->pen()));
    const ToolType tool = m_app->tool();
    if (choice() && (tool == ToolType::Pen || tool == ToolType::Marker)) {
        pen.kit = tool == ToolType::Marker ? Kit::Marker : Kit::Pen;
        pen.color = choice()->color(pen.kit);
        pen.color.setAlpha(255);
        pen.width = choice()->width(pen.kit).width;
        pen.minWidth = choice()->width(pen.kit).min;
    }
    tools.addFavorite(pen);
    pickPen(int(tools.favorites().size()) - 1);
}

QVariantList QuickTools::widthsFor(const QString& tool) const
{
    return tool == QLatin1String("marker") ? QVariantList{5.0, 8.0, 16.0, 32.0} : QVariantList{1.2, 2.5, 5.0, 10.0};
}

// ===== The tray =====

bool QuickTools::staysInTray(const QString& tool)
{
    return tool == QLatin1String("pen") || tool == QLatin1String("text");
}

QStringList QuickTools::tray() const
{
    QStringList all;
    for (const char* tool : kTray) {
        all += QLatin1String(tool);
    }
    const QStringList stored = Settings::get(Option::trayTools).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (stored.isEmpty()) {
        return all;
    }
    QStringList list;
    for (const QString& tool : stored) {
        if (all.contains(tool) && !list.contains(tool)) {
            list += tool;
        }
    }
    for (const QString& tool : std::as_const(all)) {
        if (staysInTray(tool) && !list.contains(tool)) {
            list += tool;
        }
    }
    return list;
}

void QuickTools::setTray(const QStringList& tools)
{
    Settings::set(Option::trayTools, tools.join(QLatin1Char(' ')));
}

void QuickTools::resetTray() { Settings::remove(Option::trayTools); }

QStringList QuickTools::notInTray() const
{
    const QStringList now = tray();
    QStringList list;
    for (const char* tool : kTray) {
        if (!now.contains(QLatin1String(tool))) {
            list += QLatin1String(tool);
        }
    }
    return list;
}
