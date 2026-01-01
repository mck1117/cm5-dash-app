#pragma once

#include "ui/drawable.h"

#include <raylib.h>

namespace data
{
class Channel;
}

namespace ui
{

class DigitalGauge : public Drawable
{
public:
    DigitalGauge(const data::Channel& channel, Vector2 position, Vector2 size)
        : mChannel(channel)
        , mPosition(position)
        , mSize(size)
        {
        }

    void draw() const override;

private:
    const data::Channel& mChannel;

    const Vector2 mPosition;
    const Vector2 mSize;
};

}
