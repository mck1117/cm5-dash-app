#include "channel_annunciator_provider.h"

#include "data/channel.h"

#include <cmath>
#include <iostream>

namespace annunciator
{

namespace
{

// Parses a single channel comparison. Sets ok=false (with a message) on an
// unknown channel or a condition with no comparison at all, so the caller can
// drop the owning entry.
ChannelAnnunciatorProvider::Condition parseCondition(const nlohmann::json& j, const data::ChannelProvider& channels,
                                                     bool& ok)
{
    ChannelAnnunciatorProvider::Condition condition;

    std::string channelName = j.at("channel").get<std::string>();
    condition.channel = channels.getChannel(channelName);
    if (!condition.channel)
    {
        std::cerr << "annunciator: channel not found: " << channelName << "\n";
        ok = false;
        return condition;
    }

    if (j.contains("above"))
    {
        condition.above = j.at("above").get<double>();
    }
    if (j.contains("below"))
    {
        condition.below = j.at("below").get<double>();
    }
    if (j.contains("equals"))
    {
        condition.equals = j.at("equals").get<double>();
    }

    condition.tolerance = j.value<double>("tolerance", 1e-9);
    condition.whenInvalid = j.value<bool>("invalid", false);

    if (!condition.above && !condition.below && !condition.equals && !condition.whenInvalid)
    {
        std::cerr << "annunciator: condition for " << channelName << " has no comparison, ignoring\n";
        ok = false;
    }

    return condition;
}

} // namespace

ChannelAnnunciatorProvider::ChannelAnnunciatorProvider(const nlohmann::json& j, const data::ChannelProvider& channels)
{
    const auto& entryJsons = j.value<std::vector<nlohmann::json>>("channels", {});
    entries_.reserve(entryJsons.size());

    for (const auto& entryJson : entryJsons)
    {
        std::string channelName = entryJson.at("channel").get<std::string>();

        Entry entry;
        entry.annunciation.text = entryJson.value<std::string>("text", channelName);
        entry.annunciation.level = parseLevel(entryJson.value<std::string>("level", "warn"));
        entry.annunciation.priority = entryJson.value<int>("priority", 0);
        entry.delay = std::chrono::milliseconds(entryJson.value<int>("delayMs", 0));
        entry.hold = std::chrono::milliseconds(entryJson.value<int>("holdMs", 0));
        entry.latch = entryJson.value<bool>("latch", false);

        bool ok = true;
        entry.primary = parseCondition(entryJson, channels, ok);

        for (const auto& guardJson : entryJson.value<std::vector<nlohmann::json>>("and", {}))
        {
            entry.guards.push_back(parseCondition(guardJson, channels, ok));
        }

        if (!ok)
        {
            std::cerr << "annunciator: entry for " << channelName << " is invalid, ignoring\n";
            continue;
        }

        entries_.push_back(std::move(entry));
    }
}

bool ChannelAnnunciatorProvider::conditionMet(const Condition& condition)
{
    auto val = condition.channel->get();
    if (!val)
    {
        return condition.whenInvalid;
    }

    // A value is present, so an "invalid" only condition cannot be met.
    if (!condition.above && !condition.below && !condition.equals)
    {
        return false;
    }

    if (condition.above && !(val.value() > condition.above.value()))
    {
        return false;
    }
    if (condition.below && !(val.value() < condition.below.value()))
    {
        return false;
    }
    if (condition.equals && !(std::abs(val.value() - condition.equals.value()) <= condition.tolerance))
    {
        return false;
    }

    return true;
}

bool ChannelAnnunciatorProvider::entryMet(const Entry& entry)
{
    if (!conditionMet(entry.primary))
    {
        return false;
    }

    for (const auto& guard : entry.guards)
    {
        if (!conditionMet(guard))
        {
            return false;
        }
    }

    return true;
}

void ChannelAnnunciatorProvider::poll(std::vector<Annunciation>& out, std::chrono::steady_clock::time_point now)
{
    for (auto& entry : entries_)
    {
        const bool met = entryMet(entry);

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
