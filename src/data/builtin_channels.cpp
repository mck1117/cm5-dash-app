#include "builtin_channels.h"

#include <utility>

using std::chrono::duration;
using std::chrono::milliseconds;
using std::chrono::steady_clock;

namespace {

data::TimeoutChannel* makeChannel(std::vector<std::unique_ptr<data::Channel>>& channels, const std::string& name, const std::string& unit, int timeoutMs, size_t digits)
{
    auto channel = std::make_unique<data::TimeoutChannel>(name, unit, timeoutMs, digits);
    auto channelPtr = channel.get();

    channels.push_back(std::move(channel));

    return channelPtr;
}

} // anonymous namespace

namespace data {

BuiltinChannels::BuiltinChannels()
    : startTime_(steady_clock::now())
    , uptime_(*makeChannel(channels_, "Uptime", "sec", 1000, 1))
    , unixTime_(*makeChannel(channels_, "UnixTime", "", 1000, 0))
{
}

void BuiltinChannels::update()
{
    uptime_.set(duration<double>(steady_clock::now() - startTime_).count());
    unixTime_.set(time(nullptr));
}

} // namespace data
