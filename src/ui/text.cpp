#include "text.h"

#include "text_config.h"

#include <system_error>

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

std::vector<std::filesystem::path> fontDirs()
{
    std::vector<std::filesystem::path> dirs;

    std::error_code ec;
    auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec)
    {
        dirs.push_back(exe.parent_path().parent_path() / "share" / "raydash" / "fonts");
    }

    dirs.emplace_back(RAYDASH_SOURCE_FONT_DIR);
    return dirs;
}

std::optional<std::filesystem::path> findFont(const std::string& font, const std::vector<std::filesystem::path>& dirs)
{
    if (font.find('/') != std::string::npos)
    {
        return std::filesystem::path(font);
    }

    if (font.empty())
    {
        return std::nullopt;
    }

    for (const auto& dir : dirs)
    {
        for (const auto& candidate : {dir / font, dir / (font + ".ttf")})
        {
            std::error_code ec;
            if (std::filesystem::is_regular_file(candidate, ec))
            {
                return candidate;
            }
        }
    }

    return std::nullopt;
}

bool load(const std::string& path)
{
    unload();

    Font font = LoadFontEx(path.c_str(), kBaseSize, nullptr, 0);
    // On failure raylib hands back its built-in default font rather than an invalid one, so
    // compare textures to tell the two apart. Keep gLoaded false: unload() must not free it.
    if (font.texture.id == GetFontDefault().texture.id)
    {
        return false;
    }

    gFont = font;
    GenTextureMipmaps(&gFont.texture);
    SetTextureFilter(gFont.texture, TEXTURE_FILTER_TRILINEAR);
    gLoaded = true;
    return true;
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
