#include "rollover_accumulator.h"

#include <iostream>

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

} // namespace

namespace data
{

RolloverAccumulator::RolloverAccumulator(Channel* source,
                                         double period,
                                         const std::string& name,
                                         const std::string& unit,
                                         size_t digits,
                                         int timeoutMs,
                                         Channel* resetChannel)
    : source_(source)
    , period_(period)
    , resetChannel_(resetChannel)
    , totalChannel_(makeChannel(channels_, name, unit, timeoutMs, digits))
{
}

void RolloverAccumulator::update()
{
    if (resetChannel_)
    {
        auto resetVal = resetChannel_->get();
        bool resetActive = resetVal && *resetVal != 0.0;
        if (resetActive && !lastResetActive_)
        {
            total_ = 0;
            lastRaw_.reset();
            hasTotal_ = true; // 0 is a meaningful, publishable total from this point on
        }
        lastResetActive_ = resetActive;
    }

    auto raw = source_->get();
    if (!raw)
    {
        // Source is stale (engine off, CAN dropout, ...). We don't know what the counter did
        // while we couldn't see it -- on a real ECU a power cycle often resets it to zero, which
        // would otherwise look exactly like a wrap -- so drop the baseline and rebaseline on
        // whatever the first post-gap sample turns out to be, rather than risking a bogus
        // near-full-period jump. The total itself isn't stale just because the source is, so
        // keep republishing it every tick, gap or not.
        lastRaw_.reset();
        if (hasTotal_)
        {
            totalChannel_->set(total_);
        }
        return;
    }

    if (lastRaw_)
    {
        double delta = *raw - *lastRaw_;
        if (delta < 0)
        {
            // The counter dropped, which only happens by wrapping past its max back to its min.
            delta += period_;
        }

        // A delta that's still negative after the wrap correction is noise (the source jumped
        // backward by more than a full period), not a real wrap -- ignore it rather than letting
        // the total go backward.
        if (delta > 0)
        {
            total_ += delta;
        }
    }

    lastRaw_ = raw;
    hasTotal_ = true;
    totalChannel_->set(total_);
}

namespace
{

std::unique_ptr<RolloverAccumulator> makeAccumulator(const nlohmann::json& j, const ChannelProvider& channels)
{
    std::string name = j.at("name").get<std::string>();

    Channel* source = channels.getChannel(j.at("source").get<std::string>());
    if (!source)
    {
        std::cerr << name << ": couldn't find accumulator source channel: " << j.at("source") << std::endl;
        return nullptr;
    }

    double min = j.value("min", 0.0);
    double max = j.at("max").get<double>();

    std::string unit = j.value("unit", source->units());
    size_t digits = j.value("digits", source->digits());
    int timeoutMs = j.value("timeoutMs", 500);

    Channel* resetChannel = nullptr;
    if (j.contains("resetChannel"))
    {
        resetChannel = channels.getChannel(j.at("resetChannel").get<std::string>());
        if (!resetChannel)
        {
            std::cerr << name << ": couldn't find accumulator reset channel: " << j.at("resetChannel")
                      << std::endl;
        }
    }

    return std::make_unique<RolloverAccumulator>(source, max - min, name, unit, digits, timeoutMs, resetChannel);
}

} // anonymous namespace

std::vector<std::unique_ptr<RolloverAccumulator>> makeAccumulators(const nlohmann::json& j,
                                                                    const ChannelProvider& channels)
{
    std::vector<std::unique_ptr<RolloverAccumulator>> result;

    // A single object is the one-accumulator case, same convention as "lap_timer".
    const nlohmann::json entries = j.is_array() ? j : nlohmann::json::array({j});

    for (const auto& entry : entries)
    {
        if (auto acc = makeAccumulator(entry, channels))
        {
            result.push_back(std::move(acc));
        }
    }

    return result;
}

} // namespace data
