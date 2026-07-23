#pragma once

#include <raylib.h>

namespace ui::text
{

// Loads the bundled TrueType font as a large atlas with mipmaps, so it stays crisp when
// gauges draw it at a wide range of runtime-computed sizes. Must be called after
// InitWindow() (needs a GL context to build the texture). Safe to call more than once.
void load();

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
