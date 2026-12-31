// ============================================================================
// AppState - Implementation
// ============================================================================

#include "AppState.h"

AppState::AppState(QObject* parent)
    : QObject(parent)
{
    using View = DocumentViewport;
    follow(&View::toolChanged, this, [this](ToolType tool) {
        noteTool(tool);
        emit changed();
    });
    follow(&View::undoAvailableChanged, this, [this] { emit changed(); });
    follow(&View::redoAvailableChanged, this, [this] { emit changed(); });
    follow(&View::lassoSelectionChanged, this, [this] { emit changed(); });
    follow(&View::objectSelectionChanged, this, [this] { emit changed(); });
    follow(&View::textSelectionChanged, this, [this] { emit changed(); });
    follow(&View::strokeClipboardChanged, this, [this](bool any) {
        any ? lendTool(ToolType::Lasso) : endLending(true);
        emit changed();
    });
    follow(&View::objectClipboardChanged, this, [this](bool any) {
        any ? lendTool(ToolType::ObjectSelect) : endLending(true);
        emit changed();
    });
    follow(&View::objectInsertModeChanged, this, [this] { emit changed(); });
    follow(&View::objectActionModeChanged, this, [this] { emit changed(); });
    follow(&View::currentPageChanged, this, [this] { emit changed(); });
}

void AppState::setView(DocumentViewport* view)
{
    if (m_lentTo == view) {
        m_lentTo = nullptr;  // that's what the tool was for
    }
    if (m_view != view) {
        for (const QMetaObject::Connection& connection : m_connections) {
            disconnect(connection);
        }
        m_connections.clear();
        m_view = view;
        m_tool = tool();
        m_previousTool = ToolType::Pen;
        if (view) {
            for (const auto& follower : m_followers) {
                m_connections.push_back(follower(view));
            }
        }
    }
    emit viewChanged(view);
    emit changed();
}

// ===== The tool =====

void AppState::pickTool(ToolType tool)
{
    if (!m_view) {
        return;
    }
    if (m_lentTo == m_view) {
        m_lentTo = nullptr;
    }
    m_view->setCurrentTool(tool);
}

void AppState::noteTool(ToolType tool)
{
    if (!m_holding && tool != m_tool) {
        m_previousTool = m_tool;
        m_tool = tool;
    }
}

void AppState::setHolding(bool holding)
{
    m_holding = holding;
    noteTool(tool());
}

void AppState::lendTool(ToolType tool)
{
    DocumentViewport* other = m_otherView ? m_otherView() : nullptr;
    if (!other) {
        return;
    }
    if (m_lentTo != other) {
        endLending(true);
        if (other->currentTool() == tool) {
            return;
        }
        m_toolBeforeLending = other->currentTool();
        m_lentTo = other;
    }
    other->setCurrentTool(tool);
}

void AppState::endLending(bool back)
{
    if (m_lentTo && back) {
        m_lentTo->setCurrentTool(m_toolBeforeLending);
    }
    m_lentTo = nullptr;
}

void AppState::pasted()
{
    if (m_lentTo && m_lentTo != m_view) {
        endLending(true);
    }
}
