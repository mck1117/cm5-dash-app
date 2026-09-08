#pragma once

#include "channel_manager.h"

#include <nlohmann/json.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace data
{

// Unwraps a rolling counter channel -- one that counts up over a fixed range and wraps back to
// its start, e.g. a fuel-injected-volume counter that counts 0..2 litres then resets to 0 -- into
// a monotonically increasing total published as a new channel. Every update() diffs the source
// channel's current value against the previous sample; a decrease is assumed to be exactly one
// wrap and corrected by adding the counter's period (max - min), so summing the (normally small)
// deltas never mistakes a wrap for a huge negative reading. Works for any wrapping counter
// regardless of source (CAN, CSV, ...) since it only depends on the Channel interface.
class RolloverAccumulator : public ChannelProviderBase
{
public:
    // source is the raw wrapping counter. period is the span it wraps over (max - min from
    // config) -- only the span matters, not where it starts. resetChannel, if given, zeroes the
    // total on its rising edge (nonzero after being zero/absent), the same convention LapTimer
    // uses for its resetChannel.
    RolloverAccumulator(Channel* source,
                        double period,
                        const std::string& name,
                        const std::string& unit,
                        size_t digits,
                        int timeoutMs,
                        Channel* resetChannel = nullptr);

    void update();

private:
    Channel* const source_;
    const double period_;
    Channel* const resetChannel_;
    bool lastResetActive_{false};

    std::optional<double> lastRaw_;
    double total_{0};

    TimeoutChannel* const totalChannel_;
};

// Builds one RolloverAccumulator per entry in the "accumulators" config section (a single object,
// or an array of them -- same convention as "lap_timer"). An entry whose "source" or
// "resetChannel" name can't be resolved against `channels` is skipped with a stderr warning
// rather than throwing, since accumulators are diagnostic sugar, not load-bearing for the rest of
// the dash.
std::vector<std::unique_ptr<RolloverAccumulator>> makeAccumulators(const nlohmann::json& j,
                                                                    const ChannelProvider& channels);

} // namespace data
