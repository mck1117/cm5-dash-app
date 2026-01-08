#include "can_channel_provider.h"

#include "can_reader.h"

#include <iostream>
#include <algorithm>
#include <nlohmann/json.hpp>

namespace io {

CanChannelProvider::CanChannelProvider(const nlohmann::json& config)
{
    std::string interface = config.value("interface", "can0");

    auto messages = config.at("messages");

    messages_.reserve(messages.size());

    for (const auto& msgConfig : messages) {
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
                    "big_endian": true
                }
                ,
                ......
            ]
        }*/

        uint32_t id = msgConfig.at("id").get<uint32_t>();
        auto& message = findMessage(id);
        int timeoutMs = msgConfig.value("timeoutMs", 1000);

        const auto& channels = msgConfig.at("channels");

        for (const auto& chCfg : channels)
        {
            // required
            std::string name = chCfg.at("name").get<std::string>();
            size_t bitpos = chCfg.at("bitpos").get<size_t>();
            size_t length = chCfg.at("length").get<size_t>();

            // optional
            std::string unit = chCfg.value("unit", "");
            int digits = chCfg.value("digits", 0);
            float factor = chCfg.value("factor", 1.0f);
            float offset = chCfg.value("offset", 0.0f);
            bool bigEndian = chCfg.value("big_endian", true);
            bool isSigned = chCfg.value("signed", false);

            auto channel = std::make_unique<data::Channel>(name, unit, timeoutMs, digits);
            message.add(bitpos, length, bigEndian, isSigned, factor, offset, channel.get());
            channels_.push_back(std::move(channel));

            std::cout << "Added CAN channel " << name << " at ID 0x" << std::hex << id << std::dec << "\n";
        }
    }

    if (!messages_.empty()) {
        reader_ = io::makeCanReader(interface, [this](const CanFrame& frame) {
            for (auto& message : messages_) {
                if (message.decode(frame)) {
                    return;
                }
            }
        });
    }
}

CanChannelProvider::Message& CanChannelProvider::findMessage(uint32_t id)
{
    // If the message already exists, return it
    auto it = std::find_if(messages_.begin(), messages_.end(), [id](
        const Message& msg) { return msg.id() == id; });
    if (it != messages_.end()) {
        return *it;
    }

    // Otherwise create it
    return messages_.emplace_back(id);
}

static uint64_t swap_uint64_t(uint64_t x) {
    x = (x & 0x00000000FFFFFFFF) << 32 | (x & 0xFFFFFFFF00000000) >> 32;
    x = (x & 0x0000FFFF0000FFFF) << 16 | (x & 0xFFFF0000FFFF0000) >> 16;
    x = (x & 0x00FF00FF00FF00FF) << 8  | (x & 0xFF00FF00FF00FF00) >> 8;
    return x;
}

bool CanChannelProvider::Message::decode(const CanFrame& frame)
{
    if (frame.id != id_) {
        return false;
    }

    std::for_each(decoders_.begin(), decoders_.end(), [&](auto& decoder) {
        decoder.decode(frame);
    });

    return true;
}

void CanChannelProvider::Decoder::decode(const CanFrame& frame)
{
    uint32_t bits = extractBits(frame.data64);

    float unscaledValue;

    if (isSigned_)
    {
        auto signBit = bits & (1UL << (length_ - 1));
        uint32_t mask = signBit ? ~((signBit) - 1) : 0;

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

    channel_->set(unscaledValue * factor_ + offset_);
}

uint32_t CanChannelProvider::Decoder::extractBits(uint64_t data) const
{
    uint64_t mask = (1ULL << length_) - 1;

    uint8_t shift;

    if (bigEndian_)
    {
        data = swap_uint64_t(data);

        // I don't love this, but it works!?
        const int8_t shiftCorrection[8] = { -7, -5, -3, -1, 1, 3, 5, 7 };
        shift = 64 - bitpos_ - length_ + shiftCorrection[bitpos_ % 8];
    }
    else
    {
        // Little endian is easy, just shift by bitpos
        shift = bitpos_;
    }

    return static_cast<uint32_t>((data >> shift) & mask);
}

} // namespace io
