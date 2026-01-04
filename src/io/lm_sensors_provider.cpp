#include "lm_sensors_provider.h"

#include <sensors/error.h>

#include <iostream>
#include <thread>
#include <format>

namespace io {

LmSensorsProvider::LmSensorsProvider(const nlohmann::json& config) {
    auto chips = sensors::get_detected_chips();

    (void)chips;


    for (const auto& sensor : config) {

        /*
        Example json for an lm-sensors channel:

        {
            "name": "DashCpuTemp",
            "path": "/sys/class/hwmon/hwmon0/temp1_input",
            "digits": 1
        }
        */

        auto name = sensor.at("name").get<std::string>();
        auto path = sensor.at("path").get<std::string>();
        auto digits = sensor.value<float>("digits", 0);

        sensors::feature f {path};

        std::string unit {"unknown"};

        switch (f.type()) {
        case sensors::feature_type::temp:
            unit = "C";
            break;
        case sensors::feature_type::fan:
            unit = "RPM";
            break;
        case sensors::feature_type::current:
            unit = "A";
            break;
        default: break;
        }

        auto s = f.subfeatures();

        // Find the subfeature of type input (the actual value)
        auto it = std::find_if(s.begin(), s.end(),
            [](const sensors::subfeature& sub) {
                return sub.type() == sensors::subfeature_type::input;
            });

        if (it == s.end()) {
            std::cerr << "No input subfeature found for sensor: " << name << " at " << path << std::endl;
            continue;
        }

        auto channel = std::make_unique<data::Channel>(name, unit, 2000, digits);
        entries_.push_back(Entry{*it, channel.get()});
        channels_.push_back(std::move(channel));

        std::cout << std::format("Added lm-sensors channel {} at {} path {}.{}.{}\n", name, path, f.chip().name(), f.name(), it->name());
    }

    if (!entries_.empty()) {
        running_ = true;
        thread_ = std::thread(&LmSensorsProvider::processLoop, this);
    }
}

LmSensorsProvider::~LmSensorsProvider() {
    if (running_) {
        running_ = false;
        if (thread_.joinable()) {
            thread_.join();
        }
    }
}

void LmSensorsProvider::processLoop() {
    while (running_) {
        for (auto& entry : entries_) {
            entry.channel->set(entry.subfeature.read());
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

} // namespace io
