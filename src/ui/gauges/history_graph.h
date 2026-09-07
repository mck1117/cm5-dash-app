#pragma once

#include "ui/drawable.h"

#include <raylib.h>

#include <optional>
#include <string>
#include <vector>

namespace data
{
class Channel;
}

namespace ui
{

// A scrolling strip chart of one or more channels, in the style of an iRacing pedal trace:
// newest data at the right edge, scrolling left off the back of a fixed time window.
//
// Each trace carries its own min/max, so channels in unrelated units (brake % against
// steering angle, say) still overlay usefully -- every trace is normalised to the full
// height of the gauge, and there is deliberately no shared y-axis.
//
// History is kept in one column per horizontal pixel rather than one entry per frame: the
// window is only ever drawn at that resolution, so anything finer is thrown away at draw
// time anyway, and this bounds both memory and the vertex count regardless of frame rate.
class HistoryGraph : public Drawable
{
public:
    struct Trace
    {
        const data::Channel* channel = nullptr;
        std::string label;
        double min = 0.0;
        double max = 100.0;
        Color color = WHITE;
    };

    // seconds is the width of the window; position/size are the gauge rect as usual.
    HistoryGraph(std::vector<Trace> traces,
                 double seconds,
                 Vector2 position,
                 Vector2 size,
                 float lineWidth = 2.0f,
                 bool showLabels = true);

    void draw() const override;

    // Reads every channel once and files the result at time `now` (seconds, monotonic).
    // draw() calls this with GetTime(); tests drive it directly, which is why the whole
    // history model is independent of raylib. const, and the buffer mutable, because
    // Drawable::draw() is const and this gauge's data has to accumulate somewhere.
    //
    // Frames arriving faster than one per column overwrite that column -- the last value
    // before the column closes is the one kept. Frames arriving slower advance several
    // columns at once, each holding the value read now, so the trace stays correctly
    // scaled in time however the frame rate moves.
    void sample(double now) const;

    size_t columns() const { return columns_; }
    size_t traceCount() const { return traces_.size(); }

    // Sample in column `column` of trace `trace`, column 0 being the oldest (left edge)
    // and columns()-1 the newest. nullopt where the channel had no value, or where that
    // column hasn't been filled yet.
    std::optional<double> valueAt(size_t trace, size_t column) const;

    // Fraction of the gauge height for a value on this trace, 0 at min and 1 at max,
    // clamped so an out-of-range value pins to the edge instead of drawing outside.
    double normalise(size_t trace, double value) const;

private:
    // Ring buffer position of the logical column `column`.
    size_t slot(size_t column) const { return (head_ + column) % columns_; }

    // Writes the current reading of every channel into the newest column.
    void writeNewest() const;

    std::vector<Trace> traces_;

    const double seconds_;
    const Vector2 position_;
    const Vector2 size_;
    const float lineWidth_;
    const bool showLabels_;

    const size_t columns_;

    // Time one column covers; the whole window is columns_ of these.
    const double columnSeconds_;

    // [trace][ring slot]. Sized once in the constructor, so no allocation while drawing.
    mutable std::vector<std::vector<std::optional<double>>> samples_;

    // Index of the oldest column, i.e. the left edge.
    mutable size_t head_ = 0;

    // Time the newest column was opened. nullopt until the first sample() call.
    mutable std::optional<double> newestTime_;
};

} // namespace ui
