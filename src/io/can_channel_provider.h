#pragma once

#include <nlohmann/json.hpp>

#include "can.h"
#include "data/channel_manager.h"

#include <atomic>
#include <chrono>
#include <optional>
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

    // Decode one received frame into every channel configured for its id. All of them get the
    // same sample and arrival time: one frame is one measurement (see the provider contract in
    // data/channel.h). Frames with an id nobody configured are ignored. Called by readLoop() for
    // every frame; public for tests.
    void handleFrame(const CanFrame& frame, data::Clock::time_point sampleTime, data::Clock::time_point arrivalTime);

    // Kernel receive timestamps older than this are taken to mean the system clock stepped
    // between the kernel stamping the frame and us reading the clock, so they're discarded.
    static constexpr std::chrono::milliseconds kMaxKernelTimestampAge{100};

    // Convert a kernel receive timestamp, which is on the system clock (CLOCK_REALTIME), to the
    // steady clock: steadyNow - (systemNow - kernelTime). steadyNow and systemNow are read
    // together, right after the frame was received, so only a clock step landing in that
    // microseconds-wide gap can upset it -- and a gap that's negative or longer than
    // kMaxKernelTimestampAge is treated as one, falling back to steadyNow.
    static data::Clock::time_point kernelToSteady(std::chrono::system_clock::time_point kernelTime,
                                                  data::Clock::time_point steadyNow,
                                                  std::chrono::system_clock::time_point systemNow);

    // Ask the kernel to timestamp every frame received on sock (SO_TIMESTAMPNS).
    static bool enableKernelTimestamps(int sock);

    enum class ReceiveResult
    {
        Frame, // frame (and kernelTime, if there was one) filled in
        Retry, // nothing usable this time: the read timed out, was interrupted, or was short
        Error, // the socket failed; give up on it
    };

    // Read one frame from a CAN_RAW socket into frame (id with the EFF/RTR/ERR flags masked off).
    // kernelTime is the kernel's receive timestamp if one came with it (see
    // enableKernelTimestamps()), else nullopt. Public for tests, which drive it on a socketpair.
    static ReceiveResult
    receive(int sock, CanFrame& frame, std::optional<std::chrono::system_clock::time_point>& kernelTime);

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

        void decode(const CanFrame& frame, data::Clock::time_point sampleTime, data::Clock::time_point arrivalTime);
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

        void decode(const CanFrame& frame, data::Clock::time_point sampleTime, data::Clock::time_point arrivalTime);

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
