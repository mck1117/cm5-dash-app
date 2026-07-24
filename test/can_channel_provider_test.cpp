#include <gtest/gtest.h>

#include "io/can.h"
#include "io/can_channel_provider.h"

#include <nlohmann/json.hpp>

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
