#include "builtin_channels.h"

#include <chrono>
#include <utility>

using std::chrono::days;
using std::chrono::duration;
using std::chrono::floor;
using std::chrono::hh_mm_ss;
using std::chrono::milliseconds;
using std::chrono::steady_clock;
using std::chrono::system_clock;
using namespace std::chrono_literals;

namespace
{

data::TimeoutChannel* makeChannel(std::vector<std::unique_ptr<data::Channel>>& channels,
                                  const std::string& name,
                                  const std::string& unit,
                                  int timeoutMs,
                                  size_t digits)
{
    auto channel = std::make_unique<data::TimeoutChannel>(name, unit, timeoutMs, digits);
    auto channelPtr = channel.get();

    channels.push_back(std::move(channel));

    return channelPtr;
}

} // anonymous namespace

namespace data
{

BuiltinChannels::BuiltinChannels()
    : startTime_(steady_clock::now())
    , uptime_(*makeChannel(channels_, "Time", "sec", 1000, 3))
    , hours_(*makeChannel(channels_, "time.hours", "hr", 1000, 0))
    , minutes_(*makeChannel(channels_, "time.minutes", "min", 1000, 0))
    , seconds_(*makeChannel(channels_, "time.seconds", "sec", 1000, 3))
    , utc_(*makeChannel(channels_, "Utc", "sec", 1000, 3))
{
}

void BuiltinChannels::update()
{
    uptime_.set(duration<double>(steady_clock::now() - startTime_).count());

    auto systemTime = system_clock::now();
    auto timeOfDay = systemTime - floor<days>(systemTime);

    std::chrono::hh_mm_ss hhmmss{timeOfDay};

    hours_.set(hhmmss.hours().count());
    minutes_.set(hhmmss.minutes().count());
    seconds_.set((hhmmss.seconds() + hhmmss.subseconds()) / 1.0s);

    utc_.set(duration<double>(systemTime.time_since_epoch()).count());
}

} // namespace data
