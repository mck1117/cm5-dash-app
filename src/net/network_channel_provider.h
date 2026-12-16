#pragma once

#include "data/channel_manager.h"
#include "protocol.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace net
{

struct ProviderOptions
{
    uint16_t port = kDefaultPort;

    // The published channels' own TimeoutChannel timeout. Staleness on the sending side is
    // already carried explicitly in each data frame, so in practice this only fires when the
    // publisher (or the network) goes away entirely.
    int timeoutMs = 500;

    // How long the constructor waits for a first metadata frame before giving up and building
    // nothing. Metadata repeats at metadataRate, so this only has to cover one of those periods
    // plus slack; a publisher that shows up later is picked up by epochChanged().
    int discoveryTimeoutMs = 2000;
};

ProviderOptions parseProviderOptions(const nlohmann::json& config);

// Receives channels broadcast by a ChannelPublisher elsewhere on the network.
//
// The channel list is fixed at construction, from the first complete metadata the publisher
// sends. That is not an accident of implementation: gauges hold raw Channel pointers and the
// logger snapshots the channel list to write its CSV header, so channels appearing later would
// be invisible to both. Instead, a metadata set with a different epoch sets epochChanged(), and
// the main loop rebuilds the whole DashState from the same config -- the same path a config
// hot-reload takes, and the same guarantees.
class NetworkChannelProvider final : public data::ChannelProviderBase
{
public:
    explicit NetworkChannelProvider(const ProviderOptions& options);
    ~NetworkChannelProvider() override;

    // True once a complete metadata set for an epoch other than the one we were built from has
    // arrived: the publisher's channel list changed, and these channels no longer describe it.
    bool epochChanged() const { return epochChanged_.load(std::memory_order_relaxed); }

    uint64_t epoch() const { return builtEpoch_; }

    uint16_t port() const { return options_.port; }

private:
    void receiveLoop();
    void handle(const Frame& frame);
    void onMetadata(const MetadataFrame& frame);
    void onData(const DataFrame& frame);

    const ProviderOptions options_;
    int socket_ = -1;

    mutable std::mutex mutex_;
    std::condition_variable metadataArrived_;

    // Slices of one metadata set, assembled as they arrive. Reset whenever a slice turns up
    // that belongs to a different set.
    struct Assembly
    {
        uint64_t boot = 0;
        uint64_t epoch = 0;
        size_t count = 0;
        size_t filled = 0;
        std::vector<bool> present;
        std::vector<ChannelMeta> channels;
    };
    Assembly assembly_;

    std::vector<ChannelMeta> pendingChannels_;
    uint64_t pendingEpoch_ = 0;
    bool hasPending_ = false;

    bool built_ = false;
    uint64_t builtEpoch_ = 0;
    std::vector<data::TimeoutChannel*> byIndex_; // parallel to the metadata list

    // Reordered datagrams would otherwise write values older than ones already applied.
    uint64_t lastBoot_ = 0;
    uint64_t lastSeq_ = 0;
    bool haveSeq_ = false;

    // The sample time every value from the current publish cycle (one seq, however many
    // datagrams it was split into) is set with: one cycle is one measurement.
    data::Clock::time_point seqSampleTime_{};

    std::atomic<bool> epochChanged_{false};
    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace net
