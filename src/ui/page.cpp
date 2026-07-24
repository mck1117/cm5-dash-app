#include "page.h"
#include "drawable.h"

#include <raylib.h>

#include "gauges/annunciator_panel.h"
#include "gauges/bargraph.h"
#include "gauges/digital_gauge.h"
#include "gauges/tape_gauge.h"

#include <cmath>
#include <iostream>

namespace
{

std::optional<std::string> numberFormatter(const data::Channel& channel, size_t digits)
{
    if (auto val = channel.get())
    {
        std::stringstream ss;
        ss << std::fixed << std::setprecision(digits) << channel.get().value();
        return ss.str();
    }
    else
    {
        return std::nullopt;
    }
}

std::optional<std::string> defaultFormatter(const data::Channel& channel)
{
    return numberFormatter(channel, channel.digits());
}

std::optional<std::string> timeFormatter(const data::Channel& channel, size_t digits)
{
    if (auto val = channel.get())
    {
        using namespace std::chrono;

        double seconds = val.value();

        // Extract the sign up front so it only ever appears once, in front of the
        // minutes field. Decomposing a negative duration directly would leave the
        // sign on the seconds field (e.g. "0:-01.20") or duplicate it ("-1:-05.00").
        const char* sign = seconds < 0 ? "-" : "";

        duration<double> d{std::abs(seconds)};

        auto mins = duration_cast<minutes>(d);
        auto secs = d - mins;

        if (digits > 0)
        {
            int width = 3 + digits; // SS.f.....

            return std::format("{}{}:{:0{}.{}f}", sign, mins.count(), secs.count(), width, digits);
        }
        else
        {
            return std::format("{}{}:{:02.0f}", sign, mins.count(), secs.count());
        }
    }
    else
    {
        return std::nullopt;
    }
}

std::unique_ptr<ui::Drawable> parseGauge(const nlohmann::json& j,
                                         const data::ChannelProvider& channels,
                                         ui::PageDimensions dims,
                                         const annunciator::Annunciator* annunciator)
{
    float centerX = j.at("center_x").get<float>() * dims.width;
    float centerY = dims.height - j.at("center_y").get<float>() * dims.height;

    float width = j.at("width").get<float>() * dims.width;
    float height = j.at("height").get<float>() * dims.height;

    Vector2 size = {width, height};
    Vector2 topLeft = {centerX - (width / 2.0f), centerY - (height / 2.0f)};

    std::string type = j.value<std::string>("type", "digital_gauge");

    // The annunciator panel is not tied to a single channel, so it is handled
    // before the channel lookup below.
    if (type == "annunciator")
    {
        if (!annunciator)
        {
            std::cout << "annunciator panel configured but no annunciator section in config" << std::endl;
            return nullptr;
        }

        return std::make_unique<ui::AnnunciatorPanel>(*annunciator, j, topLeft, size);
    }

    std::string channelName = j.at("channel").get<std::string>();
    auto channel = channels.getChannel(channelName);
    if (!channel)
    {
        std::cout << "channel not found: " << channelName << std::endl;

        static struct MissingChannel final : data::Channel
        {
            MissingChannel()
                : data::Channel("CHANNEL NOT FOUND", "", 0)
            {
            }

            std::optional<double> get() const override { return std::nullopt; }
        } s_missing;

        channel = &s_missing; // TEMPORARY
    }

    std::optional<std::string> label =
        j.contains("label") ? std::make_optional(j.at("label").get<std::string>()) : std::nullopt;

    ui::Formatter formatter = defaultFormatter;
    if (j.contains("format"))
    {
        const auto& format = j.at("format");
        auto digits = format.value<size_t>("digits", 1);

        auto formatType = format.value<std::string>("type", {});
        if (formatType == "time")
        {
            formatter = [=](const data::Channel& ch)
            {
                return timeFormatter(ch, digits);
            };
        }
        else if (formatType == "")
        {
            // with no type, just override number of digits
            formatter = [=](const data::Channel& ch)
            {
                return numberFormatter(ch, digits);
            };
        }
        else
        {
            std::cout << std::format("Unknown formatter type {} for channel {}", formatType, channelName) << std::endl;
        }
    }

    if (type == "digital_gauge")
    {
        return std::make_unique<ui::DigitalGauge>(*channel, label, topLeft, size, formatter);
    }
    else if (type == "bargraph")
    {
        float min = j.value<float>("min", 0.0f);
        float max = j.value<float>("max", 100.0f);

        return std::make_unique<ui::Bargraph>(*channel, label, topLeft, size, min, max);
    }
    else if (type == "tape_gauge")
    {
        float min = j.value<float>("min", 0.0f);
        float max = j.value<float>("max", 100.0f);

        auto optFloat = [&](const char* key) -> std::optional<float>
        {
            return j.contains(key) ? std::make_optional(j.at(key).get<float>()) : std::nullopt;
        };

        return std::make_unique<ui::TapeGauge>(*channel,
                                               label,
                                               topLeft,
                                               size,
                                               min,
                                               max,
                                               optFloat("low_critical"),
                                               optFloat("low_warning"),
                                               optFloat("high_warning"),
                                               optFloat("high_critical"),
                                               optFloat("normal_min"),
                                               optFloat("normal_max"),
                                               j.value<bool>("show_value", false),
                                               formatter);
    }
    else
    {
        std::cout << "unknown gauge type: " << type << std::endl;
        return nullptr;
    }
}

} // anonymous namespace

namespace ui
{

Page::Page(const nlohmann::json& j,
           const data::ChannelProvider& channels,
           PageDimensions dims,
           const annunciator::Annunciator* annunciator)
    : name_(j.value<std::string>("name", ""))
{
    const auto& gaugeJsons = j.value<std::vector<nlohmann::json>>("gauges", {});
    elements_.reserve(gaugeJsons.size());

    for (const auto& gaugeJson : gaugeJsons)
    {
        auto gauge = parseGauge(gaugeJson, channels, dims, annunciator);
        if (gauge)
        {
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
