#pragma once

#include <nlohmann/json.hpp>

#include "can.h"
#include "can_reader.h"
#include "data/channel_manager.h"

namespace io {

class CanChannelProvider final : public data::ChannelProviderBase {
public:
    CanChannelProvider(const nlohmann::json& config);
    ~CanChannelProvider() override = default;

private:
    class Decoder {
    public:
        Decoder() = delete;
        Decoder(const Decoder&) = delete;
        Decoder& operator=(const Decoder&) = delete;
        Decoder(Decoder&&) = default;
        Decoder& operator=(Decoder&&) = default;

        Decoder(size_t bitpos, size_t length, bool bigEndian, bool isSigned, float factor, float offset, data::Channel* channel)
            : bitpos_(bitpos)
            , length_(length)
            , bigEndian_(bigEndian)
            , isSigned_(isSigned)
            , factor_(factor)
            , offset_(offset)
            , channel_(channel)
        { }

        void decode(const CanFrame& frame);

    private:
        const size_t bitpos_;
        const size_t length_;
        const bool bigEndian_;
        const bool isSigned_;
        const float factor_;
        const float offset_;

        uint32_t extractBits(uint64_t data) const;

        data::Channel* channel_;
    };

    class Message {
    public:
        explicit Message(uint32_t id) : id_(id) { }

        Message(const Message&) = delete;
        Message& operator=(const Message&) = delete;
        Message(Message&&) = default;
        Message& operator=(Message&&) = default;

        uint32_t id() const {
            return id_;
        }

        void add(size_t bitpos, size_t length, bool bigEndian, bool isSigned, float factor, float offset, data::Channel* channel) {
            decoders_.emplace_back(bitpos, length, bigEndian, isSigned, factor, offset, channel);
        }

        bool decode(const CanFrame& frame);

    private:
        const uint32_t id_;
        std::vector<Decoder> decoders_;
    };

    Message& findMessage(uint32_t id);
    std::vector<Message> messages_;

    std::unique_ptr<CanReader> reader_;
};

} // namespace io
