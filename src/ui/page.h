#pragma once

#include "data/channel_manager.h"
#include "drawable.h"

#include <nlohmann/json.hpp>

#include <memory>
#include <vector>

namespace ui
{

class Page
{
public:
    Page(const nlohmann::json& j, const data::ChannelProviderBase& channels);

    void add(std::unique_ptr<Drawable> d);
    void draw() const;

private:
    const std::string name_;
    std::vector<std::unique_ptr<Drawable>> mElements;
};
}
