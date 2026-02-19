#include "data/builtin_channels.h"
#include "data/channel_manager.h"
#include "io/csv_channel_provider.h"
#include "laps/lap_timer.h"
#include "log/logger.h"
#include "log/racecapture_uploader.h"

#include <fstream>
#include <iostream>
#include <set>
#include <string_view>
#include <thread>
#include <nlohmann/json.hpp>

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

    nlohmann::json config = nlohmann::json::parse(cfgFile);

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

    // Set up lap timer (optional)
    lap_timer::LapTimer* lapTimer = nullptr;
    if (config.contains("lap_timer"))
    {
        auto timer = lap_timer::makeLapTimer(config.at("lap_timer"), *channelManager);
        if (timer)
        {
            lapTimer = timer.get();
            channelManager->add(std::move(timer));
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
    auto epoch = std::chrono::steady_clock::now();
    size_t rowsProcessed = 0;

    std::chrono::steady_clock::time_point wallStart;
    double csvStart = 0.0;
    bool firstRow = true;

    while (auto t = csvProvider->step())
    {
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

        if (lapTimer)
        {
            auto simTime = epoch + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                       std::chrono::duration<double>(*t));
            lapTimer->update(simTime);
        }

        logger.step();
    }

    std::cout << std::format("Replay complete: {} rows processed, output: {}", rowsProcessed, logger.path())
              << std::endl;

    return 0;
}
