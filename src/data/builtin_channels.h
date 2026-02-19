#pragma once

#include "channel_manager.h"

namespace data
{

class BuiltinChannels : public ChannelProviderBase
{
public:
    BuiltinChannels();

    void update();

private:
    const std::chrono::steady_clock::time_point startTime_;

    TimeoutChannel& uptime_;
    TimeoutChannel& hours_;
    TimeoutChannel& minutes_;
    TimeoutChannel& seconds_;
    TimeoutChannel& utc_;
};

} // namespace data
