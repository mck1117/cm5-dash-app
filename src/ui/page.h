#pragma once

#include <memory>
#include <vector>

namespace ui
{
class Drawable;

class Page
{
public:
    void add(const Drawable& d);
    void draw() const;

private:
    std::vector<const Drawable*> mElements;
};
}
