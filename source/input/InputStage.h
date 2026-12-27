#pragma once

// ============================================================================
// InputStage, InputTape, InputPlayer - playing a recorded gesture again
// ============================================================================
// The recorder and the player use the same empty notebook and the same way to
// write down what happens. Playing a recording makes another recording; if the
// code does today what it did then, the two have the same results.
// ============================================================================

#include "InputRecording.h"
#include "../viewport/InputRouter.h"

#include <functional>
#include <memory>

class Document;
class DocumentViewport;
class QWidget;

/// A view of an empty notebook of five pages, with the pen and touch turned on.
class InputStage {
public:
    explicit InputStage(QWidget* parent = nullptr);
    ~InputStage();

    DocumentViewport& view() { return *m_view; }
    InputRouter& router();

    /// Put the view there, and forget that it has only just been shown.
    void settle(QPointF pan, qreal zoom);
    /// The middle of the notebook, a page in the middle of the view.
    QPointF middle() const;

    // ----- For the player, where no time passes and nothing is painted -----

    /// Do what a frame would do at InputSystem's time, and what a timer would.
    void frame();
    bool coasting() const;
    /// What the viewport does around the router's notices. @return false if it is none.
    bool notice(const QString& what);
    /// Call around an event: when did a gesture last move?
    void beforeEvent();
    void afterEvent();

private:
    std::unique_ptr<Document> m_document;
    DocumentViewport* m_view;
    qint64 m_gestureMoved = 0;
};

/// Writes down what comes into a router, and what comes of it.
class InputTape : public InputTrace {
public:
    /// @p stage must live as long as the tape.
    explicit InputTape(InputStage& stage);
    ~InputTape() override;

    /// Nanoseconds on InputSystem's clock that count as the start.
    void start(qint64 ns);
    InputRecording& recording() { return m_recording; }

    void event(const QEvent& event) override;
    void touch(const TouchFrame& frame) override;
    void notice(const char* what) override { noticed(QLatin1String(what)); }
    void toTool(const PointerEvent& pe) override;
    void handled() override;

    // Not the router's business
    void noticed(const QString& what);
    void resized(QSize size);
    /// The last step: where everything came to rest.
    void end();

    std::function<void()> onStep;  ///< After each step

private:
    InputRecording::Step& step(InputRecording::Step::Kind kind);

    InputStage& m_stage;
    InputRecording m_recording;
    qint64 m_start = 0;
    QString m_lastView;
};

namespace InputPlayer {

/// Play @p recording with today's code.
InputRecording play(const InputRecording& recording);

/// Where two recordings of the same events part.
struct Comparison {
    int steps = 0;              ///< Compared
    int moved = 0;              ///< Steps where the view is elsewhere by more than the tolerance
    qreal farthest = 0.0;       ///< The most, in pixels
    int gestures = 0;           ///< Steps with another gesture running
    int tools = 0;              ///< Steps where the tool got something else
    QString first;              ///< The first of all these, readable

    bool same() const { return moved == 0 && gestures == 0 && tools == 0; }
    QString summary() const;
};
Comparison compare(const InputRecording& before, const InputRecording& after, qreal tolerancePx = 0.1);

/// Command line: play all recordings below @p path and say what is different;
/// with @p accept, note today's results in them. @return the exit code.
int run(const QString& path, bool accept);

} // namespace InputPlayer
