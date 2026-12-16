#include "config_validate.h"

#include "resources/resources.h"
#include "ui/layout.h"

#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <set>

namespace app
{

namespace
{

bool requireString(const nlohmann::json& j, const std::string& key, const std::string& path, ValidationResult& r)
{
    if (!j.contains(key))
    {
        r.errors.push_back(path + ": missing required key \"" + key + "\"");
        return false;
    }
    if (!j.at(key).is_string())
    {
        r.errors.push_back(path + ": \"" + key + "\" must be a string");
        return false;
    }
    return true;
}

bool requireNumber(const nlohmann::json& j, const std::string& key, const std::string& path, ValidationResult& r)
{
    if (!j.contains(key))
    {
        r.errors.push_back(path + ": missing required key \"" + key + "\"");
        return false;
    }
    if (!j.at(key).is_number())
    {
        r.errors.push_back(path + ": \"" + key + "\" must be a number");
        return false;
    }
    return true;
}

// Which container a node sits in decides what placement keys it needs: an absolute container's
// children position themselves, a grid's children are positioned by the grid.
enum class ParentKind
{
    Absolute,
    Grid,
};

struct ParentContext
{
    ParentKind kind = ParentKind::Absolute;
    size_t rows = 1;
    size_t cols = 1;
};

// Matches ui::layout's own cap, so validation and the resolver agree on what's too deep.
constexpr int kMaxDepth = 16;

void checkNode(
    const nlohmann::json& node, const ParentContext& parent, const std::string& path, ValidationResult& r, int depth);

// Everything about a gauge that doesn't depend on where it sits.
void checkGaugeBody(const nlohmann::json& gauge, const std::string& path, ValidationResult& r)
{
    std::string type = gauge.value<std::string>("type", "digital_gauge");

    static const std::set<std::string> knownTypes = {
        "digital_gauge", "bargraph", "tape_gauge", "annunciator", "track_map", "shift_lights", "history_graph"};
    if (!knownTypes.count(type))
    {
        // Not fatal -- src/ui/page.cpp:227 drops an unrecognised type and returns nullptr.
        r.warnings.push_back(path + ": unknown gauge type \"" + type + "\"");
    }

    // The annunciator panel and track map don't take a "channel" (src/ui/page.cpp:93,105),
    // and the history graph takes a "channels" array instead; every other gauge type looks
    // a single one up at src/ui/page.cpp:184.
    if (type != "annunciator" && type != "track_map" && type != "history_graph")
    {
        requireString(gauge, "channel", path, r);
    }

    if (type == "history_graph")
    {
        // src/ui/page.cpp:145 iterates "channels" and skips entries it can't use, so an
        // empty or absent list leaves nothing to draw and the gauge is dropped entirely.
        if (!gauge.contains("channels"))
        {
            r.errors.push_back(path + ": missing required key \"channels\"");
        }
        else if (!gauge.at("channels").is_array() || gauge.at("channels").empty())
        {
            r.errors.push_back(path + ".channels: must be a non-empty array");
        }
        else
        {
            size_t i = 0;
            for (const auto& entry : gauge.at("channels"))
            {
                const std::string entryPath = path + ".channels[" + std::to_string(i) + "]";
                if (!entry.is_object())
                {
                    r.errors.push_back(entryPath + ": must be an object");
                }
                else
                {
                    requireString(entry, "channel", entryPath, r);
                    requireNumber(entry, "min", entryPath, r);
                    requireNumber(entry, "max", entryPath, r);
                }
                ++i;
            }
        }

        if (gauge.contains("seconds") && (!gauge.at("seconds").is_number() || gauge.at("seconds").get<double>() <= 0.0))
        {
            r.errors.push_back(path + ".seconds: must be a positive number");
        }
    }

    if (type == "shift_lights" && gauge.contains("colors"))
    {
        // src/ui/gauges/shift_lights.cpp:40-42 calls entry.get<std::string>() on each element.
        if (!gauge.at("colors").is_array())
        {
            r.errors.push_back(path + ".colors: must be an array");
        }
        else
        {
            size_t i = 0;
            for (const auto& entry : gauge.at("colors"))
            {
                if (!entry.is_string())
                {
                    r.errors.push_back(path + ".colors[" + std::to_string(i) + "]: must be a string");
                }
                ++i;
            }
        }
    }

    if (gauge.contains("format") && gauge.at("format").is_object())
    {
        // src/ui/page.cpp:160-182: "time" is special-cased, "" (absent) falls back to the
        // default numeric formatter, anything else is logged as unknown and silently ignored.
        auto formatType = gauge.at("format").value<std::string>("type", "");
        if (!formatType.empty() && formatType != "time")
        {
            r.warnings.push_back(path + ": unknown formatter type \"" + formatType + "\"");
        }
    }
}

// Number of tracks on one grid axis, mirroring ui::layout::trackWeights(): an integer is that
// many equal tracks, an array is explicit weights, absent is a single track.
size_t checkTracks(const nlohmann::json& container, const char* key, const std::string& path, ValidationResult& r)
{
    if (!container.contains(key))
    {
        return 1;
    }

    const nlohmann::json& tracks = container.at(key);

    if (tracks.is_number_integer())
    {
        long count = tracks.get<long>();
        if (count < 1)
        {
            r.warnings.push_back(path + ": \"" + key + "\" must be 1 or greater");
            return 1;
        }
        return static_cast<size_t>(count);
    }

    if (tracks.is_array() && !tracks.empty())
    {
        for (size_t i = 0; i < tracks.size(); ++i)
        {
            if (!tracks[i].is_number() || tracks[i].get<double>() < 0.0)
            {
                r.warnings.push_back(path + ": \"" + key + "\"[" + std::to_string(i) +
                                     "] must be a non-negative number");
            }
        }
        return tracks.size();
    }

    r.warnings.push_back(path + ": \"" + key + "\" must be a positive integer or a non-empty array of weights");
    return 1;
}

// Grid placement problems are warnings, not errors: ui::layout::resolve() is total, so the
// page still builds and draws -- just with the offending gauge missing or overlapped. Refusing
// the whole config over one bad span would take the dash down mid-session for a cosmetic fault.
void checkGridPlacement(const nlohmann::json& node,
                        const ParentContext& parent,
                        const std::string& path,
                        ValidationResult& r)
{
    auto positive = [&](const char* key) -> std::optional<long>
    {
        if (!node.contains(key))
        {
            return std::nullopt;
        }
        if (!node.at(key).is_number_integer())
        {
            r.warnings.push_back(path + ": \"" + std::string(key) + "\" must be an integer");
            return std::nullopt;
        }

        long value = node.at(key).get<long>();
        if (value < 1)
        {
            r.warnings.push_back(path + ": \"" + std::string(key) + "\" is 1-based, so it must be 1 or greater");
            return std::nullopt;
        }
        return value;
    };

    auto row = positive("row");
    auto col = positive("col");
    long rowSpan = positive("rowSpan").value_or(1);
    long colSpan = positive("colSpan").value_or(1);

    if (row && static_cast<size_t>(*row) + static_cast<size_t>(rowSpan) - 1 > parent.rows)
    {
        r.warnings.push_back(path + ": row " + std::to_string(*row) + " with rowSpan " + std::to_string(rowSpan) +
                             " runs past the grid's " + std::to_string(parent.rows) + " row(s)");
    }
    if (col && static_cast<size_t>(*col) + static_cast<size_t>(colSpan) - 1 > parent.cols)
    {
        r.warnings.push_back(path + ": col " + std::to_string(*col) + " with colSpan " + std::to_string(colSpan) +
                             " runs past the grid's " + std::to_string(parent.cols) + " column(s)");
    }
}

void checkContainer(const nlohmann::json& node, const std::string& path, ValidationResult& r, int depth)
{
    std::string type = node.value<std::string>("type", "absolute");

    ParentContext childContext;

    if (type == "grid")
    {
        childContext.kind = ParentKind::Grid;
        childContext.rows = checkTracks(node, "rows", path, r);
        childContext.cols = checkTracks(node, "cols", path, r);

        for (const char* key : {"gap", "padding"})
        {
            if (node.contains(key) && !node.at(key).is_number())
            {
                r.warnings.push_back(path + ": \"" + std::string(key) + "\" must be a number (pixels)");
            }
        }
    }

    if (!node.contains("children"))
    {
        r.warnings.push_back(path + ": \"" + type + "\" container has no \"children\"");
        return;
    }

    if (!node.at("children").is_array())
    {
        r.errors.push_back(path + ".children: must be an array");
        return;
    }

    const auto& children = node.at("children");
    for (size_t i = 0; i < children.size(); ++i)
    {
        checkNode(children[i], childContext, path + ".children[" + std::to_string(i) + "]", r, depth + 1);
    }

    if (type != "grid")
    {
        return;
    }

    // Run the real placement algorithm rather than a second copy of it here: whether a child
    // fits depends on what auto-flow has already claimed, which isn't visible per-child above.
    const auto diagnosis = ui::layout::diagnoseGrid(node);

    for (size_t i : diagnosis.unplaced)
    {
        r.warnings.push_back(path + ".children[" + std::to_string(i) +
                             "]: no free cell in the grid, so it will not be drawn");
    }
    for (size_t i : diagnosis.overlapping)
    {
        r.warnings.push_back(path + ".children[" + std::to_string(i) + "]: overlaps a cell an earlier child took");
    }
}

void checkNode(
    const nlohmann::json& node, const ParentContext& parent, const std::string& path, ValidationResult& r, int depth)
{
    if (!node.is_object())
    {
        r.errors.push_back(path + ": must be an object");
        return;
    }

    if (depth > kMaxDepth)
    {
        r.warnings.push_back(path + ": nested more than " + std::to_string(kMaxDepth) +
                             " containers deep; it will not be drawn");
        return;
    }

    if (parent.kind == ParentKind::Absolute)
    {
        // Still errors, even though ui::layout::resolve() no longer throws on a missing key
        // the way parseGauge()'s .at() calls used to: a gauge with no position or size is
        // never intentional, and refusing the reload keeps the last known-good config on
        // screen rather than silently drawing nothing.
        requireNumber(node, "center_x", path, r);
        requireNumber(node, "center_y", path, r);
        requireNumber(node, "width", path, r);
        requireNumber(node, "height", path, r);
    }
    else
    {
        checkGridPlacement(node, parent, path, r);
    }

    if (ui::layout::isContainer(node.value<std::string>("type", "digital_gauge")))
    {
        checkContainer(node, path, r, depth);
    }
    else
    {
        checkGaugeBody(node, path, r);
    }
}

// A page's or overlay's layout tree. `gauges` is the legacy spelling of an absolute
// container's children, and is checked as exactly that.
void checkLayoutSection(const nlohmann::json& owner, const std::string& pathPrefix, ValidationResult& r)
{
    if (owner.contains("layout") && owner.contains("gauges"))
    {
        r.warnings.push_back(pathPrefix + ": has both \"layout\" and \"gauges\"; \"gauges\" is ignored");
    }

    if (owner.contains("layout"))
    {
        // The root is positioned by the page, not by a parent, so it has no placement keys of
        // its own -- go straight to the container check.
        const auto& root = owner.at("layout");
        if (!root.is_object())
        {
            r.errors.push_back(pathPrefix + ".layout: must be an object");
            return;
        }
        if (!ui::layout::isContainer(root.value<std::string>("type", "absolute")))
        {
            r.warnings.push_back(pathPrefix + ".layout: \"type\" must be a container (\"grid\" or \"absolute\")");
        }

        checkContainer(root, pathPrefix + ".layout", r, 0);
        return;
    }

    if (!owner.contains("gauges"))
    {
        return;
    }

    if (!owner.at("gauges").is_array())
    {
        r.errors.push_back(pathPrefix + ".gauges: must be an array");
        return;
    }

    const auto& gauges = owner.at("gauges");
    const ParentContext absolute;

    for (size_t i = 0; i < gauges.size(); ++i)
    {
        checkNode(gauges[i], absolute, pathPrefix + ".gauges[" + std::to_string(i) + "]", r, 0);
    }
}

// src/main.cpp:197 only builds a Pager `if (config.contains("pages"))`, so pages is optional
// at the top level -- unlike config.schema.json, which requires it.
void checkPages(const nlohmann::json& config, ValidationResult& r)
{
    if (!config.contains("pages"))
    {
        return;
    }

    const auto& pages = config.at("pages");
    if (!pages.is_array())
    {
        r.errors.push_back("pages: must be an array");
        return;
    }

    for (size_t i = 0; i < pages.size(); ++i)
    {
        std::string pagePath = "pages[" + std::to_string(i) + "]";
        const auto& page = pages[i];

        if (!page.is_object())
        {
            r.errors.push_back(pagePath + ": must be an object");
            continue;
        }

        checkLayoutSection(page, pagePath, r);
    }
}

// SecondaryViewport passes its whole cfg straight into a Page (src/ui/secondary_viewport.cpp),
// so overlay gauges are parsed by exactly the same parseGauge() as page gauges.
void checkOverlay(const nlohmann::json& config, ValidationResult& r)
{
    if (!config.contains("overlay"))
    {
        return;
    }

    const auto& overlay = config.at("overlay");
    if (!overlay.is_object())
    {
        r.errors.push_back("overlay: must be an object");
        return;
    }

    checkLayoutSection(overlay, "overlay", r);
}

// src/io/can_channel_provider.cpp:31,60,66,71-73
void checkCanProvider(const nlohmann::json& canConfig, const std::string& path, ValidationResult& r)
{
    if (!canConfig.is_object())
    {
        r.errors.push_back(path + ": must be an object");
        return;
    }

    if (!canConfig.contains("messages"))
    {
        r.errors.push_back(path + ": missing required key \"messages\"");
        return;
    }

    const auto& messages = canConfig.at("messages");
    if (!messages.is_array())
    {
        r.errors.push_back(path + ".messages: must be an array");
        return;
    }

    for (size_t i = 0; i < messages.size(); ++i)
    {
        std::string msgPath = path + ".messages[" + std::to_string(i) + "]";
        const auto& msg = messages[i];

        if (!msg.is_object())
        {
            r.errors.push_back(msgPath + ": must be an object");
            continue;
        }

        requireNumber(msg, "id", msgPath, r);

        if (!msg.contains("channels"))
        {
            r.errors.push_back(msgPath + ": missing required key \"channels\"");
            continue;
        }

        const auto& channels = msg.at("channels");
        if (!channels.is_array())
        {
            r.errors.push_back(msgPath + ".channels: must be an array");
            continue;
        }

        for (size_t k = 0; k < channels.size(); ++k)
        {
            std::string chPath = msgPath + ".channels[" + std::to_string(k) + "]";
            const auto& ch = channels[k];

            if (!ch.is_object())
            {
                r.errors.push_back(chPath + ": must be an object");
                continue;
            }

            requireString(ch, "name", chPath, r);
            requireNumber(ch, "bitpos", chPath, r);
            requireNumber(ch, "length", chPath, r);
        }
    }
}

// src/io/lm_sensors_provider.cpp:65-67
void checkLmSensorsProvider(const nlohmann::json& sensors, const std::string& path, ValidationResult& r)
{
    if (!sensors.is_array())
    {
        r.errors.push_back(path + ": must be an array");
        return;
    }

    for (size_t i = 0; i < sensors.size(); ++i)
    {
        std::string p = path + "[" + std::to_string(i) + "]";
        const auto& sensor = sensors[i];

        if (!sensor.is_object())
        {
            r.errors.push_back(p + ": must be an object");
            continue;
        }

        requireString(sensor, "name", p, r);
        requireString(sensor, "chip", p, r);
        requireString(sensor, "feature", p, r);
    }
}

// src/main.cpp:143 / src/app/dash_state.cpp
void checkCsvProvider(const nlohmann::json& csv, const std::string& path, ValidationResult& r)
{
    if (!csv.is_object())
    {
        r.errors.push_back(path + ": must be an object");
        return;
    }

    requireString(csv, "file", path, r);

    if (csv.contains("skipFields") && !csv.at("skipFields").is_array())
    {
        r.errors.push_back(path + ".skipFields: must be an array");
    }

    // CsvChannelProvider::fromConfig() reads each group as an array of strings
    if (csv.contains("sampleGroups"))
    {
        const auto& groups = csv.at("sampleGroups");
        bool ok = groups.is_array();
        for (size_t i = 0; ok && i < groups.size(); ++i)
        {
            ok = groups[i].is_array() &&
                 std::all_of(groups[i].begin(), groups[i].end(), [](const auto& n) { return n.is_string(); });
        }
        if (!ok)
        {
            r.errors.push_back(path + ".sampleGroups: must be an array of arrays of column names");
        }
    }
}

// Both ends of the network channel protocol take a port, and both parse it as a uint16.
void checkPort(const nlohmann::json& owner, const std::string& path, ValidationResult& r)
{
    if (!owner.contains("port"))
    {
        return;
    }

    if (!owner.at("port").is_number_integer())
    {
        r.errors.push_back(path + ".port: must be an integer");
        return;
    }

    long port = owner.at("port").get<long>();
    if (port < 1 || port > 65535)
    {
        r.errors.push_back(path + ".port: must be between 1 and 65535");
    }
}

// src/net/network_channel_provider.cpp -- every field is optional and defaulted, so only the
// shape is checked here. A publisher that never appears isn't an error: the provider comes up
// with no channels and picks it up later (src/main.cpp's epochChanged() watcher).
void checkNetProvider(const nlohmann::json& net, const std::string& path, ValidationResult& r)
{
    if (!net.is_object())
    {
        r.errors.push_back(path + ": must be an object");
        return;
    }

    checkPort(net, path, r);

    for (const char* key : {"timeoutMs", "discoveryTimeoutMs"})
    {
        if (net.contains(key) && (!net.at(key).is_number() || net.at(key).get<double>() <= 0.0))
        {
            r.errors.push_back(path + "." + key + ": must be a positive number");
        }
    }
}

void checkProviders(const nlohmann::json& config, ValidationResult& r)
{
    if (!config.contains("providers"))
    {
        r.errors.push_back("missing required key \"providers\"");
        return;
    }

    const auto& providers = config.at("providers");
    if (!providers.is_object())
    {
        r.errors.push_back("providers: must be an object");
        return;
    }

    for (const auto& [key, value] : providers.items())
    {
        if (key == "can")
        {
            if (!value.is_array())
            {
                r.errors.push_back("providers.can: must be an array");
                continue;
            }
            for (size_t i = 0; i < value.size(); ++i)
            {
                checkCanProvider(value[i], "providers.can[" + std::to_string(i) + "]", r);
            }
        }
        else if (key == "lm-sensors")
        {
            checkLmSensorsProvider(value, "providers.lm-sensors", r);
        }
        else if (key == "gpsd")
        {
            // src/io/gpsd_channel_provider.cpp:13-14 -- every field is defaulted, nothing to
            // validate.
        }
        else if (key == "csv")
        {
            checkCsvProvider(value, "providers.csv", r);
        }
        else if (key == "net")
        {
            checkNetProvider(value, "providers.net", r);
        }
        else
        {
            // Not fatal -- src/app/dash_state.cpp (formerly src/main.cpp:160) just logs and
            // moves on.
            r.warnings.push_back("providers: unknown provider type \"" + key + "\"");
        }
    }
}

// Which measurement each channel comes from, as far as the config alone can tell: the CAN message
// that defines it, or gpsd for the gps.* channels when gpsd is configured. Channels from CSV
// playback, the network, lm-sensors or anything derived aren't in the map -- they can't be told
// apart from the config.
std::map<std::string, std::string> channelSources(const nlohmann::json& config)
{
    std::map<std::string, std::string> sources;
    if (!config.contains("providers") || !config.at("providers").is_object())
    {
        return sources;
    }
    const auto& providers = config.at("providers");

    if (providers.contains("can") && providers.at("can").is_array())
    {
        for (const auto& bus : providers.at("can"))
        {
            if (!bus.is_object() || !bus.contains("messages") || !bus.at("messages").is_array())
            {
                continue;
            }
            const std::string interface = bus.value("interface", "can0");
            for (const auto& msg : bus.at("messages"))
            {
                if (!msg.is_object() || !msg.contains("channels") || !msg.at("channels").is_array())
                {
                    continue;
                }
                const std::string source =
                    std::format("CAN message {} on {}", msg.contains("id") ? msg.at("id").dump() : "?", interface);
                for (const auto& channel : msg.at("channels"))
                {
                    if (channel.is_object() && channel.contains("name") && channel.at("name").is_string())
                    {
                        // The first definition wins, as it does in the channel manager
                        sources.emplace(channel.at("name").get<std::string>(), source);
                    }
                }
            }
        }
    }

    return sources;
}

std::optional<std::string>
sourceOf(const std::string& channel, const std::map<std::string, std::string>& sources, bool haveGpsd)
{
    if (auto it = sources.find(channel); it != sources.end())
    {
        return it->second;
    }
    if (haveGpsd && channel.starts_with("gps."))
    {
        return "gpsd";
    }
    return std::nullopt;
}

// A lap timer reads its position channels (and time channel) as one measurement, so channels
// from different measurements -- two CAN messages, or CAN and gpsd -- never give it a position.
// The timer reports that at runtime too; catching it here puts it on screen before the car moves.
void checkLapTimerSources(const nlohmann::json& entry,
                          const std::string& path,
                          const nlohmann::json& config,
                          ValidationResult& r)
{
    const auto sources = channelSources(config);
    const bool haveGpsd =
        config.contains("providers") && config.at("providers").is_object() && config.at("providers").contains("gpsd");

    // src/laps/lap_timer.cpp makeLapTimer(): these defaults
    std::vector<std::pair<std::string, std::string>> channels = {
        {"latitudeChannel", entry.value("latitudeChannel", "latitude")},
        {"longitudeChannel", entry.value("longitudeChannel", "longitude")}};
    if (entry.contains("timeChannel"))
    {
        channels.emplace_back("timeChannel", entry.at("timeChannel").get<std::string>());
    }

    std::optional<std::pair<std::string, std::string>> firstKnown; // key, source
    for (const auto& [key, name] : channels)
    {
        auto source = sourceOf(name, sources, haveGpsd);
        if (!source)
        {
            continue;
        }
        if (!firstKnown)
        {
            firstKnown = {key, *source};
        }
        else if (*source != firstKnown->second)
        {
            r.warnings.push_back(std::format("{}: {} ({}) and {} ({}) are different measurements, so they never "
                                             "read as one fix and this timer will never see a position",
                                             path,
                                             firstKnown->first,
                                             firstKnown->second,
                                             key,
                                             *source));
            return;
        }
    }
}

// src/laps/lap_timer.cpp -- a missing trackPath key throws, but a trackPath that doesn't
// resolve to a real file is already handled: makeLapTimer() returns nullptr, and that timer is
// left out.
void checkLapTimer(const nlohmann::json& config, ValidationResult& r)
{
    if (!config.contains("lap_timer"))
    {
        return;
    }

    const auto& lapTimer = config.at("lap_timer");
    if (!lapTimer.is_object() && !lapTimer.is_array())
    {
        r.errors.push_back("lap_timer: must be an object, or an array of them");
        return;
    }

    // Every timer publishes channels named after its prefix, so two timers sharing one would
    // collide in the channel manager (src/laps/lap_timer.cpp:53 onwards).
    std::set<std::string> prefixes;

    // A lone object is the single-timer case: same rules, no index in the path.
    size_t count = lapTimer.is_array() ? lapTimer.size() : 1;
    for (size_t i = 0; i < count; ++i)
    {
        const auto& entry = lapTimer.is_array() ? lapTimer[i] : lapTimer;
        std::string path = lapTimer.is_array() ? "lap_timer[" + std::to_string(i) + "]" : "lap_timer";

        if (!entry.is_object())
        {
            r.errors.push_back(path + ": must be an object");
            continue;
        }

        // A track that doesn't resolve leaves that timer out rather than failing the build
        // (makeLapTimer() returns nullptr), so it's a warning: otherwise lap timing just quietly
        // isn't there.
        if (requireString(entry, "trackPath", path, r))
        {
            const auto track = entry.at("trackPath").get<std::string>();
            if (!resources::isPath(track) && !resources::find(resources::kTracks, track))
            {
                r.warnings.push_back(path + ".trackPath: no track named \"" + track + "\"");
            }
        }

        // makeLapTimer() reads these with .value()/.get<std::string>(), which throw on a non-string
        bool channelsOk = true;
        for (const char* key : {"latitudeChannel", "longitudeChannel", "timeChannel"})
        {
            if (entry.contains(key))
            {
                channelsOk = requireString(entry, key, path, r) && channelsOk;
            }
        }
        if (channelsOk)
        {
            checkLapTimerSources(entry, path, config, r);
        }

        // src/laps/lap_timer.cpp:366 -- absent means "lap".
        std::string prefix = "lap";
        if (entry.contains("prefix"))
        {
            if (!requireString(entry, "prefix", path, r))
            {
                continue;
            }
            prefix = entry.at("prefix").get<std::string>();
            if (prefix.empty())
            {
                r.errors.push_back(path + ": \"prefix\" must not be empty");
                continue;
            }
        }

        if (!prefixes.insert(prefix).second)
        {
            r.errors.push_back(path + ": duplicate prefix \"" + prefix + "\"");
        }
    }
}

// src/data/rollover_accumulator.cpp -- an entry with an unresolvable "source" or
// "resetChannel" name is skipped (with a stderr warning) rather than throwing, so those aren't
// checked here; only the shape of the config itself is.
void checkAccumulators(const nlohmann::json& config, ValidationResult& r)
{
    if (!config.contains("accumulators"))
    {
        return;
    }

    const auto& accumulators = config.at("accumulators");
    if (!accumulators.is_object() && !accumulators.is_array())
    {
        r.errors.push_back("accumulators: must be an object, or an array of them");
        return;
    }

    // A lone object is the single-accumulator case, same convention as "lap_timer".
    size_t count = accumulators.is_array() ? accumulators.size() : 1;
    for (size_t i = 0; i < count; ++i)
    {
        const auto& entry = accumulators.is_array() ? accumulators[i] : accumulators;
        std::string path = accumulators.is_array() ? "accumulators[" + std::to_string(i) + "]" : "accumulators";

        if (!entry.is_object())
        {
            r.errors.push_back(path + ": must be an object");
            continue;
        }

        requireString(entry, "name", path, r);
        requireString(entry, "source", path, r);
        requireNumber(entry, "max", path, r);

        if (entry.contains("min") && !entry.at("min").is_number())
        {
            r.errors.push_back(path + ".min: must be a number");
        }
    }
}

// src/annunciator/channel_annunciator_provider.cpp:22,65 -- both the primary condition and
// each "and" guard require a "channel" key.
void checkAnnunciator(const nlohmann::json& config, ValidationResult& r)
{
    if (!config.contains("annunciator"))
    {
        return;
    }

    const auto& annunciatorConfig = config.at("annunciator");
    if (!annunciatorConfig.is_object())
    {
        r.errors.push_back("annunciator: must be an object");
        return;
    }

    if (!annunciatorConfig.contains("channels"))
    {
        return;
    }

    const auto& entries = annunciatorConfig.at("channels");
    if (!entries.is_array())
    {
        r.errors.push_back("annunciator.channels: must be an array");
        return;
    }

    for (size_t i = 0; i < entries.size(); ++i)
    {
        std::string entryPath = "annunciator.channels[" + std::to_string(i) + "]";
        const auto& entry = entries[i];

        if (!entry.is_object())
        {
            r.errors.push_back(entryPath + ": must be an object");
            continue;
        }

        requireString(entry, "channel", entryPath, r);

        if (!entry.contains("and"))
        {
            continue;
        }

        const auto& guards = entry.at("and");
        if (!guards.is_array())
        {
            r.errors.push_back(entryPath + ".and: must be an array");
            continue;
        }

        for (size_t g = 0; g < guards.size(); ++g)
        {
            std::string guardPath = entryPath + ".and[" + std::to_string(g) + "]";
            if (!guards[g].is_object())
            {
                r.errors.push_back(guardPath + ": must be an object");
                continue;
            }
            requireString(guards[g], "channel", guardPath, r);
        }
    }
}

// src/ui/pager.cpp:41,44,53-54
void checkPager(const nlohmann::json& config, ValidationResult& r)
{
    if (!config.contains("pager"))
    {
        return;
    }

    const auto& pager = config.at("pager");
    if (!pager.is_object())
    {
        r.errors.push_back("pager: must be an object");
        return;
    }

    // Pager(...) treats an empty object the same as "no pager config" and returns before
    // touching "mode" (src/ui/pager.cpp:36-38).
    if (pager.empty())
    {
        return;
    }

    if (!requireString(pager, "mode", "pager", r))
    {
        return;
    }

    std::string mode = pager.at("mode").get<std::string>();
    if (mode == "selector")
    {
        requireString(pager, "channel", "pager", r);
    }
    else if (mode == "next_prev")
    {
        requireString(pager, "next", "pager", r);
        requireString(pager, "prev", "pager", r);
    }
    else
    {
        // Not fatal -- src/ui/pager.cpp:66 just logs and leaves the pager without a mode.
        r.warnings.push_back("pager: unknown mode \"" + mode + "\"");
    }
}

// src/main.cpp:220
void checkRaceCapture(const nlohmann::json& config, ValidationResult& r)
{
    if (!config.contains("racecapture"))
    {
        return;
    }

    const auto& raceCapture = config.at("racecapture");
    if (!raceCapture.is_object())
    {
        r.errors.push_back("racecapture: must be an object");
        return;
    }

    requireString(raceCapture, "deviceId", "racecapture", r);
}

// src/net/channel_publisher.cpp. Which interface exists is left to the constructor: it fails
// with the list of candidates, and applyConfig() falls back to the last known-good config, so
// there's nothing validate() could add by duplicating the lookup here.
void checkBroadcast(const nlohmann::json& config, ValidationResult& r)
{
    if (!config.contains("broadcast"))
    {
        return;
    }

    const auto& broadcast = config.at("broadcast");
    if (!broadcast.is_object())
    {
        r.errors.push_back("broadcast: must be an object");
        return;
    }

    checkPort(broadcast, "broadcast", r);

    if (broadcast.contains("interface") && !broadcast.at("interface").is_string())
    {
        r.errors.push_back("broadcast.interface: must be a string");
    }

    for (const char* key : {"rate", "metadataRate", "maxPayload"})
    {
        if (broadcast.contains(key) && (!broadcast.at(key).is_number() || broadcast.at(key).get<double>() <= 0.0))
        {
            r.errors.push_back("broadcast." + std::string(key) + ": must be a positive number");
        }
    }
}

} // namespace

ValidationResult validate(const nlohmann::json& config)
{
    ValidationResult result;

    if (!config.is_object())
    {
        result.errors.push_back("config: top level must be an object");
        return result;
    }

    checkProviders(config, result);
    checkPages(config, result);
    checkOverlay(config, result);
    checkLapTimer(config, result);
    checkAccumulators(config, result);
    checkAnnunciator(config, result);
    checkPager(config, result);
    checkRaceCapture(config, result);
    checkBroadcast(config, result);

    return result;
}

} // namespace app
