#pragma once

#include "annunciator.h"
#include "data/channel_manager.h"

#include <nlohmann/json.hpp>

#include <optional>

namespace annunciator
{

// Annunciation driven by a threshold on a channel value.
//
// Comparison fields (above/below/equals/invalid) on a single Condition are
// combined with AND, so a condition with both "above" and "below" is met while
// the value is inside that window.
//
// An entry has a "primary" condition plus an optional list of "guard"
// conditions from the "and" config array, each on its own channel. The entry
// annunciates only while the primary condition and every guard are met
// simultaneously. This lets one channel gate another - e.g. only warn about low
// oil pressure while RPM is above 500.
//
// Timing (applied to the combined result):
//   delayMs - the condition must hold continuously this long before annunciating
//   holdMs  - keep annunciating this long after the condition clears
//   latch   - once triggered, stay active until acknowledged via the
//             annunciator's ack channel (see Annunciator::setAckChannel)
class ChannelAnnunciatorProvider : public Provider
{
public:
    // A single channel comparison. All set comparisons must hold (AND).
    struct Condition
    {
        // Non-owning; the ChannelManager outlives the annunciator.
        const data::Channel* channel = nullptr;

        std::optional<double> above;
        std::optional<double> below;
        std::optional<double> equals;
        double tolerance = 1e-9;

        // Met when the channel has no value (stale / never received).
        bool whenInvalid = false;
    };

    struct Entry
    {
        Annunciation annunciation;

        // The main condition; its channel name is the text default.
        Condition primary;

        // Extra conditions (from the "and" array) that must all also be met.
        std::vector<Condition> guards;

        std::chrono::milliseconds delay{0};
        std::chrono::milliseconds hold{0};
        bool latch = false;

        // Runtime state
        bool latched = false;
        bool wasDebounced = false;
        bool acked = false;
        std::optional<std::chrono::steady_clock::time_point> conditionSince;
        std::optional<std::chrono::steady_clock::time_point> holdUntil;
    };

    // Builds entries from the "channels" array of the annunciator config.
    // Entries referring to unknown channels are dropped with a message.
    ChannelAnnunciatorProvider(const nlohmann::json& j, const data::ChannelProvider& channels);

    void poll(std::vector<Annunciation>& out, std::chrono::steady_clock::time_point now) override;

    size_t size() const { return entries_.size(); }

private:
    static bool conditionMet(const Condition& condition);
    static bool entryMet(const Entry& entry);

    std::vector<Entry> entries_;
};

} // namespace annunciator
