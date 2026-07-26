#pragma once

#include "ui/drawable.h"

#include <nlohmann/json.hpp>
#include <raylib.h>

#include <vector>

namespace data
{
class Channel;
}

namespace ui
{

// Sequential shift lights: a row of rectangular blocks that fill left to right as the
// channel (normally engine RPM) climbs.
//
// Three values set the behaviour, all in channel units:
//   min   - the first block lights here; below it the strip is dark
//   max   - the last block lights here, i.e. the shift point
//   flash - the whole strip flashes from here up; defaults to max
//
// The blocks are spaced evenly across [min, max], so with max == flash the strip
// completes and starts flashing at the same instant. Setting flash above max (a limiter,
// say) leaves a band where the strip is solidly full before it starts flashing.
//
// Blocks that aren't lit yet are drawn as dim outlines, so the strip keeps its shape at
// idle and the remaining range stays readable at a glance.
class ShiftLights : public Drawable
{
public:
    // Reads count/colors/flash_color/flash_ms out of the gauge's JSON, in the style of
    // AnnunciatorPanel -- there are too many knobs here for a useful argument list.
    ShiftLights(const data::Channel& channel, const nlohmann::json& j, Vector2 position, Vector2 size);

    void draw() const override;

    // Number of blocks lit at this value, from 0 to count(). Pure, so it can be tested
    // without a window.
    int litBlocks(double value) const;

    // True once the value reaches the flash threshold and the whole strip flashes.
    bool flashing(double value) const;

    // Color of block index when lit below the flash threshold.
    Color blockColor(int index) const { return colors_[static_cast<size_t>(index)]; }

    int count() const { return static_cast<int>(colors_.size()); }

private:
    // Screen rectangle of block index, gaps already applied.
    Rectangle blockRect(int index) const;

    const data::Channel& channel_;

    const Vector2 position_;
    const Vector2 size_;

    // Doubles, not floats: these are compared against channel values on every frame.
    const double min_;
    const double max_;
    const double flash_;

    // One entry per block, so the vector's size is the block count.
    std::vector<Color> colors_;

    const Color flashColor_;
    const int flashMs_;
};

} // namespace ui
