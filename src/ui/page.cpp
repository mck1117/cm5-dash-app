#include "page.h"
#include "drawable.h"

namespace ui
{

void Page::add(const Drawable& d)
{
    mElements.emplace_back(&d);
}

void Page::draw() const
{
    for (const auto d : mElements)
    {
        d->draw();
    }
}

} // namespace ui
