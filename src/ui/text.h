#pragma once

#include <raylib.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ui::text
{

// Name of the font used when config.json doesn't set one.
inline constexpr const char* kDefaultFont = "B612-Regular";

// Directories searched for fonts by name, in order: <exe dir>/../share/raydash/fonts (where
// `cmake --install` puts them, e.g. /opt/raydash), then the source tree's assets/ (so a build
// run straight from build/ works without installing).
std::vector<std::filesystem::path> fontDirs();

// Resolves a config `font` value to a file. A value containing '/' is a path, used as is.
// Anything else is a font name: the first of <dir>/<name> and <dir>/<name>.ttf that exists,
// searching `dirs` in order. nullopt if nothing matches.
std::optional<std::filesystem::path> findFont(const std::string& font, const std::vector<std::filesystem::path>& dirs);

// Loads the font used to draw all gauge text.
// Must be called after InitWindow() (needs a GL context to build the texture). Safe to call
// again with a different path -- e.g. after a config.json reload -- it replaces the
// previously loaded font. Returns false if the file couldn't be loaded, leaving raylib's
// default font in use.
bool load(const std::string& path);

// Releases the font texture. Call before CloseWindow().
void unload();

// Draws text with the loaded font. Falls back to raylib's default font if load() hasn't
// run yet, so any caller outside the windowed app (e.g. a future headless renderer) is safe.
void draw(const char* s, Vector2 pos, float fontSize, Color color);

// Measures text with the same font and spacing used by draw(), so callers that need to
// fit or center text (e.g. the annunciator's shrink-to-fit loop) stay in sync with what's
// actually drawn.
float measure(const char* s, float fontSize);

} // namespace ui::text
