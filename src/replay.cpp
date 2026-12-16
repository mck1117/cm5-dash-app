#include "app/config_validate.h"
#include "data/builtin_channels.h"
#include "data/channel_manager.h"
#include "data/clock.h"
#include "data/rollover_accumulator.h"
#include "io/csv_channel_provider.h"
#include "laps/lap_timer.h"
#include "log/logger.h"
#include "log/racecapture_uploader.h"

#include <chrono>
#include <format>
#include <fstream>
#include <iostream>
#include <optional>
#include <set>
#include <string_view>
#include <thread>
#include <vector>
#include <nlohmann/json.hpp>

namespace
{

int runReplay(const nlohmann::json& config, bool realtime)
{
    auto channelManager = std::make_unique<data::ChannelManager>();

    data::BuiltinChannels* builtinChannels;
    if (realtime)
    {
        auto builtins = std::make_unique<data::BuiltinChannels>();
        builtinChannels = builtins.get();
        channelManager->add(std::move(builtins));
    }

    // Set up CSV provider
    io::CsvChannelProvider* csvProvider = nullptr;

    if (config.contains("providers") && config.at("providers").contains("csv"))
    {
        const auto& csvConfig = config.at("providers").at("csv");
        std::string csvFile = csvConfig.at("file").get<std::string>();
        double skip = csvConfig.value("skip", 0.0);
        std::set<std::string> skipFields;
        if (csvConfig.contains("skipFields"))
        {
            for (const auto& field : csvConfig.at("skipFields"))
            {
                skipFields.insert(field.get<std::string>());
            }
        }
        // rate=1.0 — step() ignores rate anyway
        auto provider = std::make_unique<io::CsvChannelProvider>(csvFile, skip, 1.0, std::move(skipFields));
        if (!provider->isValid())
        {
            std::cerr << "CSV provider failed to load" << std::endl;
            return 1;
        }
        csvProvider = provider.get();
        channelManager->add(std::move(provider));
    }
    else
    {
        std::cerr << "Config must have providers.csv for replay" << std::endl;
        return 1;
    }

    // Set up lap timers (optional; one per entry when the section is an array)
    std::vector<lap_timer::LapTimer*> lapTimers;
    if (config.contains("lap_timer"))
    {
        for (auto& timer : lap_timer::makeLapTimers(config.at("lap_timer"), *channelManager))
        {
            lapTimers.push_back(timer.get());
            channelManager->add(std::move(timer));
        }
    }

    // Set up accumulators (optional; one per entry when the section is an array)
    std::vector<data::RolloverAccumulator*> accumulators;
    if (config.contains("accumulators"))
    {
        for (auto& accumulator : data::makeAccumulators(config.at("accumulators"), *channelManager))
        {
            accumulators.push_back(accumulator.get());
            channelManager->add(std::move(accumulator));
        }
    }

    // Set up racecapture upload (optional)
    std::optional<logging::RaceCaptureUploader> racecapture;
    if (realtime && config.contains("racecapture"))
    {
        const auto& rcConfig = config.at("racecapture");
        const auto key = rcConfig.at("deviceId").get<std::string>();
        racecapture.emplace(*channelManager, "telemetry.podium.live", 8080, key, 10);
    }

    // Set up logger
    std::string logDir = ".";
    if (config.contains("log"))
    {
        const auto& logConfig = config.at("log");
        logDir = logConfig.value("dir", ".");
    }

    logging::Logger logger(*channelManager, logDir);

    // Replay loop
    size_t rowsProcessed = 0;

    std::chrono::steady_clock::time_point wallStart;
    double csvStart = 0.0;
    bool firstRow = true;

    // Channel timing runs on the log's timeline: data::now() is set to each row's sample time
    // before the row is played, so values arrive, and expire, when they would have in the car,
    // and the output doesn't depend on how fast the replay runs.
    data::ReplayClock replayClock(csvProvider->sampleTimeOf(csvProvider->nextRowTime().value_or(0.0)));

    while (auto next = csvProvider->nextRowTime())
    {
        const auto rowTime = csvProvider->sampleTimeOf(*next);
        replayClock.set(rowTime);

        auto t = csvProvider->step();
        ++rowsProcessed;

        if (realtime)
        {
            builtinChannels->update();

            if (firstRow)
            {
                wallStart = std::chrono::steady_clock::now();
                csvStart = *t;
                firstRow = false;
            }
            else
            {
                auto target = wallStart + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                              std::chrono::duration<double>(*t - csvStart));
                std::this_thread::sleep_until(target);
            }
        }

        // The lap timer runs on the same timeline as the channels it reads
        for (auto* lapTimer : lapTimers)
        {
            lapTimer->update(rowTime);
        }

        for (auto* accumulator : accumulators)
        {
            accumulator->update();
        }

        logger.step();
    }

    std::cout << std::format("Replay complete: {} rows processed, output: {}", rowsProcessed, logger.path())
              << std::endl;

    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    bool realtime = false;
    std::string configPath;

    for (int i = 1; i < argc; ++i)
    {
        std::string_view arg(argv[i]);
        if (arg == "--realtime" || arg == "-r")
        {
            realtime = true;
        }
        else if (configPath.empty())
        {
            configPath = argv[i];
        }
        else
        {
            std::cerr << "Usage: rayreplay [--realtime] <config.json>" << std::endl;
            return 1;
        }
    }

    if (configPath.empty())
    {
        std::cerr << "Usage: rayreplay [--realtime] <config.json>" << std::endl;
        return 1;
    }

    std::ifstream cfgFile(configPath);
    if (!cfgFile.is_open())
    {
        std::cerr << "Could not open config: " << configPath << std::endl;
        return 1;
    }

    nlohmann::json config;
    try
    {
        config = nlohmann::json::parse(cfgFile);
    }
    catch (const nlohmann::json::exception& e)
    {
        std::cerr << "JSON parse error: " << e.what() << std::endl;
        return 1;
    }

    // Not a full replacement for buildDashState()'s construction path -- replay.cpp has its
    // own, separate one -- but it catches the same class of typo/missing-key mistakes before
    // they turn into an uncaught exception.
    auto validation = app::validate(config);
    for (const auto& warning : validation.warnings)
    {
        std::cerr << "warning: " << warning << std::endl;
    }
    if (!validation.ok())
    {
        for (const auto& error : validation.errors)
        {
            std::cerr << "error: " << error << std::endl;
        }
        return 1;
    }

    try
    {
        return runReplay(config, realtime);
    }
    catch (const std::exception& e)
    {
        std::cerr << "Replay failed: " << e.what() << std::endl;
        return 1;
    }
}
