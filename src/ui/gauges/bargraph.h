#pragma once

#include "ui/drawable.h"

#include <raylib.h>

#include <optional>
#include <string>

namespace data
{
class Channel;
}

namespace ui
{

class Bargraph : public Drawable
{
public:
    Bargraph(const data::Channel& channel,
             std::optional<std::string> label,
             Vector2 position,
             Vector2 size,
             float min,
             float max)
        : mChannel(channel)
        , label_(label)
        , mPosition(position)
        , mSize(size)
        , min_(min)
        , max_(max)
    {
    }

    void draw() const override;

private:
    const data::Channel& mChannel;

    const std::optional<std::string> label_;

    const Vector2 mPosition;
    const Vector2 mSize;

    const float min_;
    const float max_;
};

} // namespace ui
