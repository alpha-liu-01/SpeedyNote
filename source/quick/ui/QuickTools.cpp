// ============================================================================
// QuickTools - Implementation
// ============================================================================

#include "QuickTools.h"

#include "../../app/AppState.h"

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

bool hasColors(Kit kit) { return kit != Kit::WholeEraser && kit != Kit::PartialEraser; }

} // namespace

QuickTools::QuickTools(AppState* app, QObject* parent)
    : QObject(parent)
    , m_app(app)
{
    connect(app, &AppState::changed, this, &QuickTools::changed);
    connect(app, &AppState::viewChanged, this, &QuickTools::follow);
    connect(&ToolState::instance(), &ToolState::changed, this, &QuickTools::changed);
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
