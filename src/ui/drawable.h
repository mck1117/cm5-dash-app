#pragma once

namespace ui
{
struct Drawable
{
    virtual ~Drawable() = default;

    virtual void draw() const = 0;
};
} // namespace ui
