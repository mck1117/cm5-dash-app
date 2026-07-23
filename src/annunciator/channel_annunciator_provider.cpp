#include "channel_annunciator_provider.h"

#include "data/channel.h"

#include <cmath>
#include <iostream>

namespace annunciator
{

ChannelAnnunciatorProvider::ChannelAnnunciatorProvider(const nlohmann::json& j, const data::ChannelProvider& channels)
{
    const auto& entryJsons = j.value<std::vector<nlohmann::json>>("channels", {});
    entries_.reserve(entryJsons.size());

    for (const auto& entryJson : entryJsons)
    {
        std::string channelName = entryJson.at("channel").get<std::string>();

        const data::Channel* channel = channels.getChannel(channelName);
        if (!channel)
        {
            std::cerr << "annunciator: channel not found: " << channelName << "\n";
            continue;
        }

        Entry entry;
        entry.channel = channel;
        entry.annunciation.text = entryJson.value<std::string>("text", channelName);
        entry.annunciation.level = parseLevel(entryJson.value<std::string>("level", "warn"));
        entry.annunciation.priority = entryJson.value<int>("priority", 0);

        if (entryJson.contains("above"))
        {
            entry.above = entryJson.at("above").get<double>();
        }
        if (entryJson.contains("below"))
        {
            entry.below = entryJson.at("below").get<double>();
        }
        if (entryJson.contains("equals"))
        {
            entry.equals = entryJson.at("equals").get<double>();
        }

        entry.tolerance = entryJson.value<double>("tolerance", 1e-9);
        entry.whenInvalid = entryJson.value<bool>("invalid", false);
        entry.delay = std::chrono::milliseconds(entryJson.value<int>("delayMs", 0));
        entry.hold = std::chrono::milliseconds(entryJson.value<int>("holdMs", 0));
        entry.latch = entryJson.value<bool>("latch", false);

        if (!entry.above && !entry.below && !entry.equals && !entry.whenInvalid)
        {
            std::cerr << "annunciator: entry for " << channelName << " has no condition, ignoring\n";
            continue;
        }

        entries_.push_back(std::move(entry));
    }
}

bool ChannelAnnunciatorProvider::conditionMet(const Entry& entry)
{
    auto val = entry.channel->get();
    if (!val)
    {
        return entry.whenInvalid;
    }

    // A value is present, so an "invalid" only entry cannot be active.
    if (!entry.above && !entry.below && !entry.equals)
    {
        return false;
    }

    if (entry.above && !(val.value() > entry.above.value()))
    {
        return false;
    }
    if (entry.below && !(val.value() < entry.below.value()))
    {
        return false;
    }
    if (entry.equals && !(std::abs(val.value() - entry.equals.value()) <= entry.tolerance))
    {
        return false;
    }

    return true;
}

void ChannelAnnunciatorProvider::poll(std::vector<Annunciation>& out, std::chrono::steady_clock::time_point now)
{
    for (auto& entry : entries_)
    {
        const bool met = conditionMet(entry);

        if (met)
        {
            if (!entry.conditionSince)
            {
                entry.conditionSince = now;
            }
        }
        else
        {
            entry.conditionSince.reset();
        }

        const bool debounced = entry.conditionSince && (now - entry.conditionSince.value()) >= entry.delay;

        if (debounced)
        {
            // Only (re)latch and clear any prior ack on the rising edge, so
            // acknowledging a still-active annunciation doesn't get
            // immediately re-latched on the very next poll.
            if (!entry.wasDebounced)
            {
                entry.latched = entry.latch;
                entry.acked = false;
            }
            entry.holdUntil = now + entry.hold;
        }
        entry.wasDebounced = debounced;

        const bool holding = entry.holdUntil && now < entry.holdUntil.value();
        const bool active = debounced || holding || entry.latched;

        if (!active)
        {
            // Fully cleared - the next trigger is a fresh, unacknowledged occurrence.
            entry.acked = false;
            continue;
        }

        Annunciation annunciation = entry.annunciation;
        annunciation.acknowledged = entry.acked;
        annunciation.onAcknowledge = [&entry]()
        {
            entry.acked = true;
            entry.latched = false;
        };
        out.push_back(std::move(annunciation));
    }
}

} // namespace annunciator
