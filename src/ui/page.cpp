#include "page.h"
#include "drawable.h"
#include "layout.h"

#include <raylib.h>

#include "gauges/annunciator_panel.h"
#include "gauges/bargraph.h"
#include "gauges/digital_gauge.h"
#include "gauges/history_graph.h"
#include "gauges/shift_lights.h"
#include "gauges/tape_gauge.h"
#include "gauges/track_map.h"
#include "laps/lap_timer.h"
#include "ui/colors.h"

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

// `rect` is where the layout pass decided this gauge goes; every gauge below takes it as a
// top-left plus a size.
std::unique_ptr<ui::Drawable> parseGauge(const nlohmann::json& j,
                                         const data::ChannelProvider& channels,
                                         Rectangle rect,
                                         const annunciator::Annunciator* annunciator,
                                         const std::vector<lap_timer::LapTimer*>& lapTimers)
{
    Vector2 topLeft = {rect.x, rect.y};
    Vector2 size = {rect.width, rect.height};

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

    // The track map draws the lap timer's track and reads two position channels, so it
    // doesn't go through the single-"channel" lookup below either.
    if (type == "track_map")
    {
        // Geometry comes from a LapTimer, which already loaded and converted the track
        // file -- that also guarantees the map and the position channels share a frame.
        // "prefix" picks which timer when several are configured; absent means the first.
        std::string prefix = j.value<std::string>("prefix", "");
        const lap_timer::LapTimer* lapTimer = lap_timer::findTimer(lapTimers, prefix);

        if (!lapTimer || lapTimer->trackPoints().empty())
        {
            std::cout << "track map configured but no matching lap_timer section in config"
                      << (prefix.empty() ? "" : " for prefix " + prefix) << std::endl;
            return nullptr;
        }

        auto positionChannel = [&](const char* key, const char* suffix) -> const data::Channel*
        {
            std::string name = j.value<std::string>(key, lapTimer->prefix() + suffix);
            auto* found = channels.getChannel(name);
            if (!found)
            {
                std::cout << "track_map: position channel not found: " << name << std::endl;
            }
            return found;
        };

        return std::make_unique<ui::TrackMap>(lap_timer::sampleSplinePath(lapTimer->trackPoints()),
                                              positionChannel("x_channel", ".positionX"),
                                              positionChannel("y_channel", ".positionY"),
                                              topLeft,
                                              size,
                                              j.value<float>("rotation", 0.0f));
    }

    // A history graph overlays several channels, each with its own range and colour, so it
    // takes a "channels" array instead of the single "channel" the lookup below expects.
    if (type == "history_graph")
    {
        std::vector<ui::HistoryGraph::Trace> traces;

        for (const auto& entry : j.value("channels", nlohmann::json::array()))
        {
            std::string name = entry.value<std::string>("channel", "");
            const data::Channel* found = name.empty() ? nullptr : channels.getChannel(name);
            if (!found)
            {
                std::cout << "history_graph: channel not found: " << name << std::endl;
                continue;
            }

            std::string colorName = entry.value<std::string>("color", "white");
            auto color = ui::colorFromName(colorName);
            if (!color)
            {
                std::cout << "history_graph: unknown color: " << colorName << std::endl;
            }

            traces.push_back({found,
                              entry.value<std::string>("label", name),
                              entry.value<double>("min", 0.0),
                              entry.value<double>("max", 100.0),
                              color.value_or(WHITE)});
        }

        if (traces.empty())
        {
            std::cout << "history_graph configured with no usable channels" << std::endl;
            return nullptr;
        }

        return std::make_unique<ui::HistoryGraph>(std::move(traces),
                                                  j.value<double>("seconds", 10.0),
                                                  topLeft,
                                                  size,
                                                  j.value<float>("line_width", 2.0f),
                                                  j.value<bool>("show_labels", true));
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

            std::optional<data::Sample> sample() const override { return std::nullopt; }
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
    else if (type == "shift_lights")
    {
        return std::make_unique<ui::ShiftLights>(*channel, j, topLeft, size);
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
           const annunciator::Annunciator* annunciator,
           const std::vector<lap_timer::LapTimer*>& lapTimers)
    : name_(j.value<std::string>("name", ""))
{
    // A legacy "gauges" array is exactly an absolute container's children, so it's rewritten
    // into one rather than given its own code path. `root` has to outlive the loop below:
    // layout::Item::node points into it.
    nlohmann::json root =
        j.contains("layout")
            ? j.at("layout")
            : nlohmann::json{{"type", "absolute"}, {"children", j.value("gauges", nlohmann::json::array())}};

    const auto items = layout::resolve(root, Rectangle{0.0f, 0.0f, dims.width, dims.height});
    elements_.reserve(items.size());

    for (const auto& item : items)
    {
        auto gauge = parseGauge(*item.node, channels, item.rect, annunciator, lapTimers);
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
