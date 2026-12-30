#pragma once

// ============================================================================
// MacMenuBar - the menu bar of the Mac (macOS only)
// ============================================================================
// Shows actions by name, with ShortcutManager's texts and keys. What they do, in the
// window in use, is up to Actions.
// ============================================================================

#include <QtGlobal>

#ifdef Q_OS_MACOS

namespace MacMenuBar {

/// Once, after the window, which brings most of the actions. It stays until the app ends, also without a window.
void create();

} // namespace MacMenuBar

#endif
