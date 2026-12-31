// ============================================================================
// InputSystem - Implementation
// ============================================================================

#include "InputSystem.h"

#include "../platform/PlatformServices.h"

#include <QElapsedTimer>

#include <optional>

namespace InputSystem {

namespace {

const Answers* s_answers = nullptr;
std::optional<Fingers> s_held;

} // namespace

Platform platform()
{
    if (s_answers) {
        return s_answers->platform;
    }
#if defined(Q_OS_ANDROID)
    return Platform::Android;
#elif defined(Q_OS_IOS)
    return Platform::IOS;
#elif defined(Q_OS_MACOS)
    return Platform::MacOS;
#else
    return Platform::Other;
#endif
}

qint64 nowNs()
{
    if (s_answers) {
        return s_answers->nowNs;
    }
    static const QElapsedTimer clock = [] {
        QElapsedTimer started;
        started.start();
        return started;
    }();
    return clock.nsecsElapsed();
}

Fingers fingers()
{
    if (s_held) {
        return *s_held;
    }
    if (s_answers) {
        return s_answers->fingers;
    }
    return PlatformServices::instance().fingers();
}

bool fingerPositions(const CanvasHost& canvas, QPointF& first, QPointF& second)
{
    if (s_held) {
        first = s_held->first;
        second = s_held->second;
        return s_held->positions;
    }
    if (s_answers) {
        first = s_answers->fingers.first;
        second = s_answers->fingers.second;
        return s_answers->fingers.positions;
    }
    return PlatformServices::instance().fingerPositions(canvas, first, second);
}

bool penIsEraser()
{
    if (s_answers) {
        return s_answers->penIsEraser;
    }
    return PlatformServices::instance().penIsEraser();
}

void answerWith(const Answers* answers)
{
    s_answers = answers;
}

void holdFingers(const Fingers* fingers)
{
    s_held = fingers ? std::optional<Fingers>(*fingers) : std::nullopt;
}

} // namespace InputSystem
