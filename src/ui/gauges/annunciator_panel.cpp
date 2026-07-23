#include "annunciator_panel.h"

#include "annunciator/annunciator.h"
#include "ui/text.h"

#include <algorithm>
#include <format>

namespace ui
{

namespace
{

// Gap between cells, as a fraction of the smaller cell dimension
constexpr float cellPadding = 0.06f;

// Fraction of the cell height used by the text
constexpr float textHeight = 0.62f;

struct CellColors
{
    Color background;
    Color foreground;
};

CellColors colorsFor(annunciator::Level level)
{
    switch (level)
    {
    case annunciator::Level::Critical: return {Color{200, 30, 30, 255}, WHITE};
    case annunciator::Level::Warn: return {Color{220, 150, 20, 255}, BLACK};
    case annunciator::Level::Info: return {Color{60, 60, 70, 255}, LIGHTGRAY};
    }

    return {DARKGRAY, WHITE};
}

} // anonymous namespace

AnnunciatorPanel::AnnunciatorPanel(const annunciator::Annunciator& source,
                                   const nlohmann::json& j,
                                   Vector2 position,
                                   Vector2 size)
    : source_(source)
    , position_(position)
    , size_(size)
    , rows_(std::max(1, j.value<int>("rows", 3)))
    , columns_(std::max(1, j.value<int>("columns", 1)))
    , blinkCritical_(j.value<bool>("blink_critical", true))
    , blinkMs_(std::max(1, j.value<int>("blink_ms", 500)))
    , showEmpty_(j.value<bool>("show_empty", false))
{
}

void AnnunciatorPanel::drawCell(int index, const char* text, Color background, Color foreground) const
{
    const float cellWidth = size_.x / columns_;
    const float cellHeight = size_.y / rows_;

    const float padding = std::min(cellWidth, cellHeight) * cellPadding;

    const float x = position_.x + (index % columns_) * cellWidth + padding / 2;
    const float y = position_.y + (index / columns_) * cellHeight + padding / 2;
    const float w = cellWidth - padding;
    const float h = cellHeight - padding;

    if (text == nullptr)
    {
        DrawRectangleLinesEx(Rectangle{x, y, w, h}, 2, Color{50, 50, 50, 255});
        return;
    }

    DrawRectangleRec(Rectangle{x, y, w, h}, background);

    // Shrink the text if it would overflow the cell horizontally
    int fontSize = static_cast<int>(h * textHeight);
    const float maxTextWidth = w - padding;
    while (fontSize > 1 && ui::text::measure(text, static_cast<float>(fontSize)) > maxTextWidth)
    {
        fontSize--;
    }

    const int textWidth = static_cast<int>(ui::text::measure(text, static_cast<float>(fontSize)));
    ui::text::draw(text,
                   {x + (w - static_cast<float>(textWidth)) / 2, y + (h - static_cast<float>(fontSize)) / 2},
                   static_cast<float>(fontSize),
                   foreground);
}

void AnnunciatorPanel::draw() const
{
    const auto& active = source_.active();
    const int cells = rows_ * columns_;

    const bool overflow = static_cast<int>(active.size()) > cells;

    // Reserve the last cell for the overflow indicator when we cannot fit everything
    const int shown = overflow ? cells - 1 : static_cast<int>(active.size());

    // Blink phase is shared by every critical cell so they flash together
    const bool blinkOff = blinkCritical_ && (static_cast<long long>(GetTime() * 1000) / blinkMs_) % 2 == 1;

    for (int i = 0; i < shown; i++)
    {
        const auto& annunciation = active[i];
        auto colors = colorsFor(annunciation.level);

        if (annunciation.level == annunciator::Level::Critical && blinkOff)
        {
            colors.background = Color{60, 10, 10, 255};
        }

        const std::string text = annunciation.acknowledged ? annunciation.text + " (acknowledged)" : annunciation.text;
        drawCell(i, text.c_str(), colors.background, colors.foreground);
    }

    if (overflow)
    {
        const auto text = std::format("+{} MORE", active.size() - shown);
        drawCell(cells - 1, text.c_str(), Color{60, 60, 70, 255}, LIGHTGRAY);
    }
    else if (showEmpty_)
    {
        for (int i = shown; i < cells; i++)
        {
            drawCell(i, nullptr, BLANK, BLANK);
        }
    }
}

} // namespace ui
