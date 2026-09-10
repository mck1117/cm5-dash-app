#pragma once

#include "interfaces.h"
#include "protocol.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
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

    // Empty selects the only broadcast-capable interface, and fails if there is more than one --
    // an ambiguity nothing later can resolve. A name, by contrast, is never required to exist
    // yet: the publisher waits for it. See the class comment.
    std::string interfaceName;

    // Empty sends to the selected interface's broadcast address, which is the whole point of
    // resolving the interface rather than using 255.255.255.255: the datagram then leaves the
    // interface we chose, without needing SO_BINDTODEVICE and the privileges that wants. A
    // literal IPv4 address here sends there instead -- unicast, and how the tests reach
    // loopback. Not exposed in config.json.
    std::string destinationOverride;

    // How often the interface list is re-examined while running: often enough that a cable
    // plugged in mid-session starts working while the driver is still looking at the dash,
    // rarely enough that getifaddrs() isn't in the 30 Hz path. Not exposed in config.json;
    // tests shorten it so they don't have to wait out the real one.
    std::chrono::milliseconds resolveInterval{2000};

    // Where the interface list comes from. Empty means the real one, net::broadcastInterfaces().
    // Tests substitute their own to drive an interface appearing, changing address and going
    // away, none of which is reachable from a test otherwise. Not exposed in config.json.
    std::function<std::vector<BroadcastInterface>()> interfaceLookup;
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
//
// A *named* interface need not exist at construction. systemd will happily start the dash before
// the network is up, and a publisher that threw then would take the whole config down with it --
// no gauges, no logging, over a cable that comes up a second later. So a named interface is
// resolved on the publish thread instead, retried until it appears, and re-resolved as it comes
// and goes or changes address; the constructor succeeds either way. Only auto-selection (no name)
// still fails at construction, because "which of these two interfaces did you mean" is a question
// waiting cannot answer -- and once it has answered it, the chosen name is pinned and treated
// exactly like a configured one.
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

    // Empty until the interface has been found and the socket connected. Both are written by the
    // publish thread, so they are returned by value under the lock.
    std::string destination() const;
    bool connected() const;

private:
    void loop();
    void send(const Payload& payload);

    // Finds the configured interface in the current interface list, or nullopt if it isn't there.
    std::optional<BroadcastInterface> findInterface() const;

    // Brings the socket up against wherever the interface currently broadcasts, re-resolving at
    // most every kResolveInterval and reconnecting only when the address actually changed. False
    // means there is nowhere to send this tick.
    bool ensureConnected();

    bool tryConnect(const std::string& broadcastAddress, std::string& error);
    void disconnect();

    const std::vector<data::Channel*> channels_;
    const PublisherOptions options_;
    const uint64_t boot_;
    const std::vector<ChannelMeta> metadata_;
    const uint64_t epoch_;

    // Set once in the constructor, before the thread starts: the configured name, or the one
    // auto-selection settled on.
    std::string interfaceName_;

    mutable std::mutex stateMutex_;
    std::string destination_; // guarded by stateMutex_ for writes and outside reads
    int socket_ = -1;

    // Publish-thread only.
    std::chrono::steady_clock::time_point nextResolve_{};
    bool announcedWaiting_ = false;

    // Metadata never changes over a publisher's life, so it is encoded once.
    std::vector<Payload> metadataFrames_;

    const std::chrono::steady_clock::time_point start_{std::chrono::steady_clock::now()};
    std::chrono::steady_clock::time_point lastError_{};

    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace net
