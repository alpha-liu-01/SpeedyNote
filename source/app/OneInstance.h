#pragma once

// ============================================================================
// OneInstance - SpeedyNote runs once, and a second start hands over its file
// ============================================================================
// On the desktop only. Android, iOS and HarmonyOS see to it themselves.
// ============================================================================

#include <QStringList>

#include <functional>

class QObject;

namespace OneInstance {

/// Another one runs already, or is starting: then this waits until it listens.
/// If not, this is the one from now on.
bool isRunning();
/// Gives the other one files, or nothing, and lets it come to the front.
bool send(const QStringList& paths);
/// @p open is called with what others were started with, for as long as @p window lives.
void listen(QObject* window, std::function<void(const QStringList& paths)> open);
/// Before the end.
void leave();

} // namespace OneInstance
