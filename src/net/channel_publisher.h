#pragma once

#include "protocol.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace data
{
class Channel;
struct ChannelProvider;
} // namespace data

namespace net
{

struct PublisherOptions
{
    uint16_t port = kDefaultPort;
    double rateHz = 30.0;
    double metadataRateHz = 2.0;
    size_t maxPayload = kDefaultMaxPayload;

    // Empty selects the only broadcast-capable interface, and fails if there is more than one.
    std::string interfaceName;

    // Empty sends to the selected interface's broadcast address, which is the whole point of
    // resolving the interface rather than using 255.255.255.255: the datagram then leaves the
    // interface we chose, without needing SO_BINDTODEVICE and the privileges that wants. A
    // literal IPv4 address here sends there instead -- unicast, and how the tests reach
    // loopback. Not exposed in config.json.
    std::string destinationOverride;
};

PublisherOptions parsePublisherOptions(const nlohmann::json& config);

// Broadcasts every channel of `provider` as UDP datagrams: a data frame at rateHz, and the
// metadata describing the channel list at metadataRateHz. The channel list is snapshotted at
// construction, so the epoch it announces is fixed for this publisher's lifetime; a config
// reload builds a new one.
//
// The publisher's thread reads `provider`'s channels until it is joined, so the provider must
// outlive the publisher -- the same rule Logger and RaceCaptureUploader follow, and why
// DashState declares this after the ChannelManager it reads.
//
// Sends unconditionally, whether or not anyone is listening -- there is no connection to
// establish, drop, or retry, and no way for a stalled receiver to apply back-pressure and drag
// the dash down with it.
class ChannelPublisher
{
public:
    ChannelPublisher(const data::ChannelProvider& provider, const PublisherOptions& options);
    ~ChannelPublisher();

    ChannelPublisher(const ChannelPublisher&) = delete;
    ChannelPublisher& operator=(const ChannelPublisher&) = delete;
    ChannelPublisher(ChannelPublisher&&) = delete;
    ChannelPublisher& operator=(ChannelPublisher&&) = delete;

    uint64_t epoch() const { return epoch_; }

    uint64_t boot() const { return boot_; }

    const std::string& interfaceName() const { return interfaceName_; }

    const std::string& destination() const { return destination_; }

private:
    void loop();
    void send(const Payload& payload);

    const std::vector<data::Channel*> channels_;
    const PublisherOptions options_;
    const uint64_t boot_;
    const std::vector<ChannelMeta> metadata_;
    const uint64_t epoch_;

    std::string interfaceName_;
    std::string destination_;
    int socket_ = -1;

    // Metadata never changes over a publisher's life, so it is encoded once.
    std::vector<Payload> metadataFrames_;

    const std::chrono::steady_clock::time_point start_{std::chrono::steady_clock::now()};
    std::chrono::steady_clock::time_point lastError_{};

    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace net
