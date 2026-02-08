#pragma once

#include <nlohmann/json.hpp>

#include "data/channel_manager.h"

#include <atomic>
#include <thread>

namespace io
{

class GpsdChannelProvider final : public data::ChannelProviderBase
{
public:
    GpsdChannelProvider(const nlohmann::json& config);
    ~GpsdChannelProvider();

private:
    void readLoop();

    std::string host_;
    std::string port_;

    data::TimeoutChannel* latitude_ = nullptr;
    data::TimeoutChannel* longitude_ = nullptr;
    data::TimeoutChannel* altitude_ = nullptr;
    data::TimeoutChannel* speed_ = nullptr;
    data::TimeoutChannel* heading_ = nullptr;
    data::TimeoutChannel* satellites_ = nullptr;
    data::TimeoutChannel* eph_ = nullptr;
    data::TimeoutChannel* mode_ = nullptr;

    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace io
