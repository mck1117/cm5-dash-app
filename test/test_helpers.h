#pragma once

#include "data/channel.h"
#include "data/channel_manager.h"

#include <mutex>

// ChannelProvider with TimeoutChannels — for tests that need set() with auto-expiry
class TestChannelProvider : public data::ChannelProviderBase
{
public:
    data::TimeoutChannel* addChannel(const std::string& name,
                                     const std::string& unit = "",
                                     int timeoutMs = 60000,
                                     size_t digits = 0)
    {
        auto channel = std::make_unique<data::TimeoutChannel>(name, unit, timeoutMs, digits);
        data::TimeoutChannel* ptr = channel.get();
        channels_.push_back(std::move(channel));
        return ptr;
    }
};

// Channel with no timeout — value persists until explicitly cleared
class ControllableChannel : public data::Channel
{
public:
    ControllableChannel(const std::string& name, const std::string& unit, size_t digits)
        : Channel(name, unit, digits)
    {
    }

    std::optional<double> get() const override
    {
        std::scoped_lock lock(mutex_);
        return value_;
    }

    void set(double value)
    {
        std::scoped_lock lock(mutex_);
        value_ = value;
    }

    void clear()
    {
        std::scoped_lock lock(mutex_);
        value_ = std::nullopt;
    }

private:
    mutable std::mutex mutex_;
    std::optional<double> value_;
};

// ChannelProvider with ControllableChannels — for tests that need set()/clear() without timeouts
class ControllableChannelProvider : public data::ChannelProviderBase
{
public:
    ControllableChannel* addChannel(const std::string& name, const std::string& unit = "", size_t digits = 0)
    {
        auto channel = std::make_unique<ControllableChannel>(name, unit, digits);
        ControllableChannel* ptr = channel.get();
        channels_.push_back(std::move(channel));
        return ptr;
    }
};
