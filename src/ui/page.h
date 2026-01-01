#pragma once

#include <memory>
#include <vector>

namespace ui
{
class Drawable;

class Page
{
public:
    void add(std::unique_ptr<Drawable> d);
    void draw() const;

private:
    std::vector<std::unique_ptr<Drawable>> mElements;
};
}
