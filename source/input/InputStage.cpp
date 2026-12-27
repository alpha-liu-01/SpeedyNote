// ============================================================================
// InputStage, InputTape, InputPlayer - Implementation
// ============================================================================

#include "InputStage.h"

#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "../viewport/CanvasWidget.h"
#include "../core/Page.h"
#include "../viewport/tools/PanController.h"

#include <QCoreApplication>
#include <QDirIterator>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPointingDevice>
#include <QTabletEvent>
#include <QTimer>
#include <QWheelEvent>

#include <cmath>
#include <cstdio>

using Step = InputRecording::Step;

// ============================================================================
// InputStage
// ============================================================================

InputStage::InputStage(QWidget* parent)
    : m_document(Document::createNew(QStringLiteral("Input")))
    , m_view(CanvasWidget::create(parent))
{
    while (m_document->pageCount() < 5) {
        m_document->addPage();
    }
    for (int i = 0; i < m_document->pageCount(); ++i) {
        m_document->page(i)->size = QSizeF(816, 1056);  // whatever the settings say
    }
    m_view->setDocument(m_document.get());
    m_view->setCurrentTool(ToolType::Pen);
    m_view->setTouchGestureMode(TouchGestureMode::Full);
}

InputStage::~InputStage()
{
    delete CanvasWidget::of(m_view);  // before its document
}

InputRouter& InputStage::router() { return m_view->m_input; }

void InputStage::settle(QPointF pan, qreal zoom)
{
    QCoreApplication::processEvents();  // a new document is fitted to the view once
    router().m_touchCooldownActive = false;
    m_view->setZoomLevel(zoom);
    m_view->setPanOffset(pan);
    m_view->setFocus();
}

QPointF InputStage::middle() const
{
    const QRectF page = m_view->pageRect(2);
    const qreal zoom = m_view->zoomLevel();
    return page.center() - QPointF(m_view->width(), m_view->height()) / 2.0 / zoom;
}

bool InputStage::coasting() const { return m_view->isCoasting(); }

void InputStage::frame()
{
    if (m_view->isCoasting()) {
        m_view->coast();
        m_view->m_gestureTimeoutTimer->stop();
        if (!m_view->m_gesture.momentum.active()) {
            m_view->endPanGesture();
        }
        m_gestureMoved = InputSystem::nowMs();
    } else if (m_view->m_gesture.isActive()
               && InputSystem::nowMs() - m_gestureMoved >= DocumentViewport::GESTURE_TIMEOUT_MS) {
        m_view->onGestureTimeout();
    }
}

void InputStage::beforeEvent()
{
    m_view->m_gestureTimeoutTimer->stop();
}

void InputStage::afterEvent()
{
    if (m_view->m_gestureTimeoutTimer->isActive()) {
        m_gestureMoved = InputSystem::nowMs();
        m_view->m_gestureTimeoutTimer->stop();
    }
}

bool InputStage::notice(const QString& what)
{
    const bool hidden = what == QLatin1String("hidden");
    const bool cooldown = what == QLatin1String("cooldown");
    // DocumentViewport's hideEvent(), and coming back on Android and iOS
    if (hidden || cooldown) {
        m_view->m_gesture.reset();
    }
    if (hidden) {
        router().viewportHidden();
    } else if (cooldown) {
        router().startTouchCooldown();
    } else if (what == QLatin1String("focus-lost")) {
        router().focusLost();
    } else {
        return false;
    }
    if (!cooldown) {
        m_view->m_panTool->forgetDrag();
    }
    return true;
}

// ============================================================================
// InputTape
// ============================================================================

InputTape::InputTape(InputStage& stage) : m_stage(stage)
{
    stage.router().setTrace(this);
}

InputTape::~InputTape()
{
    m_stage.router().setTrace(nullptr);
    InputSystem::holdFingers(nullptr);
}

void InputTape::start(qint64 ns)
{
    m_start = ns;
    m_recording.steps.clear();
    m_lastView.clear();
    m_recording.viewSize = m_stage.view().size();
    m_recording.startPan = m_stage.view().panOffset();
    m_recording.startZoom = m_stage.view().zoomLevel();
    m_recording.platform = InputSystem::platform();
}

Step& InputTape::step(Step::Kind kind)
{
    Step next;
    next.kind = kind;
    next.ns = InputSystem::nowNs() - m_start;
    m_recording.steps.append(next);
    return m_recording.steps.last();
}

void InputTape::touch(const TouchFrame& frame)
{
    Step& now = step(Step::Touch);
    now.touch = frame;
    now.fingers = InputSystem::fingers();
    if (now.fingers.count >= 2 && !now.fingers.positions) {
        now.fingers.positions = InputSystem::fingerPositions(m_stage.view().host(), now.fingers.first,
                                                             now.fingers.second);
    }
    InputSystem::holdFingers(&now.fingers);  // until handled()
}

void InputTape::event(const QEvent& event)
{
    switch (event.type()) {
        case QEvent::TabletPress:
        case QEvent::TabletMove:
        case QEvent::TabletRelease: {
            const auto& pen = static_cast<const QTabletEvent&>(event);
            Step& now = step(Step::Pen);
            now.type = event.type();
            now.pos = pen.position();
            now.button = int(pen.button());
            now.buttons = int(pen.buttons());
            now.modifiers = int(pen.modifiers());
            now.pressure = pen.pressure();
            now.tilt = QPointF(pen.xTilt(), pen.yTilt());
            now.rotation = pen.rotation();
            const QPointingDevice* device = pen.pointingDevice();
            now.eraserTip = pen.pointerType() == QPointingDevice::PointerType::Eraser
                            || (device && device->name().contains(QLatin1String("eraser"), Qt::CaseInsensitive));
            now.penIsEraser = InputSystem::penIsEraser();
            break;
        }
        case QEvent::MouseButtonPress:
        case QEvent::MouseMove:
        case QEvent::MouseButtonRelease: {
            const auto& mouse = static_cast<const QMouseEvent&>(event);
            Step& now = step(Step::Mouse);
            now.type = event.type();
            now.pos = mouse.position();
            now.button = int(mouse.button());
            now.buttons = int(mouse.buttons());
            now.modifiers = int(mouse.modifiers());
            now.source = int(mouse.source());
            now.finger = mouse.pointerType() == QPointingDevice::PointerType::Finger;
            break;
        }
        case QEvent::Wheel: {
            const auto& wheel = static_cast<const QWheelEvent&>(event);
            Step& now = step(Step::Wheel);
            now.pos = wheel.position();
            now.angle = wheel.angleDelta();
            now.pixels = wheel.pixelDelta();
            now.phase = int(wheel.phase());
            now.buttons = int(wheel.buttons());
            now.modifiers = int(wheel.modifiers());
            break;
        }
        case QEvent::NativeGesture: {
            const auto& pinch = static_cast<const QNativeGestureEvent&>(event);
            Step& now = step(Step::Pinch);
            now.type = int(pinch.gestureType());
            now.pos = pinch.position();
            now.value = pinch.value();
            break;
        }
        case QEvent::KeyPress:
        case QEvent::KeyRelease: {
            const auto& key = static_cast<const QKeyEvent&>(event);
            Step& now = step(Step::Key);
            now.type = event.type();
            now.key = key.key();
            now.modifiers = int(key.modifiers());
            now.repeated = key.isAutoRepeat();
            break;
        }
        default:
            step(Step::Notice).text = QStringLiteral("event-%1").arg(int(event.type()));
            break;
    }
}

void InputTape::noticed(const QString& what) { step(Step::Notice).text = what; }

void InputTape::resized(QSize size)
{
    step(Step::Resize).size = size;
    handled();
}

void InputTape::end()
{
    step(Step::Notice).text = QStringLiteral("end");
    m_lastView.clear();  // always say it
    handled();
}

void InputTape::toTool(const PointerEvent& pe)
{
    if (m_recording.steps.isEmpty()) {
        return;
    }
    Step& now = m_recording.steps.last();
    const int type = now.type;
    const bool sameType =
        pe.type == PointerEvent::Press     ? type == QEvent::TabletPress || type == QEvent::MouseButtonPress
        : pe.type == PointerEvent::Release ? type == QEvent::TabletRelease || type == QEvent::MouseButtonRelease
                                           : type == QEvent::TabletMove || type == QEvent::MouseMove;
    const bool pen = now.kind == Step::Pen && pe.source == PointerEvent::Stylus;
    const bool mouse = now.kind == Step::Mouse && pe.source == PointerEvent::Mouse;
    if (sameType && pe.viewportPos == now.pos && !pe.isEraser
        && ((pen && qFuzzyCompare(1 + pe.pressure, 1 + now.pressure)) || (mouse && pe.pressure == 1.0))) {
        now.results << QStringLiteral("tool");  // just what came in
        return;
    }
    static const char* const kTypes[] = {"press", "move", "release"};
    static const char* const kSources[] = {"mouse", "pen", "touch", "unknown"};
    now.results << QStringLiteral("tool %1 %2 %3 %4 %5%6")
                       .arg(QLatin1String(kTypes[pe.type]), QLatin1String(kSources[pe.source]))
                       .arg(pe.viewportPos.x(), 0, 'f', 3)
                       .arg(pe.viewportPos.y(), 0, 'f', 3)
                       .arg(pe.pressure, 0, 'f', 3)
                       .arg(QLatin1String(pe.isEraser ? " eraser" : ""));
}

void InputTape::handled()
{
    InputSystem::holdFingers(nullptr);
    if (m_recording.steps.isEmpty()) {
        return;
    }
    const InputRouter::Shown shown = m_stage.router().shown();
    const char* gesture = shown.coasting                         ? "coast"
                          : shown.gesture == ViewGesture::Pan    ? "pan"
                          : shown.gesture == ViewGesture::Zoom   ? "zoom"
                                                                 : "rest";
    const QString view = QStringLiteral("view %1 %2 %3 %4")
                             .arg(QLatin1String(gesture))
                             .arg(shown.pan.x(), 0, 'f', 3)
                             .arg(shown.pan.y(), 0, 'f', 3)
                             .arg(shown.zoom, 0, 'f', 6);
    if (view != m_lastView) {
        m_recording.steps.last().results << view;
        m_lastView = view;
    }
    if (onStep) {
        onStep();
    }
}

// ============================================================================
// InputPlayer
// ============================================================================

namespace InputPlayer {

namespace {

constexpr qint64 kFrameNs = 1000000000 / 60;

/// While it lives, a recording answers instead of the system.
class AnswersInstead {
public:
    explicit AnswersInstead(const InputSystem::Answers& answers) { InputSystem::answerWith(&answers); }
    ~AnswersInstead() { InputSystem::answerWith(nullptr); }
    Q_DISABLE_COPY(AnswersInstead)
};

const QPointingDevice* deviceFor(const Step& step)
{
    using Type = QInputDevice::DeviceType;
    using Tip = QPointingDevice::PointerType;
    static const QPointingDevice pen(QStringLiteral("recorded pen"), 9101, Type::Stylus, Tip::Pen,
                                     QInputDevice::Capability::Position, 1, 3);
    static const QPointingDevice eraser(QStringLiteral("recorded eraser"), 9102, Type::Stylus, Tip::Eraser,
                                        QInputDevice::Capability::Position, 1, 3);
    static const QPointingDevice mouse(QStringLiteral("recorded mouse"), 9103, Type::Mouse, Tip::Generic,
                                       QInputDevice::Capability::Position, 1, 3);
    static const QPointingDevice finger(QStringLiteral("recorded finger"), 9104, Type::TouchScreen, Tip::Finger,
                                        QInputDevice::Capability::Position, 10, 0);
    if (step.kind == Step::Pen) {
        return step.eraserTip ? &eraser : &pen;
    }
    return step.finger ? &finger : &mouse;
}

void send(InputStage& stage, InputTape& tape, const Step& step)
{
    InputRouter& router = stage.router();
    const auto type = QEvent::Type(step.type);
    const auto button = Qt::MouseButton(step.button);
    const auto buttons = Qt::MouseButtons::fromInt(step.buttons);
    const auto modifiers = Qt::KeyboardModifiers::fromInt(step.modifiers);
    const QPointF global = CanvasWidget::of(stage.view()).mapToGlobal(step.pos);
    switch (step.kind) {
        case Step::Touch:
            router.touch(step.touch);
            break;
        case Step::Pen: {
            QTabletEvent event(type, deviceFor(step), step.pos, global, step.pressure,
                               float(step.tilt.x()), float(step.tilt.y()), 0.0f, step.rotation, 0.0f,
                               modifiers, button, buttons);
            router.tablet(&event);
            break;
        }
        case Step::Mouse: {
            QMouseEvent event(type, step.pos, step.pos, global, button, buttons, modifiers,
                              Qt::MouseEventSource(step.source), deviceFor(step));
            type == QEvent::MouseButtonPress     ? router.mousePress(&event)
            : type == QEvent::MouseButtonRelease ? router.mouseRelease(&event)
                                                 : router.mouseMove(&event);
            break;
        }
        case Step::Wheel: {
            QWheelEvent event(step.pos, global, step.pixels, step.angle, buttons, modifiers,
                              Qt::ScrollPhase(step.phase), false);
            router.wheel(&event);
            break;
        }
        case Step::Pinch: {
            QNativeGestureEvent event(Qt::NativeGestureType(step.type), deviceFor(step), 2, step.pos,
                                      step.pos, global, step.value, QPointF());
            router.gestureEvent(&event);
            break;
        }
        case Step::Key: {
            QKeyEvent event(type, step.key, modifiers, QString(), step.repeated);
            type == QEvent::KeyPress ? router.keyPress(&event) : router.keyRelease(&event);
            break;
        }
        case Step::Notice:
            if (step.text == QLatin1String("end")) {
                tape.end();
            } else if (!stage.notice(step.text)) {
                tape.noticed(step.text);  // only worth knowing, such as "pen-near"
                tape.handled();
            }
            break;
        case Step::Resize:
            CanvasWidget::of(stage.view()).resize(step.size);
            tape.resized(step.size);
            break;
    }
}

struct View {
    QString gesture;
    QPointF pan;
    qreal zoom = 0.0;
};

/// Takes over the view of @p results, if they have one. @return what the tool got.
QStringList follow(const QStringList& results, View* view)
{
    QStringList tools;
    for (const QString& result : results) {
        const QStringList words = result.split(QLatin1Char(' '));
        if (words.size() == 5 && words[0] == QLatin1String("view")) {
            *view = {words[1], QPointF(words[2].toDouble(), words[3].toDouble()), words[4].toDouble()};
        } else {
            tools << result;
        }
    }
    return tools;
}

} // namespace

InputRecording play(const InputRecording& recording)
{
    InputSystem::Answers answers;
    answers.platform = recording.platform;
    const AnswersInstead instead(answers);

    InputStage stage;
    CanvasWidget::of(stage.view()).resize(recording.viewSize);
    CanvasWidget::of(stage.view()).show();
    stage.settle(recording.startPan, recording.startZoom);

    InputTape tape(stage);
    tape.start(0);
    tape.recording().device = recording.device;
    tape.recording().gesture = recording.gesture;

    qint64 frame = 0;
    for (const Step& step : recording.steps) {
        for (; frame < step.ns; frame += kFrameNs) {
            answers.nowNs = frame;
            stage.frame();
        }
        answers.nowNs = step.ns;
        answers.fingers = step.fingers;
        answers.penIsEraser = step.penIsEraser;
        stage.beforeEvent();
        send(stage, tape, step);
        stage.afterEvent();
    }
    return tape.recording();
}

Comparison compare(const InputRecording& before, const InputRecording& after, qreal tolerancePx)
{
    Comparison result;
    View was;
    View is;
    const auto note = [&result](int step, const QString& what) {
        if (result.first.isEmpty()) {
            result.first = QStringLiteral("event %1: %2").arg(step + 1).arg(what);
        }
    };
    result.steps = int(qMin(before.steps.size(), after.steps.size()));
    if (before.steps.size() != after.steps.size()) {
        ++result.tools;
        note(result.steps, QStringLiteral("%1 events instead of %2")
                               .arg(after.steps.size()).arg(before.steps.size()));
    }
    for (int i = 0; i < result.steps; ++i) {
        const QStringList toolsBefore = follow(before.steps[i].results, &was);
        const QStringList toolsAfter = follow(after.steps[i].results, &is);
        if (toolsBefore != toolsAfter) {
            ++result.tools;
            note(i, QStringLiteral("the tool got \"%1\" instead of \"%2\"")
                        .arg(toolsAfter.join(QLatin1String("; ")), toolsBefore.join(QLatin1String("; "))));
        }
        if (was.gesture != is.gesture) {
            ++result.gestures;
            note(i, QStringLiteral("%1 instead of %2").arg(is.gesture, was.gesture));
        }
        // In pixels: what is off at the corner of a view of 1000 pixels
        const QPointF pan = is.pan - was.pan;
        const qreal off = std::hypot(pan.x(), pan.y()) * was.zoom
                          + (was.zoom > 0.0 ? std::abs(is.zoom / was.zoom - 1.0) * 1000.0 : 0.0);
        result.farthest = qMax(result.farthest, off);
        if (off > tolerancePx) {
            ++result.moved;
            note(i, QStringLiteral("the view is %1 pixels off").arg(off, 0, 'f', 2));
        }
    }
    return result;
}

QString Comparison::summary() const
{
    if (same()) {
        return QStringLiteral("same (%1 events)").arg(steps);
    }
    return QStringLiteral("DIFFERENT in %1 events: view elsewhere %2 (up to %3 px), other gesture %4, tool %5; %6")
        .arg(steps).arg(moved).arg(farthest, 0, 'f', 1).arg(gestures).arg(tools).arg(first);
}

int run(const QString& path, bool accept)
{
    QStringList files;
    if (QFileInfo(path).isDir()) {
        QDirIterator it(path, {QStringLiteral("*.input")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            files << it.next();
        }
        files.sort();
    } else {
        files << path;
    }
    int problems = 0;
    for (const QString& file : files) {
        InputRecording recording;
        QString error;
        QString line;
        if (!InputRecording::load(file, &recording, &error)) {
            line = QStringLiteral("can't be read: ") + error;
            ++problems;
        } else {
            const InputRecording today = play(recording);
            const Comparison comparison = compare(recording, today);
            line = comparison.summary();
            if (!comparison.same()) {
                ++problems;
                if (accept) {
                    line += today.save(file) ? QStringLiteral("; noted") : QStringLiteral("; COULD NOT BE SAVED");
                }
            }
        }
        printf("%s: %s\n", qPrintable(QFileInfo(file).fileName()), qPrintable(line));
        fflush(stdout);
    }
    return files.isEmpty() ? 2 : problems > 0 && !accept ? 1 : 0;
}

} // namespace InputPlayer
