#include "can_channel_provider.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <cstring>
#include <unistd.h>
#include <sys/socket.h>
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
            bool bigEndian = chCfg.value("big_endian", false);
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
        struct can_frame frame;
        ssize_t nbytes = read(sock_, &frame, sizeof(frame));

        if (nbytes < 0)
        {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            {
                // Timeout, check running_ flag and continue
                continue;
            }
            std::cerr << "Error reading frame: " << strerror(errno) << std::endl;
            break;
        }

        if (nbytes < sizeof(frame))
        {
            std::cerr << "Incomplete frame read" << std::endl;
            continue;
        }

        CanFrame outFrame;
        outFrame.id = frame.can_id & 0x1FFFFFFF; // Mask out flags
        outFrame.dlc = frame.can_dlc;
        std::memcpy(outFrame.data, frame.data, 8);

        if (messages_.contains(outFrame.id))
        {
            messages_.at(outFrame.id).decode(outFrame);
        }
    }

    std::cout << "Processing thread stopped" << std::endl;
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

void CanChannelProvider::Message::decode(const CanFrame& frame)
{
    std::for_each(decoders_.begin(), decoders_.end(), [&](auto& decoder) { decoder.decode(frame); });
}

void CanChannelProvider::Decoder::decode(const CanFrame& frame)
{
    channel_->set(computeValue(frame.data64));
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
