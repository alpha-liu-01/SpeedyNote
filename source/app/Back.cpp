// ============================================================================
// Back - Implementation
// ============================================================================

#include "Back.h"

#include "../platform/PlatformServices.h"

#include <utility>

namespace Back {

static std::function<bool()> s_handler;

void setHandler(std::function<bool()> handler) { s_handler = std::move(handler); }

bool go() { return (s_handler && s_handler()) || PlatformServices::instance().toBackground(); }

} // namespace Back
