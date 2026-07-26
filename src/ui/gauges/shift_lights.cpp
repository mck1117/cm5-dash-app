#include "shift_lights.h"
#include "data/channel.h"
#include "ui/colors.h"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace ui
{

namespace
{

// Gap between blocks, as a fraction of the smaller block dimension
constexpr float blockPadding = 0.12f;

constexpr int defaultCount = 8;

// Green for the first third, yellow for the second, red for the last -- the layout every
// shift light bar uses, so it reads correctly with no "colors" in the config at all.
Color defaultColor(int index, int count)
{
    switch (index * 3 / count)
    {
    case 0: return GREEN;
    case 1: return YELLOW;
    default: return RED;
    }
}

std::vector<Color> parseColors(const nlohmann::json& j)
{
    // An explicit color list also sets how many blocks there are; that keeps the two from
    // disagreeing, and naming every block is already the verbose option.
    if (j.contains("colors"))
    {
        std::vector<Color> colors;

        for (const auto& entry : j.at("colors"))
        {
            const auto name = entry.get<std::string>();

            if (auto color = colorFromName(name))
            {
                colors.push_back(*color);
            }
            else
            {
                std::cout << "shift_lights: unknown color: " << name << std::endl;
                colors.push_back(WHITE);
            }
        }

        if (!colors.empty())
        {
            return colors;
        }

        std::cout << "shift_lights: empty colors list, using the default scheme" << std::endl;
    }

    const int count = std::max(1, j.value<int>("count", defaultCount));

    std::vector<Color> colors;
    colors.reserve(static_cast<size_t>(count));

    for (int i = 0; i < count; i++)
    {
        colors.push_back(defaultColor(i, count));
    }

    return colors;
}

} // anonymous namespace

ShiftLights::ShiftLights(const data::Channel& channel, const nlohmann::json& j, Vector2 position, Vector2 size)
    : channel_(channel)
    , position_(position)
    , size_(size)
    , min_(j.value<double>("min", 0.0))
    , max_(j.value<double>("max", 100.0))
    , flash_(j.value<double>("flash", j.value<double>("max", 100.0)))
    , colors_(parseColors(j))
    , flashColor_(colorFromName(j.value<std::string>("flash_color", "blue")).value_or(BLUE))
    , flashMs_(std::max(1, j.value<int>("flash_ms", 100)))
{
}

int ShiftLights::litBlocks(double value) const
{
    if (value < min_)
    {
        return 0;
    }

    // At or above the shift point everything is lit, which also covers max <= min.
    if (value >= max_)
    {
        return count();
    }

    if (count() == 1)
    {
        return 1;
    }

    // Block i lights at min + i * step, so block 0 lights at min and the last at max.
    const double step = (max_ - min_) / (count() - 1);
    const int lit = static_cast<int>(std::floor((value - min_) / step)) + 1;

    return std::clamp(lit, 0, count());
}

bool ShiftLights::flashing(double value) const
{
    return value >= flash_;
}

Rectangle ShiftLights::blockRect(int index) const
{
    const float blockWidth = size_.x / count();
    const float padding = std::min(blockWidth, size_.y) * blockPadding;

    return {
        position_.x + index * blockWidth + padding / 2,
        position_.y + padding / 2,
        blockWidth - padding,
        size_.y - padding,
    };
}

void ShiftLights::draw() const
{
    auto val = channel_.get();
    if (!val)
    {
        // red X of doom, across the whole gauge
        DrawLineEx(position_, {position_.x + size_.x, position_.y + size_.y}, 5, RED);
        DrawLineEx({position_.x, position_.y + size_.y}, {position_.x + size_.x, position_.y}, 5, RED);
        return;
    }

    const int lit = litBlocks(*val);
    const bool flash = flashing(*val);

    // One phase for the whole strip so every block flashes together.
    const bool flashOff = flash && (static_cast<long long>(GetTime() * 1000) / flashMs_) % 2 == 1;

    for (int i = 0; i < count(); i++)
    {
        const Rectangle rect = blockRect(i);

        if (i >= lit || flashOff)
        {
            DrawRectangleLinesEx(rect, 2, Color{50, 50, 50, 255});
            continue;
        }

        DrawRectangleRec(rect, flash ? flashColor_ : blockColor(i));
    }
}

} // namespace ui
