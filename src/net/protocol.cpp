#include "protocol.h"

#include "data/channel.h"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace net
{

namespace
{

// Metadata goes out a couple of times a second, so its keys are spelled out -- a dump of one
// frame should be readable without this file open next to it. Data frames go out every tick, so
// theirs are short.
constexpr const char* kVersion = "v";
constexpr const char* kType = "t";
constexpr const char* kBoot = "b";
constexpr const char* kEpoch = "e";
constexpr const char* kIndex = "i";
constexpr const char* kValues = "val";

constexpr const char* kTypeMetadata = "m";
constexpr const char* kTypeData = "d";

// Every frame carries these five keys plus its own two or three; 96 bytes is a comfortable
// over-estimate of that fixed cost, used only to pick a starting slice size.
constexpr size_t kHeaderReserve = 96;

// A datagram claiming more channels than this is garbage or hostile, not a dash: refuse it
// before its count is used to size an allocation. Well past any plausible channel list.
constexpr uint64_t kMaxChannels = 65536;

// Rough encoded size of one entry beyond its strings, and of one MessagePack float64.
constexpr size_t kMetaEntryOverhead = 32;
constexpr size_t kValueSize = 9;

// Splits `total` items into datagrams no larger than maxPayload. `build(begin, count)` returns
// the json for one slice; the encoded size is measured rather than predicted, and the slice
// shrunk until it fits, because a channel name can be any length at all.
template <typename Build>
std::vector<Payload> sliceEncode(size_t total, size_t maxPayload, size_t initialChunk, Build build)
{
    std::vector<Payload> out;

    if (total == 0)
    {
        out.push_back(nlohmann::json::to_msgpack(build(size_t{0}, size_t{0})));
        return out;
    }

    size_t begin = 0;
    while (begin < total)
    {
        size_t count = std::min(std::max(initialChunk, size_t{1}), total - begin);
        Payload payload;

        while (true)
        {
            payload = nlohmann::json::to_msgpack(build(begin, count));
            if (payload.size() <= maxPayload || count == 1)
            {
                break;
            }

            // Scale down by how far over we are, but always drop at least one item so this
            // terminates even when the estimate doesn't converge.
            const size_t scaled = count * maxPayload / payload.size();
            count = std::max(size_t{1}, std::min(count - 1, scaled));
        }

        out.push_back(std::move(payload));
        begin += count;
    }

    return out;
}

nlohmann::json frameHeader(const char* type, uint64_t boot, uint64_t epoch)
{
    nlohmann::json j;
    j[kVersion] = kProtocolVersion;
    j[kType] = type;
    j[kBoot] = boot;
    j[kEpoch] = epoch;
    return j;
}

bool readUnsigned(const nlohmann::json& j, const char* key, uint64_t& out)
{
    if (!j.contains(key) || !j.at(key).is_number_unsigned())
    {
        return false;
    }
    out = j.at(key).get<uint64_t>();
    return true;
}

} // namespace

std::vector<ChannelMeta> describe(const std::vector<data::Channel*>& channels)
{
    std::vector<ChannelMeta> result;
    result.reserve(channels.size());

    for (const data::Channel* channel : channels)
    {
        result.push_back(ChannelMeta{channel->name(), channel->units(), channel->digits()});
    }

    return result;
}

uint64_t epochOf(const std::vector<ChannelMeta>& channels)
{
    constexpr uint64_t kOffsetBasis = 14695981039346656037ULL;
    constexpr uint64_t kPrime = 1099511628211ULL;

    uint64_t hash = kOffsetBasis;

    auto mix = [&hash](uint8_t byte)
    {
        hash ^= byte;
        hash *= kPrime;
    };

    auto mixString = [&mix](const std::string& s)
    {
        for (char c : s)
        {
            mix(static_cast<uint8_t>(c));
        }
        mix(0); // separator, so {"ab",""} and {"a","b"} don't collide
    };

    for (const ChannelMeta& channel : channels)
    {
        mixString(channel.name);
        mixString(channel.unit);
        mix(static_cast<uint8_t>(channel.digits & 0xFF));
    }

    return hash;
}

std::vector<Payload>
encodeMetadata(const std::vector<ChannelMeta>& channels, uint64_t boot, uint64_t epoch, size_t maxPayload)
{
    const size_t budget = maxPayload > kHeaderReserve ? maxPayload - kHeaderReserve : 1;

    return sliceEncode(channels.size(),
                       maxPayload,
                       budget / kMetaEntryOverhead,
                       [&](size_t begin, size_t count)
                       {
                           nlohmann::json j = frameHeader(kTypeMetadata, boot, epoch);
                           j["count"] = channels.size();
                           j[kIndex] = begin;

                           nlohmann::json entries = nlohmann::json::array();
                           for (size_t i = begin; i < begin + count; ++i)
                           {
                               nlohmann::json entry;
                               entry["name"] = channels[i].name;
                               entry["unit"] = channels[i].unit;
                               entry["digits"] = channels[i].digits;
                               entries.push_back(std::move(entry));
                           }
                           j["channels"] = std::move(entries);

                           return j;
                       });
}

std::vector<Payload> encodeData(const std::vector<std::optional<double>>& values,
                                uint64_t boot,
                                uint64_t epoch,
                                uint64_t seq,
                                uint64_t micros,
                                size_t maxPayload)
{
    const size_t budget = maxPayload > kHeaderReserve ? maxPayload - kHeaderReserve : 1;

    return sliceEncode(values.size(),
                       maxPayload,
                       budget / kValueSize,
                       [&](size_t begin, size_t count)
                       {
                           nlohmann::json j = frameHeader(kTypeData, boot, epoch);
                           j["s"] = seq;
                           j["us"] = micros;
                           j[kIndex] = begin;

                           nlohmann::json array = nlohmann::json::array();
                           for (size_t i = begin; i < begin + count; ++i)
                           {
                               if (values[i])
                               {
                                   array.push_back(*values[i]);
                               }
                               else
                               {
                                   array.push_back(nullptr);
                               }
                           }
                           j[kValues] = std::move(array);

                           return j;
                       });
}

std::optional<Frame> decode(const uint8_t* data, size_t length)
{
    const nlohmann::json j = nlohmann::json::from_msgpack(data, data + length, true, false);

    if (j.is_discarded() || !j.is_object())
    {
        return std::nullopt;
    }

    uint64_t version = 0;
    if (!readUnsigned(j, kVersion, version) || version != kProtocolVersion)
    {
        return std::nullopt;
    }

    if (!j.contains(kType) || !j.at(kType).is_string())
    {
        return std::nullopt;
    }

    uint64_t boot = 0;
    uint64_t epoch = 0;
    uint64_t index = 0;
    if (!readUnsigned(j, kBoot, boot) || !readUnsigned(j, kEpoch, epoch) || !readUnsigned(j, kIndex, index))
    {
        return std::nullopt;
    }

    const std::string type = j.at(kType).get<std::string>();

    if (type == kTypeMetadata)
    {
        uint64_t count = 0;
        if (!readUnsigned(j, "count", count) || count > kMaxChannels || !j.contains("channels") ||
            !j.at("channels").is_array())
        {
            return std::nullopt;
        }

        MetadataFrame frame;
        frame.boot = boot;
        frame.epoch = epoch;
        frame.count = static_cast<size_t>(count);
        frame.index = static_cast<size_t>(index);

        for (const auto& entry : j.at("channels"))
        {
            if (!entry.is_object() || !entry.contains("name") || !entry.at("name").is_string())
            {
                return std::nullopt;
            }

            frame.channels.push_back(ChannelMeta{entry.at("name").get<std::string>(),
                                                 entry.value<std::string>("unit", ""),
                                                 entry.value<size_t>("digits", 0)});
        }

        if (frame.index + frame.channels.size() > frame.count)
        {
            return std::nullopt;
        }

        return Frame{std::move(frame)};
    }

    if (type == kTypeData)
    {
        uint64_t seq = 0;
        uint64_t micros = 0;
        if (!readUnsigned(j, "s", seq) || !readUnsigned(j, "us", micros) || !j.contains(kValues) ||
            !j.at(kValues).is_array())
        {
            return std::nullopt;
        }

        DataFrame frame;
        frame.boot = boot;
        frame.epoch = epoch;
        frame.seq = seq;
        frame.micros = micros;
        frame.index = static_cast<size_t>(index);

        for (const auto& value : j.at(kValues))
        {
            if (value.is_number())
            {
                frame.values.push_back(value.get<double>());
            }
            else
            {
                // Null is the expected spelling of "no reading"; anything else is a frame we
                // don't understand, and dropping just that value is friendlier than dropping
                // the datagram.
                frame.values.push_back(std::nullopt);
            }
        }

        return Frame{std::move(frame)};
    }

    return std::nullopt;
}

} // namespace net
