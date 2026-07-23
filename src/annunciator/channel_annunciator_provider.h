#pragma once

#include "annunciator.h"
#include "data/channel_manager.h"

#include <nlohmann/json.hpp>

#include <optional>

namespace annunciator
{

// Annunciation driven by a threshold on a channel value.
//
// Conditions are combined with AND, so an entry with both "above" and "below"
// annunciates while the value is inside that window. An entry with no condition
// at all is never active (other than "invalid", which is checked separately).
//
// Timing:
//   delayMs - the condition must hold continuously this long before annunciating
//   holdMs  - keep annunciating this long after the condition clears
//   latch   - once triggered, stay active until acknowledged via the
//             annunciator's ack channel (see Annunciator::setAckChannel)
class ChannelAnnunciatorProvider : public Provider
{
public:
    struct Entry
    {
        Annunciation annunciation;

        // Non-owning; the ChannelManager outlives the annunciator.
        const data::Channel* channel = nullptr;

        std::optional<double> above;
        std::optional<double> below;
        std::optional<double> equals;
        double tolerance = 1e-9;

        // Annunciate when the channel has no value (stale / never received).
        bool whenInvalid = false;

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
    static bool conditionMet(const Entry& entry);

    std::vector<Entry> entries_;
};

} // namespace annunciator
