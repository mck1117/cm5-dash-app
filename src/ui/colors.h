#pragma once

#include <raylib.h>

#include <optional>
#include <string>

namespace ui
{

// Looks up one of raylib's named colors, so configs can say "yellow" instead of an RGB
// triple. Matching ignores case, spaces and underscores, so "skyblue", "SkyBlue" and
// "sky_blue" all resolve. Returns nullopt for unknown names, leaving the caller to log
// the bad value and pick its own fallback.
std::optional<Color> colorFromName(const std::string& name);

} // namespace ui
