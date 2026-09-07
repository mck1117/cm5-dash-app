#include "history_graph.h"
#include "data/channel.h"
#include "ui/text.h"

#include <algorithm>
#include <cmath>

namespace ui
{

namespace
{

// Colour of the frame around the plot area: visible enough to bound the traces, dim
// enough not to compete with them.
constexpr Color frameColor{60, 60, 60, 255};

// Label text height, as a fraction of the gauge height, and the gap between labels.
constexpr float labelHeightFraction = 0.14f;
constexpr float labelPadding = 4.0f;

// The window can't be drawn finer than one column per pixel, and two columns is the
// least that makes a line.
size_t columnsFor(float width)
{
    return static_cast<size_t>(std::max(2.0f, std::floor(width)));
}

} // anonymous namespace

HistoryGraph::HistoryGraph(
    std::vector<Trace> traces, double seconds, Vector2 position, Vector2 size, float lineWidth, bool showLabels)
    : traces_(std::move(traces))
    , seconds_(seconds > 0.0 ? seconds : 10.0)
    , position_(position)
    , size_(size)
    , lineWidth_(lineWidth)
    , showLabels_(showLabels)
    , columns_(columnsFor(size.x))
    , columnSeconds_(seconds_ / static_cast<double>(columns_))
    , samples_(traces_.size(), std::vector<std::optional<double>>(columns_))
{
}

double HistoryGraph::normalise(size_t trace, double value) const
{
    const Trace& t = traces_[trace];

    // A zero-width range has no meaningful position in it; put it on the floor rather
    // than dividing by zero.
    if (t.max <= t.min)
    {
        return 0.0;
    }

    return std::clamp((value - t.min) / (t.max - t.min), 0.0, 1.0);
}

std::optional<double> HistoryGraph::valueAt(size_t trace, size_t column) const
{
    return samples_[trace][slot(column)];
}

void HistoryGraph::writeNewest() const
{
    const size_t newest = slot(columns_ - 1);

    for (size_t i = 0; i < traces_.size(); i++)
    {
        samples_[i][newest] = traces_[i].channel ? traces_[i].channel->get() : std::nullopt;
    }
}

void HistoryGraph::sample(double now) const
{
    if (!newestTime_)
    {
        newestTime_ = now;
        writeNewest();
        return;
    }

    // Time can only move forwards here, but a config reload or a clock adjustment
    // shouldn't be able to spin the loop below.
    const double elapsed = now - *newestTime_;
    if (elapsed < 0.0)
    {
        newestTime_ = now;
        writeNewest();
        return;
    }

    const double advance = std::floor(elapsed / columnSeconds_);

    // Off-screen pages don't draw, so they don't sample: coming back to one after longer
    // than the window means everything held is older than the window. Start clean rather
    // than drawing a straight line across the gap.
    if (advance >= static_cast<double>(columns_))
    {
        for (auto& trace : samples_)
        {
            std::fill(trace.begin(), trace.end(), std::nullopt);
        }
        head_ = 0;
        newestTime_ = now;
        writeNewest();
        return;
    }

    const size_t steps = static_cast<size_t>(advance);

    // Each new column holds the value read now: with no data for the columns in between,
    // holding the current reading is the only honest fill, and it keeps the time axis
    // linear whatever the frame rate did.
    for (size_t i = 0; i < steps; i++)
    {
        head_ = (head_ + 1) % columns_;
    }

    if (steps > 0)
    {
        // Every column the gap spanned, not just the newest one.
        for (size_t i = 0; i < traces_.size(); i++)
        {
            const auto value = traces_[i].channel ? traces_[i].channel->get() : std::nullopt;

            for (size_t k = 0; k < steps; k++)
            {
                samples_[i][slot(columns_ - 1 - k)] = value;
            }
        }

        *newestTime_ += static_cast<double>(steps) * columnSeconds_;
    }
    else
    {
        // Still inside the newest column: overwrite it, so the right edge tracks live.
        writeNewest();
    }
}

void HistoryGraph::draw() const
{
    sample(GetTime());

    DrawRectangleLinesEx({position_.x, position_.y, size_.x, size_.y}, 1, frameColor);

    // columns_ points spread over the full width, so the newest sits exactly on the
    // right edge and the oldest on the left.
    const float dx = size_.x / static_cast<float>(columns_ - 1);

    auto pointAt = [&](size_t trace, size_t column, double value)
    {
        const float y = position_.y + size_.y - static_cast<float>(normalise(trace, value)) * size_.y;
        return Vector2{position_.x + static_cast<float>(column) * dx, y};
    };

    for (size_t i = 0; i < traces_.size(); i++)
    {
        // A gap in the data breaks the line rather than bridging it, so a dropout reads
        // as a dropout instead of as a plausible value.
        std::optional<Vector2> previous;

        for (size_t column = 0; column < columns_; column++)
        {
            const auto value = valueAt(i, column);
            if (!value)
            {
                previous.reset();
                continue;
            }

            const Vector2 point = pointAt(i, column, *value);

            if (previous)
            {
                DrawLineEx(*previous, point, lineWidth_, traces_[i].color);
            }
            else
            {
                // A single sample with nothing either side would draw nothing at all.
                DrawCircleV(point, lineWidth_ / 2, traces_[i].color);
            }

            previous = point;
        }
    }

    if (!showLabels_)
    {
        return;
    }

    // Legend down the left, each name in its trace's colour -- with several traces
    // sharing the plot, colour is the only thing telling them apart.
    const float fontSize = size_.y * labelHeightFraction;
    float y = position_.y + labelPadding;

    for (const auto& trace : traces_)
    {
        ui::text::draw(trace.label.c_str(), {position_.x + labelPadding, y}, fontSize, trace.color);
        y += fontSize + labelPadding;
    }
}

} // namespace ui
