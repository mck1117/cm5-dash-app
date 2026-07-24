#include "text.h"

#include "text_config.h"

namespace ui::text
{

namespace
{

// Size the atlas is baked at. Runtime draw sizes below this scale down cleanly via the
// generated mipmaps; sizes above it will soften slightly (bump this if that's visible).
constexpr int kBaseSize = 256;

// B612 (the bundled default) keeps digits tabular width even though the face is otherwise
// proportional, so no extra letter-spacing is needed. Left at 0 for other fonts too, since
// none of the gauges need custom tracking.
constexpr float kSpacing = 0.0f;

Font gFont{};
bool gLoaded = false;

// Font is a small POD handle (texture id, glyph table pointer, ...); returning by value just
// copies the handle, not the GPU resources it points to.
Font activeFont()
{
    return gLoaded ? gFont : GetFontDefault();
}

} // anonymous namespace

const char* defaultPath()
{
    return RAYDASH_FONT_PATH;
}

void load(const std::string& path)
{
    unload();

    gFont = LoadFontEx(path.c_str(), kBaseSize, nullptr, 0);
    GenTextureMipmaps(&gFont.texture);
    SetTextureFilter(gFont.texture, TEXTURE_FILTER_TRILINEAR);
    gLoaded = true;
}

void unload()
{
    if (!gLoaded)
    {
        return;
    }

    UnloadFont(gFont);
    gFont = Font{};
    gLoaded = false;
}

void draw(const char* s, Vector2 pos, float fontSize, Color color)
{
    DrawTextEx(activeFont(), s, pos, fontSize, kSpacing, color);
}

float measure(const char* s, float fontSize)
{
    return MeasureTextEx(activeFont(), s, fontSize, kSpacing).x;
}

} // namespace ui::text
