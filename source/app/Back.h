#pragma once

// ============================================================================
// Back - Android's Back button and gesture
// ============================================================================
// One step at a time: the open menu or dialog, then in a notebook the search, the
// sidebars, what the tool has started or selected, and the notebook itself, which
// is saved. In the launcher the selection, then the app goes to the background.
// ============================================================================

#include <functional>

namespace Back {

/// The window answers: false if it has nothing left to go back from.
void setHandler(std::function<bool()> handler);

/// @return false if there was nothing left to go back from.
bool go();

} // namespace Back
