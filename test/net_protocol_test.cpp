#include <gtest/gtest.h>

#include "net/protocol.h"
#include "test_helpers.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <string>

using namespace net;

namespace
{

std::vector<ChannelMeta> sampleChannels(size_t count)
{
    std::vector<ChannelMeta> channels;
    for (size_t i = 0; i < count; ++i)
    {
        channels.push_back(ChannelMeta{"channel." + std::to_string(i), "unit", i % 4});
    }
    return channels;
}

// Reassembles every slice of a split metadata set back into one channel list.
std::vector<ChannelMeta> reassemble(const std::vector<Payload>& payloads)
{
    std::vector<ChannelMeta> channels;

    for (const Payload& payload : payloads)
    {
        const auto frame = decode(payload.data(), payload.size());
        EXPECT_TRUE(frame.has_value());
        const auto* metadata = std::get_if<MetadataFrame>(&frame.value());
        EXPECT_NE(metadata, nullptr);

        channels.resize(metadata->count);
        for (size_t i = 0; i < metadata->channels.size(); ++i)
        {
            channels[metadata->index + i] = metadata->channels[i];
        }
    }

    return channels;
}

} // namespace

TEST(NetProtocolTest, DescribeCarriesNameUnitAndDigits)
{
    TestChannelProvider provider;
    provider.addChannel("RPM", "rpm", 500, 0);
    provider.addChannel("OilPress", "bar", 500, 2);

    const auto described = describe(provider.getChannels());

    ASSERT_EQ(described.size(), 2u);
    EXPECT_EQ(described[0], (ChannelMeta{"RPM", "rpm", 0}));
    EXPECT_EQ(described[1], (ChannelMeta{"OilPress", "bar", 2}));
}

TEST(NetProtocolTest, EpochChangesWithAnyPartOfTheChannelList)
{
    const auto base = sampleChannels(3);

    auto renamed = base;
    renamed[1].name = "other";

    auto reunited = base;
    reunited[1].unit = "kPa";

    auto rounded = base;
    rounded[1].digits += 1;

    auto reordered = base;
    std::swap(reordered[0], reordered[2]);

    auto shortened = base;
    shortened.pop_back();

    EXPECT_EQ(epochOf(base), epochOf(sampleChannels(3)));
    EXPECT_NE(epochOf(base), epochOf(renamed));
    EXPECT_NE(epochOf(base), epochOf(reunited));
    EXPECT_NE(epochOf(base), epochOf(rounded));
    EXPECT_NE(epochOf(base), epochOf(reordered));
    EXPECT_NE(epochOf(base), epochOf(shortened));
}

// The separator between fields matters: without it {"ab", ""} and {"a", "b"} hash the same.
TEST(NetProtocolTest, EpochSeparatesNameFromUnit)
{
    const std::vector<ChannelMeta> first = {{"ab", "", 0}};
    const std::vector<ChannelMeta> second = {{"a", "b", 0}};

    EXPECT_NE(epochOf(first), epochOf(second));
}

TEST(NetProtocolTest, MetadataRoundTrips)
{
    const auto channels = sampleChannels(4);
    const auto payloads = encodeMetadata(channels, 1234, epochOf(channels));

    ASSERT_EQ(payloads.size(), 1u);
    EXPECT_EQ(reassemble(payloads), channels);
}

TEST(NetProtocolTest, MetadataSplitsToStayUnderMaxPayload)
{
    const auto channels = sampleChannels(200);
    const auto payloads = encodeMetadata(channels, 1234, epochOf(channels), kDefaultMaxPayload);

    EXPECT_GT(payloads.size(), 1u);
    for (const Payload& payload : payloads)
    {
        EXPECT_LE(payload.size(), kDefaultMaxPayload);
    }

    EXPECT_EQ(reassemble(payloads), channels);
}

// A single channel whose name alone blows the budget can't be split any further, so the encoder
// has to emit it oversized rather than loop forever trying to shrink it.
TEST(NetProtocolTest, MetadataEmitsOversizeFrameRatherThanSpinning)
{
    const std::vector<ChannelMeta> channels = {{std::string(4000, 'x'), "", 0}};
    const auto payloads = encodeMetadata(channels, 1, epochOf(channels));

    ASSERT_EQ(payloads.size(), 1u);
    EXPECT_GT(payloads.front().size(), kDefaultMaxPayload);
    EXPECT_EQ(reassemble(payloads), channels);
}

TEST(NetProtocolTest, EmptyChannelListStillProducesAFrame)
{
    const auto payloads = encodeMetadata({}, 7, epochOf({}));

    ASSERT_EQ(payloads.size(), 1u);
    const auto frame = decode(payloads.front().data(), payloads.front().size());
    ASSERT_TRUE(frame.has_value());
    const auto* metadata = std::get_if<MetadataFrame>(&frame.value());
    ASSERT_NE(metadata, nullptr);
    EXPECT_EQ(metadata->count, 0u);
    EXPECT_EQ(metadata->boot, 7u);
}

TEST(NetProtocolTest, DataRoundTripsIncludingAbsentValues)
{
    const std::vector<std::optional<double>> values = {1.5, std::nullopt, -273.15, 0.0};
    const auto payloads = encodeData(values, 11, 22, 33, 44);

    ASSERT_EQ(payloads.size(), 1u);

    const auto frame = decode(payloads.front().data(), payloads.front().size());
    ASSERT_TRUE(frame.has_value());
    const auto* data = std::get_if<DataFrame>(&frame.value());
    ASSERT_NE(data, nullptr);

    EXPECT_EQ(data->boot, 11u);
    EXPECT_EQ(data->epoch, 22u);
    EXPECT_EQ(data->seq, 33u);
    EXPECT_EQ(data->micros, 44u);
    EXPECT_EQ(data->index, 0u);
    ASSERT_EQ(data->values.size(), values.size());

    for (size_t i = 0; i < values.size(); ++i)
    {
        ASSERT_EQ(data->values[i].has_value(), values[i].has_value()) << "value " << i;
        if (values[i])
        {
            EXPECT_DOUBLE_EQ(*data->values[i], *values[i]) << "value " << i;
        }
    }
}

TEST(NetProtocolTest, DataSplitsToStayUnderMaxPayloadAndKeepsIndices)
{
    std::vector<std::optional<double>> values;
    for (size_t i = 0; i < 500; ++i)
    {
        values.push_back(static_cast<double>(i));
    }

    const auto payloads = encodeData(values, 1, 2, 3, 4, kDefaultMaxPayload);
    EXPECT_GT(payloads.size(), 1u);

    std::vector<std::optional<double>> received(values.size());
    for (const Payload& payload : payloads)
    {
        EXPECT_LE(payload.size(), kDefaultMaxPayload);

        const auto frame = decode(payload.data(), payload.size());
        ASSERT_TRUE(frame.has_value());
        const auto* data = std::get_if<DataFrame>(&frame.value());
        ASSERT_NE(data, nullptr);
        EXPECT_EQ(data->seq, 3u); // every slice of one sample shares its sequence number

        for (size_t i = 0; i < data->values.size(); ++i)
        {
            received[data->index + i] = data->values[i];
        }
    }

    for (size_t i = 0; i < values.size(); ++i)
    {
        ASSERT_TRUE(received[i].has_value()) << "value " << i;
        EXPECT_DOUBLE_EQ(*received[i], static_cast<double>(i));
    }
}

// The port is a broadcast port: anything at all can turn up on it.
TEST(NetProtocolTest, DecodeRejectsJunkWithoutThrowing)
{
    const std::string junk = "this is not a frame";
    EXPECT_FALSE(decode(reinterpret_cast<const uint8_t*>(junk.data()), junk.size()).has_value());

    const auto payloads = encodeData({1.0}, 1, 2, 3, 4);
    ASSERT_EQ(payloads.size(), 1u);

    // Truncated mid-frame.
    EXPECT_FALSE(decode(payloads.front().data(), payloads.front().size() / 2).has_value());

    // Empty datagram.
    const uint8_t nothing = 0;
    EXPECT_FALSE(decode(&nothing, 0).has_value());
}

// Hand-built rather than encoded, so this pins the key names as well as the version check: a
// frame written by anything other than this build has to be recognisable, or rejected outright.
TEST(NetProtocolTest, DecodeChecksTheVersionAndTheKeyNames)
{
    nlohmann::json frame;
    frame["t"] = "d";
    frame["b"] = 11;
    frame["e"] = 22;
    frame["s"] = 33;
    frame["us"] = 44;
    frame["i"] = 0;
    frame["val"] = nlohmann::json::array({1.5, nullptr});

    frame["v"] = kProtocolVersion;
    const auto current = nlohmann::json::to_msgpack(frame);
    const auto decoded = decode(current.data(), current.size());
    ASSERT_TRUE(decoded.has_value());

    const auto* data = std::get_if<DataFrame>(&decoded.value());
    ASSERT_NE(data, nullptr);
    EXPECT_EQ(data->seq, 33u);
    ASSERT_EQ(data->values.size(), 2u);
    EXPECT_DOUBLE_EQ(data->values[0].value(), 1.5);
    EXPECT_FALSE(data->values[1].has_value());

    frame["v"] = kProtocolVersion + 1;
    const auto future = nlohmann::json::to_msgpack(frame);
    EXPECT_FALSE(decode(future.data(), future.size()).has_value());
}
