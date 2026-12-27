// ============================================================================
// InputSystem - Implementation
// ============================================================================

#include "InputSystem.h"

#include <QElapsedTimer>
#include <QWidget>

#include <optional>

#ifdef Q_OS_ANDROID
#include <QJniEnvironment>
#include <QJniObject>
#endif
#ifdef Q_OS_IOS
#include "../ios/IOSTouchTracker.h"
#endif

namespace InputSystem {

namespace {

const Answers* s_answers = nullptr;
std::optional<Fingers> s_held;

#ifdef Q_OS_ANDROID
constexpr const char* kActivity = "org/speedynote/app/SpeedyNoteActivity";

/// Of the first two fingers, in physical pixels of the screen.
bool androidFingerPositions(QPointF& pos1, QPointF& pos2)
{
    QJniEnvironment env;
    jclass activityClass = env->FindClass(kActivity);
    if (!activityClass) return false;

    jmethodID method = env->GetStaticMethodID(activityClass, "getNativeTouchPositions", "()[F");
    if (!method) {
        env->DeleteLocalRef(activityClass);
        return false;
    }

    jfloatArray result = (jfloatArray)env->CallStaticObjectMethod(activityClass, method);
    env->DeleteLocalRef(activityClass);  // No longer needed
    if (!result) return false;

    // x1, y1, x2, y2
    if (env->GetArrayLength(result) < 4) {
        env->DeleteLocalRef(result);
        return false;
    }
    jfloat positions[4] = {};
    env->GetFloatArrayRegion(result, 0, 4, positions);
    env->DeleteLocalRef(result);

    pos1 = QPointF(positions[0], positions[1]);
    pos2 = QPointF(positions[2], positions[3]);
    return true;
}

// The method that says whether the eraser end is in use (BUG-A008). Looking it up
// takes 20-50 ms on slow devices, so it is done once, while the pen still hovers.
jclass s_eraserClass = nullptr;
jmethodID s_eraserMethod = nullptr;
bool s_eraserLookedUp = false;
#endif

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
    Fingers now;
#if defined(Q_OS_ANDROID)
    now.count = int(QJniObject::callStaticMethod<jint>(kActivity, "getNativeTouchCount", "()I"));
    now.ageMs = qint64(QJniObject::callStaticMethod<jlong>(kActivity, "getTimeSinceLastTouch", "()J"));
#elif defined(Q_OS_IOS)
    now.count = IOSTouchTracker::getNativeTouchCount();
    now.ageMs = IOSTouchTracker::getTimeSinceLastTouch();
#endif
    return now;
}

bool fingerPositions(const QWidget& view, QPointF& first, QPointF& second)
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
#if defined(Q_OS_ANDROID)
    if (!androidFingerPositions(first, second)) {
        return false;
    }
    const QPointF origin = view.mapToGlobal(QPointF(0, 0));
    const qreal dpr = view.devicePixelRatio();
    first = first / dpr - origin;
    second = second / dpr - origin;
    return true;
#elif defined(Q_OS_IOS)
    if (!IOSTouchTracker::getNativeTouchPositions(first, second)) {
        return false;
    }
    first = view.mapFromGlobal(first);
    second = view.mapFromGlobal(second);
    return true;
#else
    Q_UNUSED(view);
    Q_UNUSED(first);
    Q_UNUSED(second);
    return false;
#endif
}

void preparePenIsEraser()
{
#ifdef Q_OS_ANDROID
    if (s_eraserLookedUp) {
        return;
    }
    s_eraserLookedUp = true;

    QJniEnvironment env;
    jclass localClass = env->FindClass(kActivity);
    if (localClass) {
        s_eraserClass = static_cast<jclass>(env->NewGlobalRef(localClass));
        s_eraserMethod = env->GetStaticMethodID(s_eraserClass, "isEraserToolActive", "()Z");
        env->DeleteLocalRef(localClass);
    }
#endif
}

bool penIsEraser()
{
    if (s_answers) {
        return s_answers->penIsEraser;
    }
#ifdef Q_OS_ANDROID
    preparePenIsEraser();
    if (s_eraserClass && s_eraserMethod) {
        QJniEnvironment env;
        return env->CallStaticBooleanMethod(s_eraserClass, s_eraserMethod);
    }
#endif
    return false;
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
