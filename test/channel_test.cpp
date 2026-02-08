#include <gtest/gtest.h>

#include "data/channel.h"
#include "data/channel_manager.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>

using namespace data;
using namespace std::chrono_literals;

// Test fixture for TimeoutChannel tests
class TimeoutChannelTest : public ::testing::Test
{
protected:
    static constexpr int kDefaultTimeoutMs = 100;
};

// =============================================================================
// Channel property tests
// =============================================================================

TEST(ChannelTest, TimeoutChannelStoresNameUnitAndDigits)
{
    TimeoutChannel channel("rpm", "RPM", 500, 0);

    EXPECT_EQ(channel.name(), "rpm");
    EXPECT_EQ(channel.units(), "RPM");
    EXPECT_EQ(channel.digits(), 0u);
}

TEST(ChannelTest, TimeoutChannelWithDifferentDigits)
{
    TimeoutChannel channel("temperature", "°C", 500, 2);

    EXPECT_EQ(channel.name(), "temperature");
    EXPECT_EQ(channel.units(), "°C");
    EXPECT_EQ(channel.digits(), 2u);
}

TEST(ChannelTest, TimeoutChannelWithEmptyUnit)
{
    TimeoutChannel channel("ratio", "", 500, 3);

    EXPECT_EQ(channel.name(), "ratio");
    EXPECT_EQ(channel.units(), "");
    EXPECT_EQ(channel.digits(), 3u);
}

// =============================================================================
// TimeoutChannel value tests
// =============================================================================

TEST_F(TimeoutChannelTest, InitialValueIsNullopt)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);

    EXPECT_FALSE(channel.get().has_value());
}

TEST_F(TimeoutChannelTest, SetValueIsRetrievable)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);

    channel.set(42.5);

    ASSERT_TRUE(channel.get().has_value());
    EXPECT_DOUBLE_EQ(channel.get().value(), 42.5);
}

TEST_F(TimeoutChannelTest, SetUpdatesValue)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);

    channel.set(10.0);
    EXPECT_DOUBLE_EQ(channel.get().value(), 10.0);

    channel.set(20.0);
    EXPECT_DOUBLE_EQ(channel.get().value(), 20.0);

    channel.set(-5.5);
    EXPECT_DOUBLE_EQ(channel.get().value(), -5.5);
}

TEST_F(TimeoutChannelTest, ValueExpiresAfterTimeout)
{
    constexpr int shortTimeoutMs = 50;
    TimeoutChannel channel("test", "unit", shortTimeoutMs, 0);

    channel.set(100.0);
    ASSERT_TRUE(channel.get().has_value());

    std::this_thread::sleep_for(std::chrono::milliseconds(shortTimeoutMs + 20));

    EXPECT_FALSE(channel.get().has_value());
}

TEST_F(TimeoutChannelTest, SetRefreshesTimeout)
{
    constexpr int shortTimeoutMs = 50;
    TimeoutChannel channel("test", "unit", shortTimeoutMs, 0);

    channel.set(1.0);

    // Wait for half the timeout
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    ASSERT_TRUE(channel.get().has_value());

    // Refresh by setting again
    channel.set(2.0);

    // Wait another 30ms (total 60ms from last set, but timeout was refreshed)
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    EXPECT_TRUE(channel.get().has_value());
    EXPECT_DOUBLE_EQ(channel.get().value(), 2.0);
}

TEST_F(TimeoutChannelTest, ZeroValueIsValid)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);

    channel.set(0.0);

    ASSERT_TRUE(channel.get().has_value());
    EXPECT_DOUBLE_EQ(channel.get().value(), 0.0);
}

TEST_F(TimeoutChannelTest, NegativeValueIsValid)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);

    channel.set(-273.15);

    ASSERT_TRUE(channel.get().has_value());
    EXPECT_DOUBLE_EQ(channel.get().value(), -273.15);
}

// =============================================================================
// TimeoutChannel thread safety tests
// =============================================================================

TEST_F(TimeoutChannelTest, ConcurrentReadsAndWrites)
{
    TimeoutChannel channel("test", "unit", 1000, 0);
    std::atomic<bool> stop{false};
    std::atomic<int> writeCount{0};
    std::atomic<int> readCount{0};

    // Writer thread
    std::thread writer(
        [&]()
        {
            double value = 0.0;
            while (!stop.load())
            {
                channel.set(value);
                value += 1.0;
                writeCount++;
            }
        });

    // Reader threads
    std::vector<std::thread> readers;
    for (int i = 0; i < 3; ++i)
    {
        readers.emplace_back(
            [&]()
            {
                while (!stop.load())
                {
                    auto val = channel.get();
                    if (val.has_value())
                    {
                        // Value should be non-negative (all writes are >= 0)
                        EXPECT_GE(val.value(), 0.0);
                    }
                    readCount++;
                }
            });
    }

    // Run for 100ms
    std::this_thread::sleep_for(100ms);
    stop.store(true);

    writer.join();
    for (auto& reader : readers)
    {
        reader.join();
    }

    // Verify substantial work was done
    EXPECT_GT(writeCount.load(), 100);
    EXPECT_GT(readCount.load(), 100);
}

// =============================================================================
// ChannelProviderBase tests
// =============================================================================

// Concrete implementation for testing
class TestChannelProvider : public ChannelProviderBase
{
public:
    TimeoutChannel* addChannel(const std::string& name, const std::string& unit, int timeoutMs, size_t digits)
    {
        auto channel = std::make_unique<TimeoutChannel>(name, unit, timeoutMs, digits);
        TimeoutChannel* ptr = channel.get();
        channels_.push_back(std::move(channel));
        return ptr;
    }
};

TEST(ChannelProviderBaseTest, EmptyProviderReturnsNullptr)
{
    TestChannelProvider provider;

    EXPECT_EQ(provider.getChannel("nonexistent"), nullptr);
}

TEST(ChannelProviderBaseTest, EmptyProviderReturnsEmptyChannelList)
{
    TestChannelProvider provider;

    EXPECT_TRUE(provider.getChannels().empty());
}

TEST(ChannelProviderBaseTest, GetChannelByName)
{
    TestChannelProvider provider;
    auto* ch = provider.addChannel("speed", "km/h", 500, 1);

    EXPECT_EQ(provider.getChannel("speed"), ch);
}

TEST(ChannelProviderBaseTest, GetChannelReturnsNullForUnknownName)
{
    TestChannelProvider provider;
    provider.addChannel("speed", "km/h", 500, 1);

    EXPECT_EQ(provider.getChannel("rpm"), nullptr);
}

TEST(ChannelProviderBaseTest, GetChannelsReturnsAllChannels)
{
    TestChannelProvider provider;
    auto* ch1 = provider.addChannel("speed", "km/h", 500, 1);
    auto* ch2 = provider.addChannel("rpm", "RPM", 500, 0);
    auto* ch3 = provider.addChannel("temp", "°C", 500, 1);

    auto channels = provider.getChannels();

    EXPECT_EQ(channels.size(), 3u);
    EXPECT_NE(std::find(channels.begin(), channels.end(), ch1), channels.end());
    EXPECT_NE(std::find(channels.begin(), channels.end(), ch2), channels.end());
    EXPECT_NE(std::find(channels.begin(), channels.end(), ch3), channels.end());
}

TEST(ChannelProviderBaseTest, ChannelPointerRemainsValidAfterAddingMore)
{
    TestChannelProvider provider;
    auto* ch1 = provider.addChannel("speed", "km/h", 500, 1);
    ch1->set(100.0);

    // Add more channels (might cause vector reallocation)
    for (int i = 0; i < 100; ++i)
    {
        provider.addChannel("channel" + std::to_string(i), "unit", 500, 0);
    }

    // Original pointer should still be valid
    EXPECT_EQ(provider.getChannel("speed"), ch1);
    ASSERT_TRUE(ch1->get().has_value());
    EXPECT_DOUBLE_EQ(ch1->get().value(), 100.0);
}

// =============================================================================
// ChannelManager tests
// =============================================================================

TEST(ChannelManagerTest, EmptyManagerReturnsNullptr)
{
    ChannelManager manager;

    EXPECT_EQ(manager.getChannel("anything"), nullptr);
}

TEST(ChannelManagerTest, EmptyManagerReturnsEmptyChannelList)
{
    ChannelManager manager;

    EXPECT_TRUE(manager.getChannels().empty());
}

TEST(ChannelManagerTest, FindsChannelFromSingleProvider)
{
    ChannelManager manager;

    auto provider = std::make_unique<TestChannelProvider>();
    auto* ch = provider->addChannel("speed", "km/h", 500, 1);
    manager.add(std::move(provider));

    EXPECT_EQ(manager.getChannel("speed"), ch);
}

TEST(ChannelManagerTest, FindsChannelsFromMultipleProviders)
{
    ChannelManager manager;

    auto provider1 = std::make_unique<TestChannelProvider>();
    auto* ch1 = provider1->addChannel("speed", "km/h", 500, 1);
    manager.add(std::move(provider1));

    auto provider2 = std::make_unique<TestChannelProvider>();
    auto* ch2 = provider2->addChannel("rpm", "RPM", 500, 0);
    manager.add(std::move(provider2));

    EXPECT_EQ(manager.getChannel("speed"), ch1);
    EXPECT_EQ(manager.getChannel("rpm"), ch2);
}

TEST(ChannelManagerTest, ReturnsNullptrForUnknownChannel)
{
    ChannelManager manager;

    auto provider = std::make_unique<TestChannelProvider>();
    provider->addChannel("speed", "km/h", 500, 1);
    manager.add(std::move(provider));

    EXPECT_EQ(manager.getChannel("nonexistent"), nullptr);
}

TEST(ChannelManagerTest, GetChannelsAggregatesFromAllProviders)
{
    ChannelManager manager;

    auto provider1 = std::make_unique<TestChannelProvider>();
    auto* ch1 = provider1->addChannel("speed", "km/h", 500, 1);
    auto* ch2 = provider1->addChannel("rpm", "RPM", 500, 0);
    manager.add(std::move(provider1));

    auto provider2 = std::make_unique<TestChannelProvider>();
    auto* ch3 = provider2->addChannel("temp", "°C", 500, 1);
    manager.add(std::move(provider2));

    auto channels = manager.getChannels();

    EXPECT_EQ(channels.size(), 3u);
    EXPECT_NE(std::find(channels.begin(), channels.end(), ch1), channels.end());
    EXPECT_NE(std::find(channels.begin(), channels.end(), ch2), channels.end());
    EXPECT_NE(std::find(channels.begin(), channels.end(), ch3), channels.end());
}

TEST(ChannelManagerTest, FirstProviderTakesPrecedenceForDuplicateNames)
{
    ChannelManager manager;

    auto provider1 = std::make_unique<TestChannelProvider>();
    auto* ch1 = provider1->addChannel("speed", "km/h", 500, 1);
    manager.add(std::move(provider1));

    auto provider2 = std::make_unique<TestChannelProvider>();
    auto* ch2 = provider2->addChannel("speed", "mph", 500, 1); // Same name, different unit
    manager.add(std::move(provider2));

    // First provider should win
    EXPECT_EQ(manager.getChannel("speed"), ch1);
    EXPECT_NE(manager.getChannel("speed"), ch2);
}

TEST(ChannelManagerTest, ChannelValuesAreAccessibleThroughManager)
{
    ChannelManager manager;

    auto provider = std::make_unique<TestChannelProvider>();
    auto* speedChannel = provider->addChannel("speed", "km/h", 500, 1);
    speedChannel->set(120.5);
    manager.add(std::move(provider));

    Channel* ch = manager.getChannel("speed");
    ASSERT_NE(ch, nullptr);
    ASSERT_TRUE(ch->get().has_value());
    EXPECT_DOUBLE_EQ(ch->get().value(), 120.5);
}

TEST(ChannelManagerTest, EmptyProviderDoesNotAffectOthers)
{
    ChannelManager manager;

    // Add empty provider first
    manager.add(std::make_unique<TestChannelProvider>());

    // Add provider with channel
    auto provider = std::make_unique<TestChannelProvider>();
    auto* ch = provider->addChannel("speed", "km/h", 500, 1);
    manager.add(std::move(provider));

    // Add another empty provider
    manager.add(std::make_unique<TestChannelProvider>());

    EXPECT_EQ(manager.getChannel("speed"), ch);
    EXPECT_EQ(manager.getChannels().size(), 1u);
}

// =============================================================================
// Edge case tests
// =============================================================================

TEST(ChannelEdgeCaseTest, VeryLargeValue)
{
    TimeoutChannel channel("test", "unit", 500, 0);

    channel.set(1e308);

    ASSERT_TRUE(channel.get().has_value());
    EXPECT_DOUBLE_EQ(channel.get().value(), 1e308);
}

TEST(ChannelEdgeCaseTest, VerySmallValue)
{
    TimeoutChannel channel("test", "unit", 500, 0);

    channel.set(1e-308);

    ASSERT_TRUE(channel.get().has_value());
    EXPECT_DOUBLE_EQ(channel.get().value(), 1e-308);
}

TEST(ChannelEdgeCaseTest, SpecialFloatValues)
{
    TimeoutChannel channel("test", "unit", 500, 0);

    channel.set(std::numeric_limits<double>::infinity());
    ASSERT_TRUE(channel.get().has_value());
    EXPECT_TRUE(std::isinf(channel.get().value()));

    channel.set(-std::numeric_limits<double>::infinity());
    ASSERT_TRUE(channel.get().has_value());
    EXPECT_TRUE(std::isinf(channel.get().value()));
    EXPECT_LT(channel.get().value(), 0);
}

TEST(ChannelEdgeCaseTest, ChannelWithLongName)
{
    std::string longName(1000, 'a');
    TimeoutChannel channel(longName, "unit", 500, 0);

    EXPECT_EQ(channel.name(), longName);
}

TEST(ChannelEdgeCaseTest, ChannelWithUnicodeInUnit)
{
    TimeoutChannel channel("temp", "°C", 500, 1);

    EXPECT_EQ(channel.units(), "°C");
}

TEST(ChannelEdgeCaseTest, VeryShortTimeout)
{
    TimeoutChannel channel("test", "unit", 1, 0);

    channel.set(42.0);

    // Value might already be expired
    std::this_thread::sleep_for(5ms);
    EXPECT_FALSE(channel.get().has_value());
}

TEST(ChannelEdgeCaseTest, VeryLongTimeout)
{
    TimeoutChannel channel("test", "unit", 60000, 0); // 1 minute

    channel.set(42.0);
    std::this_thread::sleep_for(100ms);

    EXPECT_TRUE(channel.get().has_value());
}
