#include <gtest/gtest.h>

#include "io/can.h"
#include "io/can_channel_provider.h"

#include <nlohmann/json.hpp>

#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

using io::CanChannelProvider;
using json = nlohmann::json;

namespace
{

CanFrame frameFromBytes(std::initializer_list<uint8_t> bytes)
{
    CanFrame f{};
    f.id = 0;
    f.dlc = 8;
    size_t i = 0;
    for (auto b : bytes)
    {
        f.data[i++] = b;
    }
    return f;
}

double decode(const json& cfg, const CanFrame& frame)
{
    return CanChannelProvider::decodeSingleChannel(cfg, frame);
}

} // namespace

// =============================================================================
// Big-endian (Motorola) decoding
// =============================================================================

// EngineSpeed from Volvo 0x0C9: bytes 1-2 big-endian, factor 0.25.
// Raw 0x17C4 = 6084 → 1521 rpm. This is the regression case from the original
// bug: bitpos refers to the signal's MSB in DBC sawtooth numbering.
TEST(CanDecodeBigEndian, EngineSpeedFromVolvoFrame)
{
    auto frame = frameFromBytes({0x80, 0x17, 0xC4, 0x0D, 0x00, 0x01, 0x18, 0x00});
    json cfg = {{"name", "EngineSpeed"}, {"bitpos", 15}, {"length", 16}, {"factor", 0.25}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 1521.0);
}

// Single-byte unsigned at byte 0 MSB (bitpos 7, length 8).
TEST(CanDecodeBigEndian, SingleByteAtByteZero)
{
    auto frame = frameFromBytes({0xAB, 0, 0, 0, 0, 0, 0, 0});
    json cfg = {{"bitpos", 7}, {"length", 8}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 0xAB);
}

// Single byte at byte 4 (AccelPedal-like placement).
TEST(CanDecodeBigEndian, SingleByteAtByteFour)
{
    auto frame = frameFromBytes({0, 0, 0, 0, 0x80, 0, 0, 0});
    json cfg = {{"bitpos", 39}, {"length", 8}, {"factor", 0.392157}};

    EXPECT_NEAR(decode(cfg, frame), 50.196, 1e-3);
}

// Sub-byte signal contained within one byte: top nibble of byte 3.
TEST(CanDecodeBigEndian, SubByteWithinOneByte)
{
    auto frame = frameFromBytes({0, 0, 0, 0xA5, 0, 0, 0, 0});
    json cfg = {{"bitpos", 31}, {"length", 4}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 0xA);
}

// Sub-byte signal that crosses a byte boundary: bitpos 11 (byte 1 bit 3),
// length 6 → spans byte 1 bits 3..0 then byte 2 bits 7..6.
TEST(CanDecodeBigEndian, SubByteCrossingBoundary)
{
    // byte 1 = 0b0000'1010 (low nibble = 0xA), byte 2 = 0b11xx'xxxx (top two bits = 11)
    // signal value = 0b1010'11 = 0x2B = 43
    auto frame = frameFromBytes({0, 0x0A, 0xC0, 0, 0, 0, 0, 0});
    json cfg = {{"bitpos", 11}, {"length", 6}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 0x2B);
}

// Multi-byte signal crossing boundaries with non-byte-aligned start.
// bitpos 21 (byte 2 bit 5), length 16 → byte 2 bits 5..0, byte 3 bits 7..0,
// byte 4 bits 7..6.
TEST(CanDecodeBigEndian, MultiByteCrossingBoundary)
{
    // byte 2 low 6 = 0b101010 = 0x2A, byte 3 = 0x5C, byte 4 top 2 = 0b11
    // value = 0b101010'01011100'11 = 0xA973
    auto frame = frameFromBytes({0, 0, 0x2A, 0x5C, 0xC0, 0, 0, 0});
    json cfg = {{"bitpos", 21}, {"length", 16}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 0xA973);
}

// Signed big-endian with offset (CoolantTemp-style).
TEST(CanDecodeBigEndian, SignedWithOffset)
{
    // raw byte = 0x00 (unsigned 0) + offset -40 → -40
    auto frame = frameFromBytes({0x00, 0, 0, 0, 0, 0, 0, 0});
    json cfg = {{"bitpos", 7}, {"length", 8}, {"type", "signed"}, {"offset", -40.0}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), -40.0);
}

// Signed 12-bit signal with negative raw value.
TEST(CanDecodeBigEndian, Signed12BitNegative)
{
    // signal at byte 1 bit 7, length 12 → byte 1 (8 bits) + byte 2 bits 7..4.
    // raw bits = 0xFFF = -1 (signed 12-bit). factor 0.5 → -0.5.
    auto frame = frameFromBytes({0, 0xFF, 0xF0, 0, 0, 0, 0, 0});
    json cfg = {{"bitpos", 15}, {"length", 12}, {"type", "signed"}, {"factor", 0.5}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), -0.5);
}

// 12-bit signal: high 4 bits in low nibble of byte 0, low 8 bits in byte 1.
// MSB is byte 0 bit 3 → bitpos 3, length 12.
// raw 0xA5C (2652): byte 0 low nib = 0xA, byte 1 = 0x5C.
TEST(CanDecodeBigEndian, TwelveBitHighNibInLowNibOfByte0)
{
    auto frame = frameFromBytes({0xFA, 0x5C, 0, 0, 0, 0, 0, 0});
    json cfg = {{"bitpos", 3}, {"length", 12}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 0xA5C);
}

// 12-bit signed with factor+offset: MSB in low nibble of byte 2, low 8 bits in byte 3.
// bitpos 19 → byte 2 bit 3. Models EngineTorqueDriverRequested (offset -848, factor 0.5).
// raw 0x700 (1792, positive signed 12-bit) → 1792 * 0.5 + (−848) = 48 Nm.
TEST(CanDecodeBigEndian, TwelveBitSigned_BitPos19_WithOffset)
{
    auto frame = frameFromBytes({0, 0, 0x07, 0x00, 0, 0, 0, 0});
    json cfg = {{"bitpos", 19}, {"length", 12}, {"type", "signed"}, {"factor", 0.5}, {"offset", -848.0}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 48.0);
}

// 15-bit signal: 7 bits from byte 0 (bits 6..0) + all 8 bits of byte 1.
// Models VehicleSpeed (bitpos 6, factor 0.015625).
// raw 6400 (0x1900) → 100 kph. byte 0 = 0x19 (bit 7 noise=0), byte 1 = 0x00.
TEST(CanDecodeBigEndian, FifteenBitAtBitPos6)
{
    auto frame = frameFromBytes({0x19, 0x00, 0, 0, 0, 0, 0, 0});
    json cfg = {{"bitpos", 6}, {"length", 15}, {"factor", 0.015625}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 100.0);
}

// Unsigned byte with negative offset (no type=signed). Models CoolantTemp/IntakeTemp.
// bitpos 23 → byte 2. raw 100 + offset −40 = 60 °C.
TEST(CanDecodeBigEndian, UnsignedByteWithNegativeOffset)
{
    auto frame = frameFromBytes({0, 0, 0x64, 0, 0, 0, 0, 0});
    json cfg = {{"bitpos", 23}, {"length", 8}, {"offset", -40.0}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 60.0);
}

// 8-bit signal at the last byte of the frame (bitpos 63 → byte 7 bit 7).
// Models ClutchPedalPosition placement; raw 0xAB with no scaling.
TEST(CanDecodeBigEndian, SingleByteAtLastByte)
{
    auto frame = frameFromBytes({0, 0, 0, 0, 0, 0, 0, 0xAB});
    json cfg = {{"bitpos", 63}, {"length", 8}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 0xAB);
}

// 2-bit sub-byte field at the lowest bit positions of byte 0 (bitpos 1, length 2).
// Models EngineFuelControlState. byte 0 = 0x03 → bits 1..0 = 0b11 = 3.
// High bits of byte 0 are noise and must not bleed into the result.
TEST(CanDecodeBigEndian, TwoBitAtLowBitPos)
{
    auto frame = frameFromBytes({0x03, 0, 0, 0, 0, 0, 0, 0});
    json cfg = {{"bitpos", 1}, {"length", 2}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 3.0);
}

// Single bit signal (endianness irrelevant).
TEST(CanDecodeBigEndian, SingleBit)
{
    auto frame = frameFromBytes({0x40, 0, 0, 0, 0, 0, 0, 0}); // bit 6 of byte 0 set
    json cfg = {{"bitpos", 6}, {"length", 1}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 1.0);
}

// invert=true flips a set bit to 0.
TEST(CanDecodeBigEndian, SingleBitInvertedWhenSet)
{
    auto frame = frameFromBytes({0x40, 0, 0, 0, 0, 0, 0, 0}); // bit 6 of byte 0 set
    json cfg = {{"bitpos", 6}, {"length", 1}, {"invert", true}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 0.0);
}

// invert=true flips an unset bit to 1.
TEST(CanDecodeBigEndian, SingleBitInvertedWhenClear)
{
    auto frame = frameFromBytes({0, 0, 0, 0, 0, 0, 0, 0}); // bit 6 of byte 0 clear
    json cfg = {{"bitpos", 6}, {"length", 1}, {"invert", true}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 1.0);
}

// =============================================================================
// Little-endian (Intel) decoding
// =============================================================================

// Little-endian 16-bit at bytes 2-3 (byte 2 = LSB).
TEST(CanDecodeLittleEndian, SixteenBitAtBytesTwoThree)
{
    // bytes 2,3 = 0xC4, 0x17 → LE value 0x17C4
    auto frame = frameFromBytes({0, 0, 0xC4, 0x17, 0, 0, 0, 0});
    json cfg = {{"bitpos", 16}, {"length", 16}, {"big_endian", false}, {"factor", 0.25}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 1521.0);
}

// Little-endian sub-byte at arbitrary bit offset.
TEST(CanDecodeLittleEndian, SubByteAtBitOffset)
{
    // bits 3..6 of byte 0 = 0b1010 → 0xA
    auto frame = frameFromBytes({0b0101'0000, 0, 0, 0, 0, 0, 0, 0});
    json cfg = {{"bitpos", 3}, {"length", 4}, {"big_endian", false}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 0xA);
}

// Little-endian signed 16-bit negative.
TEST(CanDecodeLittleEndian, Signed16BitNegative)
{
    // bytes 0,1 = 0xFF, 0xFF → LE raw 0xFFFF = -1 signed 16-bit.
    auto frame = frameFromBytes({0xFF, 0xFF, 0, 0, 0, 0, 0, 0});
    json cfg = {{"bitpos", 0}, {"length", 16}, {"big_endian", false}, {"type", "signed"}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), -1.0);
}

// Little-endian signed 16-bit at a non-zero byte offset.
// Models Wheel Speed RF (bitpos 16, factor 0.0625): bytes 2-3, LSB first.
// raw 0x0320 = 800 → 50 kph.
TEST(CanDecodeLittleEndian, Signed16BitAtNonZeroByte)
{
    auto frame = frameFromBytes({0, 0, 0x20, 0x03, 0, 0, 0, 0});
    json cfg = {{"bitpos", 16}, {"length", 16}, {"big_endian", false}, {"type", "signed"}, {"factor", 0.0625}};

    EXPECT_DOUBLE_EQ(decode(cfg, frame), 50.0);
}

// =============================================================================
// Float decoding
// =============================================================================

TEST(CanDecodeFloat, BigEndian32BitFloat)
{
    // 1.0f = 0x3F800000 big-endian at bytes 0..3
    auto frame = frameFromBytes({0x3F, 0x80, 0x00, 0x00, 0, 0, 0, 0});
    json cfg = {{"bitpos", 7}, {"length", 32}, {"type", "float"}};

    EXPECT_FLOAT_EQ(static_cast<float>(decode(cfg, frame)), 1.0f);
}

TEST(CanDecodeFloat, LittleEndian32BitFloat)
{
    // -2.5f = 0xC0200000 → little-endian bytes 00 00 20 C0
    auto frame = frameFromBytes({0x00, 0x00, 0x20, 0xC0, 0, 0, 0, 0});
    json cfg = {{"bitpos", 0}, {"length", 32}, {"big_endian", false}, {"type", "float"}};

    EXPECT_FLOAT_EQ(static_cast<float>(decode(cfg, frame)), -2.5f);
}

// =============================================================================
// Digit inference from factor
// =============================================================================

namespace
{

// Build a minimal CanChannelProvider config with one message and one channel,
// then return the inferred digits for that channel.
size_t digitsForFactor(float factor, std::optional<int> explicitDigits = std::nullopt)
{
    json chCfg = {{"name", "TestCh"}, {"bitpos", 0}, {"length", 8}, {"factor", factor}};
    if (explicitDigits.has_value())
    {
        chCfg["digits"] = *explicitDigits;
    }
    json providerCfg = {{"interface", "vcan0"}, {"messages", {{{"id", 1}, {"channels", {chCfg}}}}}};
    CanChannelProvider provider(providerCfg);
    auto* channel = provider.getChannel("TestCh");
    EXPECT_NE(channel, nullptr);
    return channel != nullptr ? channel->digits() : 0;
}

} // namespace

TEST(CanDigitInference, FactorGteOne_ZeroDigits)
{
    EXPECT_EQ(digitsForFactor(1.0f), 0u);
    EXPECT_EQ(digitsForFactor(2.0f), 0u);
    EXPECT_EQ(digitsForFactor(10.0f), 0u);
}

TEST(CanDigitInference, FactorOneTenth_OneDigit)
{
    EXPECT_EQ(digitsForFactor(0.1f), 1u);
}

TEST(CanDigitInference, FactorOneHundredth_TwoDigits)
{
    EXPECT_EQ(digitsForFactor(0.01f), 2u);
}

TEST(CanDigitInference, FactorFiveHundredths_TwoDigits)
{
    EXPECT_EQ(digitsForFactor(0.05f), 2u);
}

TEST(CanDigitInference, ExplicitDigitsOverrideInference)
{
    // factor 0.01 would infer 2 digits, but explicit 0 should win
    EXPECT_EQ(digitsForFactor(0.01f, 0), 0u);
    // factor 1.0 would infer 0 digits, but explicit 3 should win
    EXPECT_EQ(digitsForFactor(1.0f, 3), 3u);
}

// =============================================================================
// Binary channels
// =============================================================================

namespace
{

// Build a minimal CanChannelProvider with one message and one channel, then
// return the resulting channel's unit (empty/ignored is one signal that the
// channel was created as binary rather than numeric).
std::string unitForChannel(const json& chCfg)
{
    json providerCfg = {{"interface", "vcan0"}, {"messages", {{{"id", 1}, {"channels", {chCfg}}}}}};
    CanChannelProvider provider(providerCfg);
    auto* channel = provider.getChannel(chCfg.at("name").get<std::string>());
    EXPECT_NE(channel, nullptr);
    return channel != nullptr ? channel->units() : std::string{};
}

} // namespace

// A single-bit field with no factor/offset is created as a binary channel:
// unit and digits config are ignored since they're meaningless for on/off values.
TEST(CanBinaryChannel, SingleBitNoScaleIgnoresUnitAndDigits)
{
    json chCfg = {{"name", "DoorOpen"}, {"bitpos", 0}, {"length", 1}, {"unit", "ignored"}, {"digits", 3}};
    json providerCfg = {{"interface", "vcan0"}, {"messages", {{{"id", 1}, {"channels", {chCfg}}}}}};
    CanChannelProvider provider(providerCfg);

    auto* channel = provider.getChannel("DoorOpen");

    ASSERT_NE(channel, nullptr);
    EXPECT_EQ(channel->units(), "");
    EXPECT_EQ(channel->digits(), 0u);
}

// A single-bit field with an explicit factor is left as a regular numeric
// channel; its unit config is honored as usual.
TEST(CanBinaryChannel, SingleBitWithFactorStaysNumeric)
{
    json chCfg = {{"name", "SomeFlag"}, {"bitpos", 0}, {"length", 1}, {"factor", 2.0}, {"unit", "x"}};

    EXPECT_EQ(unitForChannel(chCfg), "x");
}

// A single-bit field with an explicit offset is left as a regular numeric channel.
TEST(CanBinaryChannel, SingleBitWithOffsetStaysNumeric)
{
    json chCfg = {{"name", "SomeFlag"}, {"bitpos", 0}, {"length", 1}, {"offset", 1.0}, {"unit", "x"}};

    EXPECT_EQ(unitForChannel(chCfg), "x");
}

// A multi-bit field is never treated as binary, regardless of scaling.
TEST(CanBinaryChannel, MultiBitFieldStaysNumeric)
{
    json chCfg = {{"name", "SomeValue"}, {"bitpos", 0}, {"length", 2}, {"unit", "x"}};

    EXPECT_EQ(unitForChannel(chCfg), "x");
}

// =============================================================================
// Sample times
// =============================================================================

namespace
{

using data::Clock;
using namespace std::chrono_literals;

// An interface that can't exist, so the provider never starts its read thread and the tests
// drive handleFrame() alone.
constexpr const char* kNoInterface = "rd-test-none";

// Message 0x100 carries three channels (one of them binary), message 0x200 one.
json twoMessageConfig()
{
    json msg100 = {{"id", 0x100},
                   {"timeoutMs", 1000},
                   {"channels",
                    {{{"name", "Lat"}, {"bitpos", 7}, {"length", 16}},
                     {{"name", "Lon"}, {"bitpos", 23}, {"length", 16}, {"factor", 0.5}},
                     {{"name", "Flag"}, {"bitpos", 39}, {"length", 1}}}}};
    json msg200 = {
        {"id", 0x200}, {"timeoutMs", 1000}, {"channels", {{{"name", "Speed"}, {"bitpos", 7}, {"length", 8}}}}};
    return {{"interface", kNoInterface}, {"messages", {msg100, msg200}}};
}

CanFrame frameWithId(uint32_t id, std::initializer_list<uint8_t> bytes)
{
    CanFrame f = frameFromBytes(bytes);
    f.id = id;
    return f;
}

} // namespace

TEST(CanSampleTime, AllChannelsFromOneFrameShareSampleTime)
{
    CanChannelProvider provider(twoMessageConfig());
    auto now = Clock::now();
    auto sampleTime = now - 3ms;

    provider.handleFrame(frameWithId(0x100, {0x00, 0x10, 0x00, 0x20, 0x80, 0, 0, 0}), sampleTime, now);

    for (const char* name : {"Lat", "Lon", "Flag"})
    {
        SCOPED_TRACE(name);
        auto s = provider.getChannel(name)->sample();
        ASSERT_TRUE(s.has_value());
        EXPECT_EQ(s->time, sampleTime);
    }
    EXPECT_DOUBLE_EQ(provider.getChannel("Lat")->get().value(), 0x10);
    EXPECT_DOUBLE_EQ(provider.getChannel("Lon")->get().value(), 0x20 * 0.5);
    EXPECT_DOUBLE_EQ(provider.getChannel("Flag")->get().value(), 1.0);
}

TEST(CanSampleTime, ChannelsFromOneFrameReadConsistently)
{
    CanChannelProvider provider(twoMessageConfig());
    auto now = Clock::now();

    provider.handleFrame(frameWithId(0x100, {0, 1, 0, 2, 0, 0, 0, 0}), now, now);

    auto r =
        data::readConsistent<3>({provider.getChannel("Lat"), provider.getChannel("Lon"), provider.getChannel("Flag")});

    ASSERT_TRUE(r.has_value());
    EXPECT_DOUBLE_EQ((*r)[0].value, 1.0);
    EXPECT_DOUBLE_EQ((*r)[1].value, 1.0);
    EXPECT_DOUBLE_EQ((*r)[2].value, 0.0);
}

// Channels from different messages are different measurements: readConsistent never pairs them.
TEST(CanSampleTime, ChannelsFromDifferentFramesDoNotReadConsistently)
{
    CanChannelProvider provider(twoMessageConfig());
    auto now = Clock::now();

    provider.handleFrame(frameWithId(0x100, {0, 1, 0, 2, 0, 0, 0, 0}), now, now);
    provider.handleFrame(frameWithId(0x200, {50, 0, 0, 0, 0, 0, 0, 0}), now + 1ms, now + 1ms);

    EXPECT_EQ(provider.getChannel("Speed")->sample()->time, now + 1ms);
    EXPECT_FALSE((data::readConsistent<2>({provider.getChannel("Lat"), provider.getChannel("Speed")}).has_value()));
}

// A frame only touches its own message's channels.
TEST(CanSampleTime, FrameLeavesOtherMessagesAlone)
{
    CanChannelProvider provider(twoMessageConfig());
    auto now = Clock::now();

    provider.handleFrame(frameWithId(0x100, {0, 1, 0, 2, 0, 0, 0, 0}), now, now);
    provider.handleFrame(frameWithId(0x100, {0, 3, 0, 4, 0, 0, 0, 0}), now + 1ms, now + 1ms);
    provider.handleFrame(frameWithId(0x200, {50, 0, 0, 0, 0, 0, 0, 0}), now + 2ms, now + 2ms);

    EXPECT_EQ(provider.getChannel("Lat")->sample()->time, now + 1ms);
    EXPECT_DOUBLE_EQ(provider.getChannel("Lat")->get().value(), 3.0);
    EXPECT_EQ(provider.getChannel("Speed")->sample()->time, now + 2ms);
}

TEST(CanSampleTime, UnknownIdIsIgnored)
{
    CanChannelProvider provider(twoMessageConfig());
    auto now = Clock::now();

    provider.handleFrame(frameWithId(0x300, {1, 2, 3, 4, 5, 6, 7, 8}), now, now);

    for (auto* channel : provider.getChannels())
    {
        EXPECT_FALSE(channel->sample().has_value()) << channel->name();
    }
}

// Expiry follows the arrival time handed in, not the (kernel) sample time.
TEST(CanSampleTime, ExpiryFollowsArrivalTime)
{
    CanChannelProvider provider(twoMessageConfig()); // 1000 ms timeout
    auto now = Clock::now();

    provider.handleFrame(frameWithId(0x100, {0, 1, 0, 2, 0, 0, 0, 0}), now - 1h, now);
    provider.handleFrame(frameWithId(0x200, {50, 0, 0, 0, 0, 0, 0, 0}), now, now - 2s);

    EXPECT_TRUE(provider.getChannel("Lat")->sample().has_value());
    EXPECT_FALSE(provider.getChannel("Speed")->sample().has_value());
}

// =============================================================================
// Kernel timestamps
// =============================================================================

TEST(CanKernelTimestamp, ConvertsToSteadyClock)
{
    auto steadyNow = Clock::now();
    auto systemNow = std::chrono::system_clock::now();

    auto t = CanChannelProvider::kernelToSteady(systemNow - 250us, steadyNow, systemNow);

    EXPECT_EQ(t, steadyNow - 250us);
}

TEST(CanKernelTimestamp, ZeroAgeIsSteadyNow)
{
    auto steadyNow = Clock::now();
    auto systemNow = std::chrono::system_clock::now();

    EXPECT_EQ(CanChannelProvider::kernelToSteady(systemNow, steadyNow, systemNow), steadyNow);
}

TEST(CanKernelTimestamp, MaxAgeIsStillConverted)
{
    auto steadyNow = Clock::now();
    auto systemNow = std::chrono::system_clock::now();
    auto maxAge = CanChannelProvider::kMaxKernelTimestampAge;

    EXPECT_EQ(CanChannelProvider::kernelToSteady(systemNow - maxAge, steadyNow, systemNow), steadyNow - maxAge);
}

// The system clock stepped forward between the kernel stamping the frame and our clock reads
// (NTP correcting a Pi with no RTC battery): the timestamp looks minutes old. Fall back.
TEST(CanKernelTimestamp, ForwardStepFallsBackToSteadyNow)
{
    auto steadyNow = Clock::now();
    auto systemNow = std::chrono::system_clock::now();

    EXPECT_EQ(CanChannelProvider::kernelToSteady(systemNow - 46min, steadyNow, systemNow), steadyNow);
    EXPECT_EQ(CanChannelProvider::kernelToSteady(
                  systemNow - CanChannelProvider::kMaxKernelTimestampAge - 1us, steadyNow, systemNow),
              steadyNow);
}

// A backward step makes the timestamp look like it's from the future.
TEST(CanKernelTimestamp, BackwardStepFallsBackToSteadyNow)
{
    auto steadyNow = Clock::now();
    auto systemNow = std::chrono::system_clock::now();

    EXPECT_EQ(CanChannelProvider::kernelToSteady(systemNow + 1us, steadyNow, systemNow), steadyNow);
    EXPECT_EQ(CanChannelProvider::kernelToSteady(systemNow + 10min, steadyNow, systemNow), steadyNow);
}

// The recvmsg()/control-message path, on a Unix datagram socketpair: it supports SO_TIMESTAMPNS
// the same way a CAN_RAW socket does, so no CAN interface is needed.
namespace
{

struct SocketPair
{
    SocketPair() { EXPECT_EQ(socketpair(AF_UNIX, SOCK_DGRAM, 0, fds), 0) << std::strerror(errno); }
    ~SocketPair()
    {
        close(fds[0]);
        close(fds[1]);
    }

    int fds[2] = {-1, -1};
};

struct can_frame rawFrame(canid_t id, std::initializer_list<uint8_t> bytes)
{
    struct can_frame raw;
    std::memset(&raw, 0, sizeof(raw));
    raw.can_id = id;
    raw.can_dlc = static_cast<uint8_t>(bytes.size());
    std::copy(bytes.begin(), bytes.end(), raw.data);
    return raw;
}

} // namespace

TEST(CanReceive, ReturnsFrameAndKernelTimestamp)
{
    SocketPair sp;
    ASSERT_TRUE(CanChannelProvider::enableKernelTimestamps(sp.fds[1])) << std::strerror(errno);

    auto sent = rawFrame(0x123, {1, 2, 3, 4, 5, 6, 7, 8});
    auto before = std::chrono::system_clock::now();
    ASSERT_EQ(send(sp.fds[0], &sent, sizeof(sent), 0), static_cast<ssize_t>(sizeof(sent)));

    CanFrame frame{};
    std::optional<std::chrono::system_clock::time_point> kernelTime;
    auto result = CanChannelProvider::receive(sp.fds[1], frame, kernelTime);
    auto after = std::chrono::system_clock::now();

    ASSERT_EQ(result, CanChannelProvider::ReceiveResult::Frame);
    EXPECT_EQ(frame.id, 0x123u);
    EXPECT_EQ(frame.dlc, 8u);
    EXPECT_EQ(std::memcmp(frame.data, sent.data, 8), 0);
    ASSERT_TRUE(kernelTime.has_value());
    // The kernel clock is coarser than ours, so allow a little slack either side.
    EXPECT_GE(*kernelTime, before - 10ms);
    EXPECT_LE(*kernelTime, after + 10ms);
}

TEST(CanReceive, MasksIdFlags)
{
    SocketPair sp;

    auto sent = rawFrame(0x18FEF100 | CAN_EFF_FLAG, {0xAA});
    ASSERT_EQ(send(sp.fds[0], &sent, sizeof(sent), 0), static_cast<ssize_t>(sizeof(sent)));

    CanFrame frame{};
    std::optional<std::chrono::system_clock::time_point> kernelTime;

    ASSERT_EQ(CanChannelProvider::receive(sp.fds[1], frame, kernelTime), CanChannelProvider::ReceiveResult::Frame);
    EXPECT_EQ(frame.id, 0x18FEF100u);
    EXPECT_EQ(frame.dlc, 1u);
    EXPECT_EQ(frame.data[0], 0xAA);
}

TEST(CanReceive, WithoutTimestampsGivesNullopt)
{
    SocketPair sp;

    auto sent = rawFrame(0x100, {1, 2, 3, 4});
    ASSERT_EQ(send(sp.fds[0], &sent, sizeof(sent), 0), static_cast<ssize_t>(sizeof(sent)));

    CanFrame frame{};
    std::optional<std::chrono::system_clock::time_point> kernelTime = std::chrono::system_clock::now();

    ASSERT_EQ(CanChannelProvider::receive(sp.fds[1], frame, kernelTime), CanChannelProvider::ReceiveResult::Frame);
    EXPECT_FALSE(kernelTime.has_value());
}

TEST(CanReceive, ShortReadIsRetried)
{
    SocketPair sp;

    const uint8_t runt[4] = {1, 2, 3, 4};
    ASSERT_EQ(send(sp.fds[0], runt, sizeof(runt), 0), static_cast<ssize_t>(sizeof(runt)));

    CanFrame frame{};
    std::optional<std::chrono::system_clock::time_point> kernelTime;

    EXPECT_EQ(CanChannelProvider::receive(sp.fds[1], frame, kernelTime), CanChannelProvider::ReceiveResult::Retry);
}

TEST(CanReceive, NothingToReadIsRetried)
{
    SocketPair sp;

    CanFrame frame{};
    std::optional<std::chrono::system_clock::time_point> kernelTime;

    // The same receive timeout openDevice() sets, so readLoop() can check running_.
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 10 * 1000;
    ASSERT_EQ(setsockopt(sp.fds[1], SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), 0);

    EXPECT_EQ(CanChannelProvider::receive(sp.fds[1], frame, kernelTime), CanChannelProvider::ReceiveResult::Retry);
}

TEST(CanReceive, BadSocketIsAnError)
{
    CanFrame frame{};
    std::optional<std::chrono::system_clock::time_point> kernelTime;

    EXPECT_EQ(CanChannelProvider::receive(-1, frame, kernelTime), CanChannelProvider::ReceiveResult::Error);
}

// =============================================================================
// Real CAN socket (vcan0)
// =============================================================================
//
// These run only where a vcan0 interface is up, and skip otherwise (CI has none). To create one:
//   sudo modprobe vcan
//   sudo ip link add dev vcan0 type vcan
//   sudo ip link set up vcan0

namespace
{

constexpr const char* kVcan = "vcan0";

// A CAN_RAW socket bound to kVcan, or -1 if there isn't one.
int openVcan()
{
    unsigned index = if_nametoindex(kVcan);
    if (index == 0)
    {
        return -1;
    }

    int sock = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (sock < 0)
    {
        return -1;
    }

    struct sockaddr_can addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.can_family = AF_CAN;
    addr.can_ifindex = static_cast<int>(index);
    if (bind(sock, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0)
    {
        close(sock);
        return -1;
    }

    return sock;
}

struct VcanSocket
{
    VcanSocket()
        : fd(openVcan())
    {
    }
    ~VcanSocket()
    {
        if (fd >= 0)
        {
            close(fd);
        }
    }

    int fd;
};

} // namespace

TEST(CanVcan, ReceiveHasKernelTimestamp)
{
    VcanSocket tx;
    VcanSocket rx;
    if (tx.fd < 0 || rx.fd < 0)
    {
        GTEST_SKIP() << kVcan << " not available";
    }
    ASSERT_TRUE(CanChannelProvider::enableKernelTimestamps(rx.fd)) << std::strerror(errno);

    struct timeval tv;
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    ASSERT_EQ(setsockopt(rx.fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), 0);

    auto sent = rawFrame(0x7AB, {9, 8, 7, 6, 5, 4, 3, 2});
    auto before = std::chrono::system_clock::now();
    ASSERT_EQ(write(tx.fd, &sent, sizeof(sent)), static_cast<ssize_t>(sizeof(sent))) << std::strerror(errno);

    CanFrame frame{};
    std::optional<std::chrono::system_clock::time_point> kernelTime;
    auto result = CanChannelProvider::receive(rx.fd, frame, kernelTime);
    auto after = std::chrono::system_clock::now();

    ASSERT_EQ(result, CanChannelProvider::ReceiveResult::Frame);
    EXPECT_EQ(frame.id, 0x7ABu);
    EXPECT_EQ(frame.dlc, 8u);
    EXPECT_EQ(std::memcmp(frame.data, sent.data, 8), 0);
    ASSERT_TRUE(kernelTime.has_value()) << "CAN_RAW socket returned no SO_TIMESTAMPNS control message";
    EXPECT_GE(*kernelTime, before - 10ms);
    EXPECT_LE(*kernelTime, after + 10ms);
}

// The whole path: the provider's own read thread receives a frame from the bus and sets every
// channel from it with one sample time, taken between sending and seeing the value.
TEST(CanVcan, ProviderStampsFrameEndToEnd)
{
    VcanSocket tx;
    if (tx.fd < 0)
    {
        GTEST_SKIP() << kVcan << " not available";
    }

    json msg = {
        {"id", 0x7AC},
        {"timeoutMs", 5000},
        {"channels",
         {{{"name", "VLat"}, {"bitpos", 7}, {"length", 16}}, {{"name", "VLon"}, {"bitpos", 23}, {"length", 16}}}}};
    CanChannelProvider provider({{"interface", kVcan}, {"messages", {msg}}});
    auto* lat = provider.getChannel("VLat");
    auto* lon = provider.getChannel("VLon");
    ASSERT_NE(lat, nullptr);
    ASSERT_NE(lon, nullptr);

    auto sent = rawFrame(0x7AC, {0x01, 0x02, 0x03, 0x04, 0, 0, 0, 0});
    auto before = Clock::now();
    ASSERT_EQ(write(tx.fd, &sent, sizeof(sent)), static_cast<ssize_t>(sizeof(sent))) << std::strerror(errno);

    std::optional<std::array<data::Sample, 2>> r;
    auto deadline = Clock::now() + 2s;
    while (!r && Clock::now() < deadline)
    {
        std::this_thread::sleep_for(1ms);
        r = data::readConsistent<2>({lat, lon});
    }
    auto after = Clock::now();

    ASSERT_TRUE(r.has_value()) << "provider never set both channels from one frame";
    EXPECT_DOUBLE_EQ((*r)[0].value, 0x0102);
    EXPECT_DOUBLE_EQ((*r)[1].value, 0x0304);
    EXPECT_GE((*r)[0].time, before);
    EXPECT_LE((*r)[0].time, after);
}
