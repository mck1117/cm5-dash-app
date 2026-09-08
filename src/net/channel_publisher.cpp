#include "channel_publisher.h"

#include "data/channel.h"
#include "data/channel_manager.h"
#include "interfaces.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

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

    sockaddr_in destination{};
    destination.sin_family = AF_INET;
    destination.sin_port = htons(options_.port);

    if (options_.destinationOverride.empty())
    {
        const BroadcastInterface selected = selectBroadcastInterface(options_.interfaceName);
        interfaceName_ = selected.name;
        destination_ = selected.broadcast;
    }
    else
    {
        interfaceName_ = options_.interfaceName;
        destination_ = options_.destinationOverride;
    }

    if (inet_pton(AF_INET, destination_.c_str(), &destination.sin_addr) != 1)
    {
        throw std::runtime_error("broadcast: bad destination address \"" + destination_ + "\"");
    }

    socket_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (socket_ < 0)
    {
        throw std::runtime_error("broadcast: socket: " + std::string(std::strerror(errno)));
    }

    const int enable = 1;
    if (setsockopt(socket_, SOL_SOCKET, SO_BROADCAST, &enable, sizeof(enable)) != 0)
    {
        const std::string error = std::strerror(errno);
        close(socket_);
        socket_ = -1;
        throw std::runtime_error("broadcast: SO_BROADCAST: " + error);
    }

    if (connect(socket_, reinterpret_cast<const sockaddr*>(&destination), sizeof(destination)) != 0)
    {
        const std::string error = std::strerror(errno);
        close(socket_);
        socket_ = -1;
        throw std::runtime_error("broadcast: connect to " + destination_ + ": " + error);
    }

    metadataFrames_ = encodeMetadata(metadata_, boot_, epoch_, options_.maxPayload);

    std::cerr << std::format("broadcast: publishing {} channels (epoch {:016x}) to {}:{} on {} at {:g} Hz\n",
                             channels_.size(),
                             epoch_,
                             destination_,
                             options_.port,
                             interfaceName_.empty() ? "any" : interfaceName_,
                             options_.rateHz);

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
