#include "page.h"
#include "drawable.h"

#include <raylib.h>

#include "gauges/bargraph.h"
#include "gauges/digital_gauge.h"

#include <iostream>

namespace
{

std::unique_ptr<ui::Drawable> parseGauge(const nlohmann::json& j, const data::ChannelProvider& channels)
{
    std::string channelName = j.at("channel").get<std::string>();
    auto channel = channels.getChannel(channelName);
    if (!channel) {
        std::cout << "channel not found: " << channelName << std::endl;

        static data::Channel c_missing("CHANNEL NOT FOUND", "", 0, 1);
        channel = &c_missing; // TEMPORARY
    }

    std::optional<std::string> label = j.contains("label") ?
        std::make_optional(j.at("label").get<std::string>()) :
        std::nullopt;

    float centerX = j.at("center_x").get<float>() * 1280;
    float centerY = 720 - j.at("center_y").get<float>() * 720;

    float width = j.at("size_hint_x").get<float>() * 1280;
    float height = j.at("size_hint_y").get<float>() * 720;

    Vector2 size = { width, height };

    Vector2 topLeft = { centerX - (width / 2.0f), centerY - (height / 2.0f) };

    std::string type = j.value<std::string>("type", "digital_gauge");
    if (type == "digital_gauge") {
        return std::make_unique<ui::DigitalGauge>(*channel, label, topLeft, size);
    } else if (type == "bargraph") {
        float min = j.value<float>("min", 0.0f);
        float max = j.value<float>("max", 100.0f);

        return std::make_unique<ui::Bargraph>(*channel, label, topLeft, size, min, max);
    } else {
        std::cout << "unknown gauge type: " << type << std::endl;
        return nullptr;
    }
}

} // anonymous namespace

namespace ui
{

Page::Page(const nlohmann::json& j, const data::ChannelProvider& channels)
    : name_(j.value<std::string>("name", ""))
{
    const auto& gaugeJsons = j.value<std::vector<nlohmann::json>>("gauges", {});

    elements_.reserve(gaugeJsons.size());

    for (const auto& gaugeJson : j.value<std::vector<nlohmann::json>>("gauges", {})) {
        auto gauge = parseGauge(gaugeJson, channels);
        if (gauge) {
            add(std::move(gauge));
        }
    }
}

void Page::add(std::unique_ptr<Drawable> d)
{
    elements_.push_back(std::move(d));
}

void Page::draw() const
{
    std::for_each(elements_.begin(), elements_.end(), [](const auto& d) { d->draw(); });
}

} // namespace ui
