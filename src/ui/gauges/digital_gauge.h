#pragma once

#include "ui/drawable.h"
#include "ui/gauges/formatter.h"

#include <raylib.h>

#include <optional>
#include <string>

namespace data
{
class Channel;
}

namespace ui
{

class DigitalGauge : public Drawable
{
public:
    DigitalGauge(const data::Channel& channel,
                 std::optional<std::string> label,
                 Vector2 position,
                 Vector2 size,
                 Formatter formatter)
        : mChannel(channel)
        , label_(label)
        , mPosition(position)
        , mSize(size)
        , formatter_(formatter)
    {
    }

    void draw() const override;

private:
    const data::Channel& mChannel;

    const std::optional<std::string> label_;

    const Vector2 mPosition;
    const Vector2 mSize;

    const Formatter formatter_;
};

} // namespace ui
