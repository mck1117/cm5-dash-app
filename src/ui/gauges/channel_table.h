#pragma once

#include "data/channel_manager.h"
#include "ui/drawable.h"

#include <raylib.h>

#include <vector>

namespace ui
{

// Debug view: every channel known to the provider, laid out in a grid that fills the
// area it is given. Each cell shows the channel name alongside its current value at the
// channel's own precision and units. Channels are sorted by name and filled column by
// column, so a given channel keeps a predictable spot on screen.
//
// The channel list is captured at construction, which is safe for the same reason gauges
// hold raw Channel pointers: providers are all registered before the UI is built, and the
// whole UI is torn down and rebuilt on config reload.
class ChannelTable : public Drawable
{
public:
    ChannelTable(const data::ChannelProvider& channels, Vector2 position, Vector2 size);

    void draw() const override;

    // Grid shape chosen to fit every channel into the area given at construction.
    int rows() const { return rows_; }
    int columns() const { return columns_; }

private:
    void drawCell(const data::Channel& channel, Rectangle cell, float fontSize) const;

    const std::vector<data::Channel*> channels_;

    const Vector2 position_;
    const Vector2 size_;

    int rows_{1};
    int columns_{1};
};

} // namespace ui
