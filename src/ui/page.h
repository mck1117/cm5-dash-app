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

namespace lap_timer
{
class LapTimer;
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
    // annunciator and lapTimer are optional and may be null; pages containing an
    // annunciator panel need the first, a track map needs the second (for the track
    // geometry it already loaded), everything else ignores both.
    Page(const nlohmann::json& j,
         const data::ChannelProvider& channels,
         const annunciator::Annunciator* annunciator = nullptr,
         const lap_timer::LapTimer* lapTimer = nullptr)
        : Page(j, channels, PageDimensions{}, annunciator, lapTimer)
    {
    }

    Page(const nlohmann::json& j,
         const data::ChannelProvider& channels,
         PageDimensions dims,
         const annunciator::Annunciator* annunciator = nullptr,
         const lap_timer::LapTimer* lapTimer = nullptr);

    // noexcept move so this can go inside a vector
    Page(Page&&) noexcept = default;
    Page& operator=(Page&&) noexcept = delete;

    void add(std::unique_ptr<Drawable> d);
    void draw() const;

    // Gauges that actually made it onto the page: config entries that named a missing channel
    // or couldn't be laid out are dropped during construction, so this is not the number of
    // entries in the config.
    size_t gaugeCount() const { return elements_.size(); }

private:
    const std::string name_;
    std::vector<std::unique_ptr<Drawable>> elements_;
};
} // namespace ui
