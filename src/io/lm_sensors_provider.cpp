#include "lm_sensors_provider.h"

#include <sensors/error.h>

#include <iostream>
#include <thread>
#include <format>

namespace
{
std::string featureTypeToUnit(sensors::feature_type f)
{
    switch (f)
    {
    case sensors::feature_type::temp: return "C";
    case sensors::feature_type::fan: return "RPM";
    case sensors::feature_type::current: return "A";
    default: return "unknown";
    }
}
} // anonymous namespace

namespace io
{

LmSensorsProvider::LmSensorsProvider(const nlohmann::json& config)
{
    auto chips = sensors::get_detected_chips();

    std::cout << "Detected lm-sensors chips:" << std::endl;
    for (const auto& chip : chips)
    {
        std::cout << std::format("  Chip: {} at path {}", chip.name(), chip.path()) << std::endl;

        for (const auto& feature : chip.features())
        {
            std::cout << std::format("    Feature: {} type {}", feature.name(), static_cast<int>(feature.type()))
                      << std::endl;

            for (const auto& subfeature : feature.subfeatures())
            {
                std::cout << std::format(
                                 "      Subfeature: {} type {}", subfeature.name(), static_cast<int>(subfeature.type()))
                          << std::endl;
            }
        }
    }

    channels_.reserve(config.size());

    for (const auto& sensor : config)
    {

        /*
        Example json for an lm-sensors channel:

        {
            "name": "DashCpuTemp",
            "chip": "cpu_thermal-virtual-",
            "feature": "temp1",
            "digits": 1
        }
        */

        auto name = sensor.at("name").get<std::string>();
        auto requestedChip = sensor.at("chip").get<std::string>();
        auto requestedFeature = sensor.at("feature").get<std::string>();
        auto digits = sensor.value<float>("digits", 0);

        // Find the chip
        auto chipIt = std::find_if(chips.begin(),
                                   chips.end(),
                                   [&](const sensors::chip_name& c)
                                   {
                                       auto x = c.name();
                                       x.resize(std::strlen(x.c_str()));

                                       return x == requestedChip;
                                   });

        if (chipIt == chips.end())
        {
            std::cerr << "Chip not found for lm-sensors channel: " << name << " chip: " << requestedChip << std::endl;
            continue;
        }

        sensors::chip_name chip = *chipIt;
        auto features = chip.features();

        // Find the feature
        auto featureIt = std::find_if(
            features.begin(), features.end(), [&](const sensors::feature& f) { return f.name() == requestedFeature; });

        if (featureIt == chip.features().end())
        {
            std::cerr << "Feature not found for lm-sensors channel: " << name << " feature: " << requestedFeature
                      << std::endl;
            continue;
        }

        sensors::feature feature = *featureIt;

        auto s = feature.subfeatures();

        // Find the subfeature of type input (the actual value)
        auto it =
            std::find_if(s.begin(),
                         s.end(),
                         [](const sensors::subfeature& sub) { return sub.type() == sensors::subfeature_type::input; });

        if (it == s.end())
        {
            std::cerr << std::format("No input subfeature found for sensor: {} at chip {} feature {}",
                                     name,
                                     requestedChip,
                                     requestedFeature)
                      << std::endl;
            continue;
        }

        std::string unit = featureTypeToUnit(feature.type());

        auto channel = std::make_unique<data::TimeoutChannel>(name, unit, 2000, digits);
        entries_.push_back(Entry{*it, channel.get()});
        channels_.push_back(std::move(channel));

        std::cout << std::format("Added lm-sensors channel {} at {}.{}.{}, decoded unit {}",
                                 name,
                                 requestedChip,
                                 requestedFeature,
                                 it->name(),
                                 unit)
                  << std::endl;
    }

    if (!entries_.empty())
    {
        running_ = true;
        thread_ = std::thread(&LmSensorsProvider::processLoop, this);
    }
}

LmSensorsProvider::~LmSensorsProvider()
{
    if (running_)
    {
        running_ = false;
        if (thread_.joinable())
        {
            thread_.join();
        }
    }
}

void LmSensorsProvider::processLoop()
{
    auto nextTime = std::chrono::steady_clock::now();

    while (running_)
    {
        std::this_thread::sleep_until(nextTime);
        nextTime += std::chrono::milliseconds(100);

        for (auto& entry : entries_)
        {
            entry.channel->set(entry.subfeature.read());
        }
    }
}

} // namespace io
