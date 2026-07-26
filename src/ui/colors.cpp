#include "colors.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

namespace ui
{

namespace
{

// Lowercases and drops separators so "sky_blue", "Sky Blue" and "SKYBLUE" all compare equal.
std::string normalize(const std::string& name)
{
    std::string out;
    out.reserve(name.size());

    for (char c : name)
    {
        if (c == ' ' || c == '_' || c == '-')
        {
            continue;
        }

        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }

    return out;
}

// raylib's full palette, keyed by its own constant names.
constexpr std::array<std::pair<const char*, Color>, 26> kColors = {{
    {"lightgray", LIGHTGRAY}, {"gray", GRAY},         {"darkgray", DARKGRAY},
    {"yellow", YELLOW},       {"gold", GOLD},         {"orange", ORANGE},
    {"pink", PINK},           {"red", RED},           {"maroon", MAROON},
    {"green", GREEN},         {"lime", LIME},         {"darkgreen", DARKGREEN},
    {"skyblue", SKYBLUE},     {"blue", BLUE},         {"darkblue", DARKBLUE},
    {"purple", PURPLE},       {"violet", VIOLET},     {"darkpurple", DARKPURPLE},
    {"beige", BEIGE},         {"brown", BROWN},       {"darkbrown", DARKBROWN},
    {"white", WHITE},         {"black", BLACK},       {"blank", BLANK},
    {"magenta", MAGENTA},     {"raywhite", RAYWHITE},
}};

} // anonymous namespace

std::optional<Color> colorFromName(const std::string& name)
{
    const std::string key = normalize(name);

    auto found = std::find_if(kColors.begin(), kColors.end(), [&](const auto& entry) { return key == entry.first; });

    if (found == kColors.end())
    {
        return std::nullopt;
    }

    return found->second;
}

} // namespace ui
