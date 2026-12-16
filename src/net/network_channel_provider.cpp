#include "network_channel_provider.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <format>
#include <iostream>
#include <stdexcept>

namespace net
{

namespace
{

// Big enough for a reassembled, fragmented datagram, in case a publisher is configured with a
// maxPayload larger than the path MTU.
constexpr size_t kReceiveBuffer = 65536;

// How long recvfrom() blocks before returning so the loop can notice running_ went false.
constexpr int kReceiveTimeoutMs = 200;

} // namespace

ProviderOptions parseProviderOptions(const nlohmann::json& config)
{
    ProviderOptions options;

    options.port = config.value<uint16_t>("port", kDefaultPort);
    options.timeoutMs = config.value("timeoutMs", 500);
    options.discoveryTimeoutMs = config.value("discoveryTimeoutMs", 2000);

    return options;
}

NetworkChannelProvider::NetworkChannelProvider(const ProviderOptions& options)
    : options_(options)
{
    socket_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (socket_ < 0)
    {
        throw std::runtime_error("net: socket: " + std::string(std::strerror(errno)));
    }

    auto fail = [this](const std::string& what)
    {
        const std::string error = std::strerror(errno);
        close(socket_);
        socket_ = -1;
        throw std::runtime_error("net: " + what + ": " + error);
    };

    // So a second receiver -- another tool, or a test -- can sit on the same port.
    const int enable = 1;
    if (setsockopt(socket_, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable)) != 0)
    {
        fail("SO_REUSEADDR");
    }

    timeval timeout{};
    timeout.tv_usec = kReceiveTimeoutMs * 1000;
    if (setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0)
    {
        fail("SO_RCVTIMEO");
    }

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(options_.port);

    if (bind(socket_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0)
    {
        fail(std::format("bind to port {}", options_.port));
    }

    running_ = true;
    thread_ = std::thread(&NetworkChannelProvider::receiveLoop, this);

    // Block for the publisher's channel list. Everything downstream -- gauge pointers, the log
    // header -- is built from what we settle on here, so there is no useful way to defer it.
    {
        std::unique_lock lock(mutex_);
        metadataArrived_.wait_for(
            lock, std::chrono::milliseconds(options_.discoveryTimeoutMs), [this] { return hasPending_; });

        if (hasPending_)
        {
            for (const ChannelMeta& meta : pendingChannels_)
            {
                auto channel =
                    std::make_unique<data::TimeoutChannel>(meta.name, meta.unit, options_.timeoutMs, meta.digits);
                byIndex_.push_back(channel.get());
                channels_.push_back(std::move(channel));
            }

            built_ = true;
            builtEpoch_ = pendingEpoch_;
            hasPending_ = false;
            pendingChannels_.clear();

            std::cerr << std::format(
                "net: receiving {} channels (epoch {:016x}) on port {}\n", byIndex_.size(), builtEpoch_, options_.port);
        }
        else
        {
            std::cerr << std::format("net: no publisher seen on port {} within {} ms; waiting\n",
                                     options_.port,
                                     options_.discoveryTimeoutMs);
        }

        // Anything that arrived during discovery has been consumed, so start clean: only a
        // genuinely different channel list from here on should force a rebuild.
        epochChanged_.store(false, std::memory_order_relaxed);
    }
}

NetworkChannelProvider::~NetworkChannelProvider()
{
    running_ = false;

    if (thread_.joinable())
    {
        thread_.join();
    }

    if (socket_ >= 0)
    {
        close(socket_);
    }
}

void NetworkChannelProvider::receiveLoop()
{
    std::vector<uint8_t> buffer(kReceiveBuffer);

    while (running_)
    {
        const ssize_t received = recv(socket_, buffer.data(), buffer.size(), 0);

        if (received < 0)
        {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            {
                continue; // the SO_RCVTIMEO tick, so running_ gets re-checked
            }

            std::cerr << std::format("net: recv: {}\n", std::strerror(errno));
            continue;
        }

        if (const auto frame = decode(buffer.data(), static_cast<size_t>(received)))
        {
            handle(*frame);
        }
    }
}

void NetworkChannelProvider::handle(const Frame& frame)
{
    if (const auto* metadata = std::get_if<MetadataFrame>(&frame))
    {
        onMetadata(*metadata);
    }
    else if (const auto* data = std::get_if<DataFrame>(&frame))
    {
        onData(*data);
    }
}

void NetworkChannelProvider::onMetadata(const MetadataFrame& frame)
{
    std::lock_guard lock(mutex_);

    // The steady-state case: the publisher restating a channel list we are already built from,
    // twice a second, forever.
    if (built_ && frame.epoch == builtEpoch_)
    {
        return;
    }

    if (assembly_.boot != frame.boot || assembly_.epoch != frame.epoch || assembly_.count != frame.count)
    {
        assembly_ = Assembly{frame.boot,
                             frame.epoch,
                             frame.count,
                             0,
                             std::vector<bool>(frame.count, false),
                             std::vector<ChannelMeta>(frame.count)};
    }

    for (size_t i = 0; i < frame.channels.size(); ++i)
    {
        const size_t slot = frame.index + i;
        if (slot >= assembly_.count)
        {
            return; // decode() checks this, so only a truncated set could get here
        }

        if (!assembly_.present[slot])
        {
            assembly_.present[slot] = true;
            ++assembly_.filled;
        }
        assembly_.channels[slot] = frame.channels[i];
    }

    if (assembly_.filled != assembly_.count)
    {
        return;
    }

    // An epoch is a hash of the channel list, so recomputing it here is a free check that the
    // slices we stitched together are the ones the publisher hashed.
    if (epochOf(assembly_.channels) != assembly_.epoch)
    {
        std::cerr << "net: metadata epoch mismatch; discarding\n";
        assembly_ = Assembly{};
        return;
    }

    pendingChannels_ = assembly_.channels;
    pendingEpoch_ = assembly_.epoch;
    hasPending_ = true;
    assembly_ = Assembly{};

    epochChanged_.store(true, std::memory_order_relaxed);
    metadataArrived_.notify_all();
}

void NetworkChannelProvider::onData(const DataFrame& frame)
{
    std::lock_guard lock(mutex_);

    if (!built_ || frame.epoch != builtEpoch_)
    {
        return;
    }

    if (frame.boot != lastBoot_)
    {
        // The publisher restarted: its sequence numbers start over, so ours have to as well.
        lastBoot_ = frame.boot;
        haveSeq_ = false;
    }

    if (haveSeq_ && frame.seq < lastSeq_)
    {
        return; // reordered in flight, and we already have newer values than these
    }

    // A publish cycle is one measurement, and may arrive as several slices sharing its seq: every
    // value from it gets the sample time of its first slice, so channels from different slices
    // still read consistently (data::readConsistent()).
    const auto now = data::now();
    if (!haveSeq_ || frame.seq != lastSeq_)
    {
        seqSampleTime_ = now;
    }

    lastSeq_ = frame.seq;
    haveSeq_ = true;

    for (size_t i = 0; i < frame.values.size(); ++i)
    {
        const size_t slot = frame.index + i;
        if (slot >= byIndex_.size())
        {
            return;
        }

        if (frame.values[i])
        {
            byIndex_[slot]->set(*frame.values[i], seqSampleTime_, now);
        }
        else
        {
            // The publisher had no reading for this channel. Clearing rather than letting it
            // time out locally makes the receiver's view of staleness match the sender's within
            // one frame, which matters for anything reading get() as a liveness test.
            byIndex_[slot]->clear();
        }
    }
}

} // namespace net
