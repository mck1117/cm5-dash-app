#include "config_validate.h"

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

void checkGauge(const nlohmann::json& gauge, const std::string& path, ValidationResult& r)
{
    if (!gauge.is_object())
    {
        r.errors.push_back(path + ": must be an object");
        return;
    }

    // src/ui/page.cpp:80-84
    requireNumber(gauge, "center_x", path, r);
    requireNumber(gauge, "center_y", path, r);
    requireNumber(gauge, "width", path, r);
    requireNumber(gauge, "height", path, r);

    std::string type = gauge.value<std::string>("type", "digital_gauge");

    static const std::set<std::string> knownTypes = {
        "digital_gauge", "bargraph", "tape_gauge", "annunciator", "track_map", "shift_lights"};
    if (!knownTypes.count(type))
    {
        // Not fatal -- src/ui/page.cpp:227 drops an unrecognised type and returns nullptr.
        r.warnings.push_back(path + ": unknown gauge type \"" + type + "\"");
    }

    // The annunciator panel and track map don't take a "channel" (src/ui/page.cpp:93,105);
    // every other gauge type looks one up at src/ui/page.cpp:135.
    if (type != "annunciator" && type != "track_map")
    {
        requireString(gauge, "channel", path, r);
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

void checkGaugesArray(const nlohmann::json& gauges, const std::string& pathPrefix, ValidationResult& r)
{
    if (!gauges.is_array())
    {
        r.errors.push_back(pathPrefix + ".gauges: must be an array");
        return;
    }

    for (size_t i = 0; i < gauges.size(); ++i)
    {
        checkGauge(gauges[i], pathPrefix + ".gauges[" + std::to_string(i) + "]", r);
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

        if (page.contains("gauges"))
        {
            checkGaugesArray(page.at("gauges"), pagePath, r);
        }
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

    if (overlay.contains("gauges"))
    {
        checkGaugesArray(overlay.at("gauges"), "overlay", r);
    }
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
        else
        {
            // Not fatal -- src/app/dash_state.cpp (formerly src/main.cpp:160) just logs and
            // moves on.
            r.warnings.push_back("providers: unknown provider type \"" + key + "\"");
        }
    }
}

// src/laps/lap_timer.cpp:375 -- a missing trackPath key throws, but a trackPath that doesn't
// resolve to a real file is already handled: loadTrackFile() returns nullopt and
// makeLapTimer() returns nullptr, so lap timing is silently disabled.
void checkLapTimer(const nlohmann::json& config, ValidationResult& r)
{
    if (!config.contains("lap_timer"))
    {
        return;
    }

    const auto& lapTimer = config.at("lap_timer");
    if (!lapTimer.is_object())
    {
        r.errors.push_back("lap_timer: must be an object");
        return;
    }

    requireString(lapTimer, "trackPath", "lap_timer", r);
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
    checkAnnunciator(config, result);
    checkPager(config, result);
    checkRaceCapture(config, result);

    return result;
}

} // namespace app
