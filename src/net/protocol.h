#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace data
{
class Channel;
}

namespace net
{

// Wire protocol for broadcasting channels between dash instances. Two frame types share one
// UDP port: metadata (who the channels are) and data (what they currently read). Every frame is
// a self-contained MessagePack map -- one datagram, one frame, no stream state -- so a receiver
// can join at any moment and a lost datagram costs one sample rather than desynchronising
// anything.
//
// Channels are identified positionally in data frames: values[i] is the channel at index i of
// the metadata list. The `epoch` binds the two -- it's a hash of the whole channel list, so a
// receiver can tell at a glance whether a data frame's indices mean what its metadata said they
// meant, and reject the frame outright if not. See docs/network_channels.md.

inline constexpr uint8_t kProtocolVersion = 1;
inline constexpr uint16_t kDefaultPort = 7373;

// Conservative payload cap: 1500 MTU less IPv4 and UDP headers, less a little slack for anything
// that adds encapsulation between the two boxes. Frames larger than this get split rather than
// left to IP fragmentation, where losing one fragment discards the entire datagram.
inline constexpr size_t kDefaultMaxPayload = 1400;

struct ChannelMeta
{
    std::string name;
    std::string unit;
    size_t digits = 0;

    bool operator==(const ChannelMeta&) const = default;
};

// A slice of the channel list. `count` is the total across all slices, `index` where this one
// starts; a receiver has the full picture once it has seen every index in [0, count).
struct MetadataFrame
{
    uint64_t boot = 0;
    uint64_t epoch = 0;
    size_t count = 0;
    size_t index = 0;
    std::vector<ChannelMeta> channels;
};

// A slice of one sample of every channel. A nullopt value is a channel the sender currently has
// no reading for (timed out, never seen), transmitted explicitly so the receiver can mirror the
// sender's staleness immediately instead of waiting out its own timeout.
struct DataFrame
{
    uint64_t boot = 0;
    uint64_t epoch = 0;
    uint64_t seq = 0;
    uint64_t micros = 0; // since the publisher started; for age and drop diagnostics only
    size_t index = 0;
    std::vector<std::optional<double>> values;
};

using Frame = std::variant<MetadataFrame, DataFrame>;
using Payload = std::vector<uint8_t>;

std::vector<ChannelMeta> describe(const std::vector<data::Channel*>& channels);

// FNV-1a over every channel's name, unit and digits, in order. Two publishers with identical
// channel lists produce identical epochs, and any add/remove/rename/reorder produces a different
// one -- which is the whole point, since it's what tells a receiver its indices went stale.
uint64_t epochOf(const std::vector<ChannelMeta>& channels);

// Both return one payload per datagram, split so none exceeds maxPayload. An empty channel list
// still yields a single frame, so a publisher with nothing to say is distinguishable from one
// that isn't there.
std::vector<Payload> encodeMetadata(const std::vector<ChannelMeta>& channels,
                                    uint64_t boot,
                                    uint64_t epoch,
                                    size_t maxPayload = kDefaultMaxPayload);

std::vector<Payload> encodeData(const std::vector<std::optional<double>>& values,
                                uint64_t boot,
                                uint64_t epoch,
                                uint64_t seq,
                                uint64_t micros,
                                size_t maxPayload = kDefaultMaxPayload);

// nullopt for anything that isn't a well-formed frame of a version we understand. Never throws:
// this parses whatever arrives on a broadcast port, which is not necessarily ours.
std::optional<Frame> decode(const uint8_t* data, size_t length);

} // namespace net
