#include "page.h"
#include "drawable.h"

namespace ui
{

void Page::add(std::unique_ptr<Drawable> d)
{
    mElements.push_back(std::move(d));
}

void Page::draw() const
{
    for (const auto& d : mElements)
    {
        d->draw();
    }
}

} // namespace ui
