#pragma once

#include "drawable.h"

namespace data
{
class Channel;
}

namespace ui
{
class ChannelView : public Drawable
{
public:
    ChannelView(data::Channel& channel);

    void draw() const override;

private:
    const data::Channel mChannel;
};
} // namespace ui
