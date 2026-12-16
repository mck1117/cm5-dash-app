#include "can_channel_provider.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <cstring>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <linux/can/raw.h>

#include <nlohmann/json.hpp>

namespace io
{

class CanChannel final : public data::TimeoutChannel
{
public:
    CanChannel(const std::string& name, const std::string& unit, int timeoutMs, size_t digits)
        : TimeoutChannel(name, unit, timeoutMs, digits)
    {
    }
};

CanChannelProvider::CanChannelProvider(const nlohmann::json& config)
{
    std::string interface = config.value("interface", "can0");

    auto messages = config.at("messages");

    messages_.reserve(messages.size());

    for (const auto& msgConfig : messages)
    {
        /* example json for a message

        {
            "id": 1217,
            "timeout_ms": 5000,
            "channels": [
                {
                    "name": "CoolantTemp",
                    "id": 1217,
                    "bitpos": 16,
                    "length": 8,
                    "factor": 1,
                    "offset": -40,
                    "unit": "C",
                    "digits": 0,
                    "type": "signed",           <-- could be "unsigned", "signed", "float"
                    "big_endian": true
                }
                ,
                ......
            ]
        }*/

        uint32_t id = msgConfig.at("id").get<uint32_t>();
        auto& message = findMessage(id);
        int timeoutMs = msgConfig.value("timeoutMs", 1000);

        std::cout << "Add CAN message id " << std::hex << id << std::dec << std::endl;

        const auto& channels = msgConfig.at("channels");

        for (const auto& chCfg : channels)
        {
            // required
            std::string name = chCfg.at("name").get<std::string>();
            size_t bitpos = chCfg.at("bitpos").get<size_t>();
            size_t length = chCfg.at("length").get<size_t>();

            // optional
            float factor = chCfg.value("factor", 1.0f);
            float offset = chCfg.value("offset", 0.0f);
            bool bigEndian = chCfg.value("big_endian", true);
            DataType type = makeDataType(chCfg.value("type", "unsigned"));

            // A single-bit field with no scaling is a binary (on/off) channel.
            bool isBinary = (length == 1 && factor == 1.0f && offset == 0.0f && type == DataType::Unsigned);

            if (isBinary)
            {
                bool invert = chCfg.value("invert", false);

                auto channel = std::make_unique<data::BinaryChannel>(name, timeoutMs);
                message.add(bitpos, length, bigEndian, type, factor, offset, invert, channel.get());
                channels_.push_back(std::move(channel));

                std::cout << "  Binary channel " << name << std::endl;
            }
            else
            {
                std::string unit = chCfg.value("unit", "");
                int inferredDigits = (factor >= 1.0f) ? 0 : static_cast<int>(std::ceil(-std::log10(factor)));
                int digits = chCfg.value("digits", inferredDigits);

                auto channel = std::make_unique<CanChannel>(name, unit, timeoutMs, digits);
                message.add(bitpos, length, bigEndian, type, factor, offset, false, channel.get());
                channels_.push_back(std::move(channel));

                std::cout << "  Channel " << name << std::endl;
            }
        }
    }

    if (!messages_.empty())
    {
        openDevice(interface);
    }
}

/*static*/ CanChannelProvider::DataType CanChannelProvider::makeDataType(const std::string& typeStr)
{
    if (typeStr == "unsigned")
    {
        return DataType::Unsigned;
    }
    else if (typeStr == "signed")
    {
        return DataType::Signed;
    }
    else if (typeStr == "float")
    {
        return DataType::Float;
    }
    else
    {
        std::cerr << "didn't understand CAN channel data type: " << typeStr << std::endl;
        return DataType::Unsigned;
    }
}

bool CanChannelProvider::openDevice(const std::string& device)
{
    std::cout << "Opening CAN device: " << device << std::endl;

    sock_ = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (sock_ < 0)
    {
        std::cerr << "Error creating socket: " << strerror(errno) << std::endl;
        return false;
    }

    // Set socket timeout for clean shutdown
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 100 * 1000; // 100ms
    setsockopt(sock_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct ifreq ifr;
    std::strncpy(ifr.ifr_name, device.c_str(), IFNAMSIZ - 1);
    ifr.ifr_name[IFNAMSIZ - 1] = '\0';

    if (ioctl(sock_, SIOCGIFINDEX, &ifr) < 0)
    {
        std::cerr << "Error getting interface index (" << device << "): " << strerror(errno) << std::endl;
        ::close(sock_);
        sock_ = -1;
        return false;
    }

    if (!enableKernelTimestamps(sock_))
    {
        std::cerr << "Kernel CAN timestamps unavailable (" << device << "): " << strerror(errno)
                  << "; stamping frames on receipt instead" << std::endl;
    }

    struct sockaddr_can addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;

    if (bind(sock_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0)
    {
        std::cerr << "Error binding CAN socket (" << device << "): " << strerror(errno) << std::endl;
        ::close(sock_);
        sock_ = -1;
        return false;
    }

    std::cout << "Opened CAN device: " << device << std::endl;

    // Start processing thread
    running_ = true;
    thread_ = std::thread(&CanChannelProvider::readLoop, this);

    return true;
}

CanChannelProvider::~CanChannelProvider()
{
    if (running_)
    {
        running_ = false;
        if (thread_.joinable())
        {
            thread_.join();
        }
    }

    if (sock_ >= 0)
    {
        ::close(sock_);
        sock_ = -1;
    }
}

void CanChannelProvider::readLoop()
{
    while (running_)
    {
        CanFrame frame;
        std::optional<std::chrono::system_clock::time_point> kernelTime;
        auto result = receive(sock_, frame, kernelTime);

        // One clock read per frame, shared by every channel decoded from it. Both clocks are read
        // through the vDSO, tens of ns each.
        const auto steadyNow = data::Clock::now();
        const auto systemNow = std::chrono::system_clock::now();

        if (result == ReceiveResult::Retry)
        {
            // Includes the SO_RCVTIMEO timeout: check running_ and carry on
            continue;
        }
        if (result == ReceiveResult::Error)
        {
            break;
        }

        const auto sampleTime = kernelTime ? kernelToSteady(*kernelTime, steadyNow, systemNow) : steadyNow;
        handleFrame(frame, sampleTime, steadyNow);
    }

    std::cout << "Processing thread stopped" << std::endl;
}

void CanChannelProvider::handleFrame(const CanFrame& frame,
                                     data::Clock::time_point sampleTime,
                                     data::Clock::time_point arrivalTime)
{
    auto it = messages_.find(frame.id);
    if (it != messages_.end())
    {
        it->second.decode(frame, sampleTime, arrivalTime);
    }
}

/*static*/ data::Clock::time_point CanChannelProvider::kernelToSteady(std::chrono::system_clock::time_point kernelTime,
                                                                      data::Clock::time_point steadyNow,
                                                                      std::chrono::system_clock::time_point systemNow)
{
    const auto age = systemNow - kernelTime;
    if (age < std::chrono::system_clock::duration::zero() || age > kMaxKernelTimestampAge)
    {
        return steadyNow;
    }
    return steadyNow - std::chrono::duration_cast<data::Clock::duration>(age);
}

/*static*/ bool CanChannelProvider::enableKernelTimestamps(int sock)
{
    const int enable = 1;
    return setsockopt(sock, SOL_SOCKET, SO_TIMESTAMPNS, &enable, sizeof(enable)) == 0;
}

/*static*/ CanChannelProvider::ReceiveResult
CanChannelProvider::receive(int sock, CanFrame& frame, std::optional<std::chrono::system_clock::time_point>& kernelTime)
{
    kernelTime.reset();

    struct can_frame raw;

    struct iovec iov;
    iov.iov_base = &raw;
    iov.iov_len = sizeof(raw);

    alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(struct timespec))];

    struct msghdr msg;
    std::memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);

    ssize_t nbytes = recvmsg(sock, &msg, 0);

    if (nbytes < 0)
    {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        {
            return ReceiveResult::Retry;
        }
        std::cerr << "Error reading frame: " << strerror(errno) << std::endl;
        return ReceiveResult::Error;
    }

    if (nbytes < sizeof(raw))
    {
        std::cerr << "Incomplete frame read" << std::endl;
        return ReceiveResult::Retry;
    }

    frame.id = raw.can_id & CAN_EFF_MASK; // Mask out flags
    frame.dlc = raw.can_dlc;
    std::memcpy(frame.data, raw.data, sizeof(frame.data));

    for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg); cmsg != nullptr; cmsg = CMSG_NXTHDR(&msg, cmsg))
    {
        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_TIMESTAMPNS)
        {
            // memcpy rather than a cast: the control buffer makes no alignment promise for timespec
            struct timespec ts;
            std::memcpy(&ts, CMSG_DATA(cmsg), sizeof(ts));
            kernelTime =
                std::chrono::system_clock::time_point(std::chrono::duration_cast<std::chrono::system_clock::duration>(
                    std::chrono::seconds(ts.tv_sec) + std::chrono::nanoseconds(ts.tv_nsec)));
        }
    }

    return ReceiveResult::Frame;
}

CanChannelProvider::Message& CanChannelProvider::findMessage(uint32_t id)
{
    return messages_[id];
}

static uint64_t swap_uint64_t(uint64_t x)
{
    x = (x & 0x00000000FFFFFFFF) << 32 | (x & 0xFFFFFFFF00000000) >> 32;
    x = (x & 0x0000FFFF0000FFFF) << 16 | (x & 0xFFFF0000FFFF0000) >> 16;
    x = (x & 0x00FF00FF00FF00FF) << 8 | (x & 0xFF00FF00FF00FF00) >> 8;
    return x;
}

void CanChannelProvider::Message::decode(const CanFrame& frame,
                                         data::Clock::time_point sampleTime,
                                         data::Clock::time_point arrivalTime)
{
    std::for_each(
        decoders_.begin(), decoders_.end(), [&](auto& decoder) { decoder.decode(frame, sampleTime, arrivalTime); });
}

void CanChannelProvider::Decoder::decode(const CanFrame& frame,
                                         data::Clock::time_point sampleTime,
                                         data::Clock::time_point arrivalTime)
{
    channel_->set(computeValue(frame.data64), sampleTime, arrivalTime);
}

double CanChannelProvider::Decoder::computeValue(uint64_t data64) const
{
    uint32_t bits = extractBits(data64);

    float unscaledValue;

    if (type_ == DataType::Float)
    {
        union
        {
            uint32_t u;
            float f;
        } floatify;

        floatify.u = bits;
        unscaledValue = floatify.f;
    }
    else if (type_ == DataType::Signed)
    {
        auto signBit = bits & (1UL << (length_ - 1));
        uint32_t mask = signBit ? ~((signBit)-1) : 0;

        bits |= mask;

        // compliant way to reinterpret the bits of an unsigned -> signed
        int32_t signedBits;
        static_assert(sizeof(bits) == sizeof(signedBits));
        memcpy(&signedBits, &bits, sizeof(bits));

        unscaledValue = signedBits;
    }
    else
    {
        unscaledValue = bits;
    }

    if (invert_)
    {
        unscaledValue = 1.0f - unscaledValue;
    }

    return static_cast<double>(unscaledValue * factor_ + offset_);
}

double CanChannelProvider::decodeSingleChannel(const nlohmann::json& chCfg, const CanFrame& frame)
{
    size_t bitpos = chCfg.at("bitpos").get<size_t>();
    size_t length = chCfg.at("length").get<size_t>();
    bool bigEndian = chCfg.value("big_endian", true);
    DataType type = makeDataType(chCfg.value("type", "unsigned"));
    float factor = chCfg.value("factor", 1.0f);
    float offset = chCfg.value("offset", 0.0f);
    bool invert = chCfg.value("invert", false);

    Decoder decoder(bitpos, length, bigEndian, type, factor, offset, invert, nullptr);
    return decoder.computeValue(frame.data64);
}

uint32_t CanChannelProvider::Decoder::extractBits(uint64_t data) const
{
    const uint64_t mask = (1ULL << length_) - 1;
    size_t shift;

    if (bigEndian_)
    {
        // DBC/Motorola: bitpos names the signal's MSB in sawtooth numbering
        // (bit 7 = byte 0 MSB, bit 15 = byte 1 MSB, ...). Byte-swapping the
        // frame lays bits out MSB-first, which makes the signal contiguous;
        // the signal's MSB then sits at msbPos, and its LSB length-1 below.
        data = swap_uint64_t(data);
        const size_t msbPos = (7 - bitpos_ / 8) * 8 + (bitpos_ % 8);
        shift = msbPos - length_ + 1;
    }
    else
    {
        // Intel: bitpos names the signal's LSB directly in native layout.
        shift = bitpos_;
    }

    return static_cast<uint32_t>((data >> shift) & mask);
}

} // namespace io
