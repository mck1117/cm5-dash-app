#pragma once

#include <nlohmann/json.hpp>

#include "can.h"
#include "data/channel_manager.h"

#include <atomic>
#include <thread>

namespace io
{

class CanChannelProvider final : public data::ChannelProviderBase
{
public:
    CanChannelProvider(const nlohmann::json& config);
    ~CanChannelProvider() override;

    // Decode a single channel config against a CAN frame, returning the scaled
    // value. Intended for unit tests; accepts the same JSON shape as the
    // per-channel entries inside `messages[*].channels[*]` in config.json.
    static double decodeSingleChannel(const nlohmann::json& channelCfg, const CanFrame& frame);

private:
    bool openDevice(const std::string& device);
    void readLoop();

    enum class DataType
    {
        Unsigned,
        Signed,
        Float
    };

    static DataType makeDataType(const std::string& typeStr);

    class Decoder
    {
    public:
        Decoder() = delete;
        Decoder(const Decoder&) = delete;
        Decoder& operator=(const Decoder&) = delete;
        Decoder(Decoder&&) = default;
        Decoder& operator=(Decoder&&) = delete;

        Decoder(size_t bitpos,
                size_t length,
                bool bigEndian,
                DataType type,
                float factor,
                float offset,
                bool invert,
                data::TimeoutChannel* channel)
            : bitpos_(bitpos)
            , length_(length)
            , bigEndian_(bigEndian)
            , type_(type)
            , factor_(factor)
            , offset_(offset)
            , invert_(invert)
            , channel_(channel)
        {
        }

        void decode(const CanFrame& frame);
        double computeValue(uint64_t data64) const;

    private:
        const size_t bitpos_;
        const size_t length_;
        const bool bigEndian_;
        const DataType type_;
        const float factor_;
        const float offset_;
        const bool invert_;

        uint32_t extractBits(uint64_t data) const;

        data::TimeoutChannel* channel_;
    };

    class Message
    {
    public:
        Message() = default;

        Message(const Message&) = delete;
        Message& operator=(const Message&) = delete;
        Message(Message&&) = default;
        Message& operator=(Message&&) = delete;

        void add(size_t bitpos,
                 size_t length,
                 bool bigEndian,
                 DataType type,
                 float factor,
                 float offset,
                 bool invert,
                 data::TimeoutChannel* channel)
        {
            decoders_.emplace_back(bitpos, length, bigEndian, type, factor, offset, invert, channel);
        }

        void decode(const CanFrame& frame);

    private:
        std::vector<Decoder> decoders_;
    };

    Message& findMessage(uint32_t id);
    std::unordered_map<uint32_t, Message> messages_;

    int sock_{-1};
    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace io
