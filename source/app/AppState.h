#pragma once

// ============================================================================
// AppState - What a window shows, and what can be done with it right now
// ============================================================================
// Buttons, menus and shortcuts look here instead of asking the window. Each
// window has one; the one in use is Actions::app().
//
// Whoever wants to know about the canvas asks once with follow(): the signal then
// comes from whichever view is in use, also after a change of tab or pane.
// ============================================================================

#include "../core/DocumentViewport.h"

#include <QHash>
#include <QObject>
#include <QPointer>

#include <functional>
#include <vector>

class AppState : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool hasNotebook READ hasNotebook NOTIFY changed)
    Q_PROPERTY(bool paged READ isPaged NOTIFY changed)
    Q_PROPERTY(bool readOnly READ isReadOnly NOTIFY changed)
    Q_PROPERTY(int page READ page NOTIFY changed)
    Q_PROPERTY(int pageCount READ pageCount NOTIFY changed)
    Q_PROPERTY(ToolType tool READ tool WRITE pickTool NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY changed)
    Q_PROPERTY(bool hasStrokesSelected READ hasStrokesSelected NOTIFY changed)
    Q_PROPERTY(bool hasObjectsSelected READ hasObjectsSelected NOTIFY changed)
    Q_PROPERTY(bool hasTextSelected READ hasTextSelected NOTIFY changed)
    Q_PROPERTY(bool canPasteStrokes READ canPasteStrokes NOTIFY changed)
    Q_PROPERTY(bool canPasteObjects READ canPasteObjects NOTIFY changed)

public:
    explicit AppState(QObject* parent = nullptr);

    // ===== What is in use =====

    DocumentViewport* view() const { return m_view; }
    Document* notebook() const { return m_view ? m_view->document() : nullptr; }
    /// Another tab or pane is in use now.
    void setView(DocumentViewport* view);
    /// The view beside it, for a split window
    void setOtherView(std::function<DocumentViewport*()> other) { m_otherView = std::move(other); }

    bool hasNotebook() const { return notebook() != nullptr; }
    bool isPaged() const { return notebook() && !notebook()->isEdgeless(); }
    bool isReadOnly() const { return notebook() && notebook()->isReadOnly(); }
    int page() const { return isPaged() ? m_view->currentPageIndex() : -1; }
    int pageCount() const { return isPaged() ? notebook()->pageCount() : 0; }

    // ===== What can be done =====

    bool canUndo() const { return m_view && m_view->canUndo(); }
    bool canRedo() const { return m_view && m_view->canRedo(); }
    bool hasStrokesSelected() const { return m_view && m_view->hasLassoSelection(); }
    bool hasObjectsSelected() const { return m_view && m_view->hasSelectedObjects(); }
    bool hasTextSelected() const { return m_view && m_view->hasTextSelection(); }
    bool canPasteStrokes() const { return m_view && m_view->hasStrokesInClipboard(); }
    bool canPasteObjects() const { return m_view && m_view->hasObjectsInClipboard(); }

    // ===== The tool =====

    ToolType tool() const { return m_view ? m_view->currentTool() : ToolType::Pen; }
    /// The user wants this tool in the view in use.
    void pickTool(ToolType tool);
    /// The one before, to go back to
    ToolType previousTool() const { return m_previousTool; }
    /// While true, changes of the tool are not worth going back to.
    void setHolding(bool holding);

    /// What was copied in this view is likely to be pasted in the one beside it,
    /// which gets the tool for that until the user has other plans.
    void lendTool(ToolType tool);
    /// @p back: the other view gets its tool again. Otherwise it keeps this one.
    void endLending(bool back);
    /// Pasted here instead of there
    void pasted();
    bool isLending() const { return m_lentTo; }

    // ===== Actions only the window can do =====

    /// @p isOn: for what is switched on and off
    void provide(const QString& action, std::function<void()> run, std::function<bool()> isOn = {})
    {
        m_actions.insert(action, {std::move(run), std::move(isOn)});
    }
    bool provides(const QString& action) const { return m_actions.contains(action); }
    void run(const QString& action) const { m_actions.value(action).run(); }
    bool isOn(const QString& action) const
    {
        const Provided provided = m_actions.value(action);
        return provided.isOn && provided.isOn();
    }

    // ===== The view in use, whichever it is =====

    /// Connects to a signal of the view in use, now and after every change.
    template <typename Signal, typename Context, typename Function>
    void follow(Signal signal, Context* context, Function then)
    {
        const QPointer<Context> alive(context);
        m_followers.push_back([signal, alive, then](DocumentViewport* view) {
            return alive ? QObject::connect(view, signal, alive.data(), then) : QMetaObject::Connection();
        });
        if (m_view) {
            m_connections.push_back(m_followers.back()(m_view));
        }
    }

    /// Lets a button or panel call the view in use. What its signal carries is passed on.
    template <typename Sender, typename Signal, typename Result, typename... Args>
    void act(const Sender* sender, Signal signal, Result (DocumentViewport::*method)(Args...))
    {
        connect(sender, signal, this, [this, method](Args... args) {
            if (m_view) {
                (m_view->*method)(args...);
            }
        });
    }

signals:
    /// Another view is in use, and followers are connected to it. May be null.
    void viewChanged(DocumentViewport* view);
    /// Anything above may be different. Also to be sent by whoever changes
    /// something in the notebook that the view doesn't report.
    void changed();

private:
    void noteTool(ToolType tool);

    QPointer<DocumentViewport> m_view;
    std::function<DocumentViewport*()> m_otherView;
    std::vector<std::function<QMetaObject::Connection(DocumentViewport*)>> m_followers;
    std::vector<QMetaObject::Connection> m_connections;
    struct Provided {
        std::function<void()> run;
        std::function<bool()> isOn;
    };
    QHash<QString, Provided> m_actions;

    ToolType m_tool = ToolType::Pen;
    ToolType m_previousTool = ToolType::Pen;
    bool m_holding = false;
    QPointer<DocumentViewport> m_lentTo;
    ToolType m_toolBeforeLending = ToolType::Pen;
};
