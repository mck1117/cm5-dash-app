#pragma once

#include "data/channel_manager.h"
#include "drawable.h"

#include <nlohmann/json.hpp>

#include <memory>
#include <vector>

namespace annunciator
{
class Annunciator;
}

namespace ui
{

struct PageDimensions
{
    float width = 1280.0f;
    float height = 720.0f;
};

class Page
{
public:
    // annunciator is optional and may be null; pages containing an annunciator
    // panel need it, everything else ignores it.
    Page(const nlohmann::json& j,
         const data::ChannelProvider& channels,
         const annunciator::Annunciator* annunciator = nullptr)
        : Page(j, channels, PageDimensions{}, annunciator)
    {
    }

    Page(const nlohmann::json& j,
         const data::ChannelProvider& channels,
         PageDimensions dims,
         const annunciator::Annunciator* annunciator = nullptr);

    // noexcept move so this can go inside a vector
    Page(Page&&) noexcept = default;
    Page& operator=(Page&&) noexcept = delete;

    void add(std::unique_ptr<Drawable> d);
    void draw() const;

private:
    const std::string name_;
    std::vector<std::unique_ptr<Drawable>> elements_;
};
} // namespace ui
