#include "channel_table.h"

#include "data/channel.h"
#include "ui/text.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

namespace
{

// Cells read as "name        value unit", so they want to be much wider than they are
// tall. Biasing wide keeps the text large: a cell that is too narrow forces the
// shrink-to-fit in drawCell(), while a cell that is too wide costs nothing.
constexpr float kTargetAspect = 9.0f;
constexpr int kMaxColumns = 8;

// Keeps text sane when there are only a handful of channels and each cell is huge.
constexpr float kMaxFontSize = 48.0f;

// Alternating row tint, just enough to let the eye track across a wide cell.
constexpr Color kRowShade = {24, 24, 24, 255};

std::vector<data::Channel*> sortedChannels(const data::ChannelProvider& channels)
{
    auto result = channels.getChannels();

    std::sort(result.begin(),
              result.end(),
              [](const data::Channel* a, const data::Channel* b) { return a->name() < b->name(); });

    return result;
}

} // anonymous namespace

namespace ui
{

ChannelTable::ChannelTable(const data::ChannelProvider& channels, Vector2 position, Vector2 size)
    : channels_(sortedChannels(channels))
    , position_(position)
    , size_(size)
{
    if (channels_.empty() || size_.x <= 0.0f || size_.y <= 0.0f)
    {
        return;
    }

    const int count = static_cast<int>(channels_.size());

    // Pick the column count whose resulting cell shape lands closest to kTargetAspect.
    // Scoring in log space so "twice as wide as wanted" and "half as wide" cost the same.
    float bestScore = std::numeric_limits<float>::max();

    for (int columns = 1; columns <= kMaxColumns && columns <= count; columns++)
    {
        const int rows = (count + columns - 1) / columns;
        const float aspect = (size_.x / static_cast<float>(columns)) / (size_.y / static_cast<float>(rows));
        const float score = std::abs(std::log(aspect / kTargetAspect));

        if (score < bestScore)
        {
            bestScore = score;
            columns_ = columns;
            rows_ = rows;
        }
    }
}

void ChannelTable::draw() const
{
    if (channels_.empty())
    {
        const char* message = "NO CHANNELS";
        const float fontSize = std::min(size_.y * 0.2f, kMaxFontSize);
        const float width = ui::text::measure(message, fontSize);

        ui::text::draw(message,
                       {position_.x + (size_.x - width) / 2.0f, position_.y + (size_.y - fontSize) / 2.0f},
                       fontSize,
                       RED);
        return;
    }

    const float cellWidth = size_.x / static_cast<float>(columns_);
    const float cellHeight = size_.y / static_cast<float>(rows_);
    const float fontSize = std::min(cellHeight * 0.7f, kMaxFontSize);

    for (size_t i = 0; i < channels_.size(); i++)
    {
        // Column-major, so the sorted list reads top to bottom then across.
        const int column = static_cast<int>(i) / rows_;
        const int row = static_cast<int>(i) % rows_;

        const Rectangle cell = {
            position_.x + static_cast<float>(column) * cellWidth,
            position_.y + static_cast<float>(row) * cellHeight,
            cellWidth,
            cellHeight,
        };

        if (row % 2 == 1)
        {
            DrawRectangleRec(cell, kRowShade);
        }

        drawCell(*channels_[i], cell, fontSize);
    }
}

void ChannelTable::drawCell(const data::Channel& channel, Rectangle cell, float fontSize) const
{
    std::string value;
    Color valueColor = WHITE;

    if (const auto reading = channel.get())
    {
        value = std::format("{:.{}f}", reading.value(), channel.digits());

        if (!channel.units().empty())
        {
            value += " " + channel.units();
        }
    }
    else
    {
        value = "---";
        valueColor = RED;
    }

    const std::string& name = channel.name();

    const float padding = fontSize / 3.0f;
    const float available = cell.width - 2.0f * padding;
    if (available <= 0.0f)
    {
        return;
    }

    // Shrink the cell's text to fit rather than clipping it -- a truncated name is useless
    // for identifying a channel. measure() scales linearly with font size, so the fit
    // factor applies in one step.
    const float gap = fontSize; // minimum space between name and value
    const float needed = ui::text::measure(name.c_str(), fontSize) + gap + ui::text::measure(value.c_str(), fontSize);

    const float size = needed > available ? fontSize * available / needed : fontSize;

    const float y = cell.y + (cell.height - size) / 2.0f;
    const float valueWidth = ui::text::measure(value.c_str(), size);

    ui::text::draw(name.c_str(), {cell.x + padding, y}, size, LIGHTGRAY);
    ui::text::draw(value.c_str(), {cell.x + cell.width - padding - valueWidth, y}, size, valueColor);
}

} // namespace ui
