// ============================================================================
// MacServices
// ============================================================================

#include "MacPlatformHelper.h"
#include "../platform/PlatformServices.h"

namespace {

class MacServices final : public PlatformServices
{
public:
    /// AppKit rather than the palette, which only follows if Qt picked up the appearance.
    bool isDark() const override { return MacPlatformHelper::isDarkMode(); }
};

} // namespace

std::unique_ptr<PlatformServices> makePlatformServices()
{
    return std::make_unique<MacServices>();
}
