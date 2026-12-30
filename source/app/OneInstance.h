#pragma once

// ============================================================================
// OneInstance - SpeedyNote runs once, and a second start hands over its file
// ============================================================================
// On the desktop only. Android, iOS and HarmonyOS see to it themselves.
// ============================================================================

#include <QString>

#include <functional>

class QObject;

namespace OneInstance {

/// Another one runs already. If not, this is the one from now on.
bool isRunning();
/// Gives the other one a file, or nothing, and lets it come to the front.
bool send(const QString& path);
/// @p open is called with what others were started with, for as long as @p window lives.
void listen(QObject* window, std::function<void(const QString& path)> open);
/// Before the end.
void leave();

} // namespace OneInstance
