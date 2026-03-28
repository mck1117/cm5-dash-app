#pragma once

#include "data/channel_manager.h"
#include "drawable.h"

#include <nlohmann/json.hpp>

#include <memory>
#include <vector>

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
    Page(const nlohmann::json& j, const data::ChannelProvider& channels)
        : Page(j, channels, PageDimensions{})
    {
    }

    Page(const nlohmann::json& j, const data::ChannelProvider& channels, PageDimensions dims);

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
