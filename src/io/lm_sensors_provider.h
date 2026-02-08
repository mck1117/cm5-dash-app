#pragma once

#include <nlohmann/json.hpp>
#include <sensors-c++/sensors.h>

#include "data/channel_manager.h"

#include <atomic>
#include <thread>

namespace io
{

class LmSensorsProvider final : public data::ChannelProviderBase
{
public:
    LmSensorsProvider(const nlohmann::json& config);
    ~LmSensorsProvider();

private:
    void processLoop();

    struct Entry
    {
        sensors::subfeature subfeature;
        data::TimeoutChannel* channel;
    };

    std::vector<Entry> entries_;

    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace io
