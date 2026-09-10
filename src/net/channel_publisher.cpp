#include "channel_publisher.h"

#include "data/channel.h"
#include "data/channel_manager.h"
#include "interfaces.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <format>
#include <iostream>
#include <random>
#include <stdexcept>

namespace net
{

namespace
{

uint64_t randomBootId()
{
    std::random_device device;
    std::uniform_int_distribution<uint64_t> distribution;
    std::mt19937_64 generator(device());
    return distribution(generator);
}

// A tick count rather than a second clock: metadata rides along with the data tick it lands on,
// so the two never drift apart and there is only one timer to keep.
uint64_t metadataInterval(double rateHz, double metadataRateHz)
{
    if (metadataRateHz <= 0.0 || metadataRateHz >= rateHz)
    {
        return 1;
    }

    return static_cast<uint64_t>(std::max(1.0, std::round(rateHz / metadataRateHz)));
}

} // namespace

PublisherOptions parsePublisherOptions(const nlohmann::json& config)
{
    PublisherOptions options;

    options.port = config.value<uint16_t>("port", kDefaultPort);
    options.rateHz = config.value("rate", 30.0);
    options.metadataRateHz = config.value("metadataRate", 2.0);
    options.maxPayload = config.value("maxPayload", kDefaultMaxPayload);
    options.interfaceName = config.value<std::string>("interface", "");

    return options;
}

ChannelPublisher::ChannelPublisher(const data::ChannelProvider& provider, const PublisherOptions& options)
    : channels_(provider.getChannels())
    , options_(options)
    , boot_(randomBootId())
    , metadata_(describe(channels_))
    , epoch_(epochOf(metadata_))
{
    if (options_.rateHz <= 0.0)
    {
        throw std::runtime_error("broadcast: \"rate\" must be greater than zero");
    }

    metadataFrames_ = encodeMetadata(metadata_, boot_, epoch_, options_.maxPayload);

    std::string error;

    if (!options_.destinationOverride.empty())
    {
        // A fixed address, so there is nothing to wait for and nothing to re-resolve.
        interfaceName_ = options_.interfaceName;
        if (!tryConnect(options_.destinationOverride, error))
        {
            throw std::runtime_error(error);
        }
    }
    else if (options_.interfaceName.empty())
    {
        // Auto-selection has to happen now, while there is still a config load to fail: it is
        // exactly the case where waiting can't help. Pin whatever it picks, so from here on this
        // publisher behaves as though that name had been configured.
        const BroadcastInterface selected = selectBroadcastInterface("");
        interfaceName_ = selected.name;

        if (!tryConnect(selected.broadcast, error))
        {
            throw std::runtime_error(error);
        }

        std::cerr << std::format("broadcast: publishing {} channels (epoch {:016x}) to {}:{} on {} at {:g} Hz\n",
                                 channels_.size(),
                                 epoch_,
                                 selected.broadcast,
                                 options_.port,
                                 interfaceName_,
                                 options_.rateHz);
    }
    else
    {
        // Named, so its absence is not an error -- the publish thread keeps looking. Resolving
        // once here means the usual case still logs at startup rather than a tick later, and the
        // boot-order case says plainly that it is waiting.
        interfaceName_ = options_.interfaceName;
        ensureConnected();
    }

    running_ = true;
    thread_ = std::thread(&ChannelPublisher::loop, this);
}

ChannelPublisher::~ChannelPublisher()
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

std::string ChannelPublisher::destination() const
{
    std::scoped_lock lock(stateMutex_);
    return destination_;
}

bool ChannelPublisher::connected() const
{
    std::scoped_lock lock(stateMutex_);
    return !destination_.empty();
}

std::optional<BroadcastInterface> ChannelPublisher::findInterface() const
{
    std::vector<BroadcastInterface> candidates;

    try
    {
        candidates = options_.interfaceLookup ? options_.interfaceLookup() : broadcastInterfaces();
    }
    catch (const std::exception&)
    {
        return std::nullopt; // getifaddrs failed; treat it as "not there yet" and retry
    }

    for (BroadcastInterface& candidate : candidates)
    {
        if (candidate.name == interfaceName_)
        {
            return std::move(candidate);
        }
    }

    return std::nullopt;
}

bool ChannelPublisher::tryConnect(const std::string& broadcastAddress, std::string& error)
{
    sockaddr_in destination{};
    destination.sin_family = AF_INET;
    destination.sin_port = htons(options_.port);

    if (inet_pton(AF_INET, broadcastAddress.c_str(), &destination.sin_addr) != 1)
    {
        error = "broadcast: bad destination address \"" + broadcastAddress + "\"";
        return false;
    }

    disconnect();

    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
    {
        error = "broadcast: socket: " + std::string(std::strerror(errno));
        return false;
    }

    const int enable = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &enable, sizeof(enable)) != 0)
    {
        error = "broadcast: SO_BROADCAST: " + std::string(std::strerror(errno));
        close(fd);
        return false;
    }

    // Connecting a UDP socket only fixes the peer address; the failure that matters here is
    // ENETUNREACH, which is precisely "that interface has no route yet".
    if (connect(fd, reinterpret_cast<const sockaddr*>(&destination), sizeof(destination)) != 0)
    {
        error = "broadcast: connect to " + broadcastAddress + ": " + std::string(std::strerror(errno));
        close(fd);
        return false;
    }

    socket_ = fd;
    {
        std::scoped_lock lock(stateMutex_);
        destination_ = broadcastAddress;
    }

    return true;
}

void ChannelPublisher::disconnect()
{
    if (socket_ >= 0)
    {
        close(socket_);
        socket_ = -1;
    }

    std::scoped_lock lock(stateMutex_);
    destination_.clear();
}

bool ChannelPublisher::ensureConnected()
{
    // A fixed destination never moves, so the steady state is a single comparison.
    if (!options_.destinationOverride.empty())
    {
        return socket_ >= 0;
    }

    const auto now = std::chrono::steady_clock::now();
    if (socket_ >= 0 && now < nextResolve_)
    {
        return true;
    }
    nextResolve_ = now + options_.resolveInterval;

    const auto found = findInterface();

    if (!found)
    {
        // Log the transition, not the polling: at boot this would otherwise repeat every two
        // seconds until the network came up.
        if (socket_ >= 0 || !announcedWaiting_)
        {
            std::cerr << std::format("broadcast: {} is not up; waiting for it\n", interfaceName_);
            announcedWaiting_ = true;
        }

        disconnect();
        return false;
    }

    // destination_ is only ever written here, on this thread, so reading it unlocked is safe;
    // the lock exists for readers on other threads.
    if (socket_ >= 0 && found->broadcast == destination_)
    {
        return true;
    }

    std::string error;
    if (!tryConnect(found->broadcast, error))
    {
        if (!announcedWaiting_)
        {
            std::cerr << error << "; waiting\n";
            announcedWaiting_ = true;
        }

        disconnect();
        return false;
    }

    announcedWaiting_ = false;

    std::cerr << std::format("broadcast: publishing {} channels (epoch {:016x}) to {}:{} on {} at {:g} Hz\n",
                             channels_.size(),
                             epoch_,
                             found->broadcast,
                             options_.port,
                             interfaceName_,
                             options_.rateHz);

    return true;
}

void ChannelPublisher::send(const Payload& payload)
{
    if (::send(socket_, payload.data(), payload.size(), MSG_NOSIGNAL) >= 0)
    {
        return;
    }

    // A cable that isn't plugged in fails every single send; at 30 Hz that would bury anything
    // else on stderr, so complain at most once every five seconds.
    const auto now = std::chrono::steady_clock::now();
    if (now - lastError_ < std::chrono::seconds(5))
    {
        return;
    }

    lastError_ = now;
    std::cerr << std::format("broadcast: send to {}: {}\n", destination_, std::strerror(errno));

    // Whatever the interface just did, look at it again sooner than the resolve interval would --
    // but not on every tick, or a cable unplugged from a still-up interface would put a
    // getifaddrs() behind every failing datagram.
    nextResolve_ = std::min(nextResolve_, now + std::chrono::milliseconds(200));
}

void ChannelPublisher::loop()
{
    using namespace std::chrono;

    const auto period = duration_cast<steady_clock::duration>(duration<double>(1.0 / options_.rateHz));
    const uint64_t metadataEvery = metadataInterval(options_.rateHz, options_.metadataRateHz);

    auto next = steady_clock::now();
    uint64_t seq = 0;

    std::vector<std::optional<double>> values;
    values.reserve(channels_.size());

    while (running_)
    {
        // Wake often enough that shutdown isn't held up by a slow publish rate, but only send
        // on the ticks the rate actually calls for.
        const auto now = steady_clock::now();
        if (now < next)
        {
            std::this_thread::sleep_for(std::min(next - now, steady_clock::duration(milliseconds(50))));
            continue;
        }
        // After a stall (a long config reload, a scheduling hiccup) skip the missed ticks
        // rather than firing them all back to back: this is a latest-value stream, and the
        // samples those ticks would have carried are already gone.
        next = (next < now - period) ? now + period : next + period;

        if (!ensureConnected())
        {
            continue; // nowhere to send yet; seq stays put so the receiver sees no gap
        }

        // Metadata goes first on the ticks that carry it, so a receiver that has just come up
        // can apply the data frame arriving immediately behind it.
        if (seq % metadataEvery == 0)
        {
            for (const Payload& payload : metadataFrames_)
            {
                send(payload);
            }
        }

        values.clear();
        for (const data::Channel* channel : channels_)
        {
            values.push_back(channel->get());
        }

        const auto micros = duration_cast<microseconds>(now - start_).count();

        for (const Payload& payload :
             encodeData(values, boot_, epoch_, seq, static_cast<uint64_t>(micros), options_.maxPayload))
        {
            send(payload);
        }

        ++seq;
    }
}

} // namespace net
