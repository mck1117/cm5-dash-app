#include <gtest/gtest.h>

#include "data/channel.h"
#include "data/channel_manager.h"
#include "test_helpers.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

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
// Sample and arrival times
// =============================================================================

TEST_F(TimeoutChannelTest, SampleIsNulloptBeforeSet)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);

    EXPECT_FALSE(channel.sample().has_value());
}

TEST_F(TimeoutChannelTest, SetWithoutTimesStampsNow)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);

    auto before = Clock::now();
    channel.set(7.0);
    auto after = Clock::now();

    auto s = channel.sample();
    ASSERT_TRUE(s.has_value());
    EXPECT_DOUBLE_EQ(s->value, 7.0);
    EXPECT_GE(s->time, before);
    EXPECT_LE(s->time, after);
}

TEST_F(TimeoutChannelTest, SampleReportsSampleTimeNotArrivalTime)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);
    auto now = Clock::now();
    auto sampleTime = now - 250ms;

    channel.set(3.0, sampleTime, now);

    auto s = channel.sample();
    ASSERT_TRUE(s.has_value());
    EXPECT_DOUBLE_EQ(s->value, 3.0);
    EXPECT_EQ(s->time, sampleTime);
}

TEST_F(TimeoutChannelTest, GetMatchesSampleValue)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);
    auto now = Clock::now();

    channel.set(12.5, now - 1h, now);

    ASSERT_TRUE(channel.get().has_value());
    EXPECT_DOUBLE_EQ(channel.get().value(), channel.sample()->value);
}

// Replay: the sample time is on the CSV's timeline, which may be far from the real clock in
// either direction. Expiry must follow the arrival time regardless.
TEST_F(TimeoutChannelTest, SampleTimeFarInPastDoesNotExpire)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);
    auto now = Clock::now();
    auto ancient = Clock::time_point{} + 1s;

    channel.set(1.0, ancient, now);

    auto s = channel.sample();
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(s->time, ancient);
}

TEST_F(TimeoutChannelTest, SampleTimeFarInFutureStillExpires)
{
    constexpr int shortTimeoutMs = 50;
    TimeoutChannel channel("test", "unit", shortTimeoutMs, 0);
    auto now = Clock::now();

    channel.set(1.0, now + 24h, now);
    ASSERT_TRUE(channel.sample().has_value());

    std::this_thread::sleep_for(std::chrono::milliseconds(shortTimeoutMs + 20));

    EXPECT_FALSE(channel.sample().has_value());
    EXPECT_FALSE(channel.get().has_value());
}

TEST_F(TimeoutChannelTest, ExpiryFollowsArrivalTime)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);
    auto now = Clock::now();

    // Arrived longer ago than the timeout: already expired, though the sample time is now.
    channel.set(1.0, now, now - std::chrono::milliseconds(kDefaultTimeoutMs) - 10ms);
    EXPECT_FALSE(channel.sample().has_value());

    // Arrived just now: live, though the sample time is long past the timeout.
    channel.set(2.0, now - 1h, now);
    ASSERT_TRUE(channel.sample().has_value());
    EXPECT_DOUBLE_EQ(channel.sample()->value, 2.0);
}

TEST_F(TimeoutChannelTest, ClearRemovesSample)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);
    auto now = Clock::now();

    channel.set(5.0, now, now);
    ASSERT_TRUE(channel.sample().has_value());

    channel.clear();

    EXPECT_FALSE(channel.sample().has_value());
    EXPECT_FALSE(channel.get().has_value());
}

TEST_F(TimeoutChannelTest, SetAfterClearRestoresSample)
{
    TimeoutChannel channel("test", "unit", kDefaultTimeoutMs, 0);
    auto now = Clock::now();

    channel.set(5.0, now, now);
    channel.clear();
    channel.set(6.0, now + 1ms, now + 1ms);

    auto s = channel.sample();
    ASSERT_TRUE(s.has_value());
    EXPECT_DOUBLE_EQ(s->value, 6.0);
    EXPECT_EQ(s->time, now + 1ms);
}

// =============================================================================
// ReplayClock
// =============================================================================

namespace
{
const Clock::time_point kT0 = Clock::time_point{} + 1h;
} // namespace

TEST(ReplayClockTest, NowIsSteadyClockWithoutReplayClock)
{
    auto before = Clock::now();
    auto now = data::now();
    auto after = Clock::now();

    EXPECT_GE(now, before);
    EXPECT_LE(now, after);
}

TEST(ReplayClockTest, OverridesNowWhileItExists)
{
    const auto t = Clock::time_point{} + 10h;
    {
        ReplayClock clock(t);
        EXPECT_EQ(data::now(), t);

        clock.set(t + 5s);
        EXPECT_EQ(data::now(), t + 5s);

        clock.advance(250ms);
        EXPECT_EQ(data::now(), t + 5250ms);
    }

    // Back to the real clock once it's gone
    auto before = Clock::now();
    EXPECT_GE(data::now(), before);
}

TEST(ReplayClockTest, SetWithoutTimesUsesReplayTime)
{
    TimeoutChannel channel("test", "unit", 100, 0);
    ReplayClock clock(kT0);

    channel.set(1.0);

    ASSERT_TRUE(channel.sample().has_value());
    EXPECT_EQ(channel.sample()->time, kT0);
}

// Expiry happens on replay time: exactly at the timeout, however much or little real time passes.
TEST(ReplayClockTest, ExpiryFollowsReplayTime)
{
    TimeoutChannel channel("test", "unit", 100, 0);
    ReplayClock clock(kT0);

    channel.set(1.0);

    clock.advance(100ms);
    EXPECT_TRUE(channel.sample().has_value()) << "still live at exactly the timeout";

    clock.advance(1ns);
    EXPECT_FALSE(channel.sample().has_value());
}

TEST(ReplayClockTest, RealTimePassingDoesNotExpire)
{
    TimeoutChannel channel("test", "unit", 1, 0);
    ReplayClock clock(kT0);

    channel.set(1.0);
    std::this_thread::sleep_for(5ms);

    EXPECT_TRUE(channel.sample().has_value());
}

// =============================================================================
// readConsistent
// =============================================================================

namespace
{

// Returns a scripted sequence of samples, one per sample() call, then repeats the last.
class ScriptedChannel : public Channel
{
public:
    explicit ScriptedChannel(std::vector<std::optional<Sample>> script)
        : Channel("scripted", "", 0)
        , script_(std::move(script))
    {
    }

    std::optional<Sample> sample() const override
    {
        size_t i = std::min(reads_, script_.size() - 1);
        ++reads_;
        return script_[i];
    }

    size_t reads() const { return reads_; }

private:
    std::vector<std::optional<Sample>> script_;
    mutable size_t reads_ = 0;
};

} // namespace

TEST(ReadConsistentTest, SingleChannel)
{
    TimeoutChannel a("a", "", 60000, 0);
    a.set(1.0, kT0, Clock::now());

    auto r = readConsistent<1>({&a});

    ASSERT_TRUE(r.has_value());
    EXPECT_DOUBLE_EQ((*r)[0].value, 1.0);
    EXPECT_EQ((*r)[0].time, kT0);
}

TEST(ReadConsistentTest, MatchingSampleTimes)
{
    TimeoutChannel lat("lat", "", 60000, 0);
    TimeoutChannel lon("lon", "", 60000, 0);
    auto now = Clock::now();
    lat.set(47.25, kT0, now);
    lon.set(-123.1, kT0, now);

    auto r = readConsistent<2>({&lat, &lon});

    ASSERT_TRUE(r.has_value());
    EXPECT_DOUBLE_EQ((*r)[0].value, 47.25);
    EXPECT_DOUBLE_EQ((*r)[1].value, -123.1);
    EXPECT_EQ((*r)[0].time, kT0);
    EXPECT_EQ((*r)[1].time, kT0);
}

TEST(ReadConsistentTest, MismatchedSampleTimesFail)
{
    TimeoutChannel lat("lat", "", 60000, 0);
    TimeoutChannel lon("lon", "", 60000, 0);
    auto now = Clock::now();
    lat.set(47.25, kT0, now);
    lon.set(-123.1, kT0 + 1ns, now);

    EXPECT_FALSE((readConsistent<2>({&lat, &lon}).has_value()));
}

TEST(ReadConsistentTest, MissingValueFails)
{
    TimeoutChannel lat("lat", "", 60000, 0);
    TimeoutChannel lon("lon", "", 60000, 0);
    lat.set(47.25, kT0, Clock::now());

    EXPECT_FALSE((readConsistent<2>({&lat, &lon}).has_value()));
}

TEST(ReadConsistentTest, ExpiredValueFails)
{
    TimeoutChannel lat("lat", "", 50, 0);
    TimeoutChannel lon("lon", "", 60000, 0);
    auto now = Clock::now();
    lat.set(47.25, kT0, now - 1s);
    lon.set(-123.1, kT0, now);

    EXPECT_FALSE((readConsistent<2>({&lat, &lon}).has_value()));
}

TEST(ReadConsistentTest, MissingValueDoesNotRetry)
{
    ScriptedChannel a({std::nullopt, Sample{1.0, kT0}});
    ScriptedChannel b({Sample{2.0, kT0}});

    EXPECT_FALSE((readConsistent<2>({&a, &b}).has_value()));
    EXPECT_EQ(a.reads(), 1u);
}

// A provider updated b between reading a and reading b: the first pass is torn, the second
// sees both from the new measurement.
TEST(ReadConsistentTest, TornReadIsRetried)
{
    ScriptedChannel a({Sample{1.0, kT0}, Sample{10.0, kT0 + 100ms}});
    ScriptedChannel b({Sample{20.0, kT0 + 100ms}});

    auto r = readConsistent<2>({&a, &b});

    ASSERT_TRUE(r.has_value());
    EXPECT_DOUBLE_EQ((*r)[0].value, 10.0);
    EXPECT_DOUBLE_EQ((*r)[1].value, 20.0);
    EXPECT_EQ((*r)[0].time, kT0 + 100ms);
    EXPECT_EQ(a.reads(), 2u);
    EXPECT_EQ(b.reads(), 2u);
}

TEST(ReadConsistentTest, GivesUpAfterAttempts)
{
    ScriptedChannel a({Sample{1.0, kT0}});
    ScriptedChannel b({Sample{2.0, kT0 + 1ms}});

    EXPECT_FALSE((readConsistent<2>({&a, &b}).has_value()));
    EXPECT_EQ(a.reads(), static_cast<size_t>(kReadConsistentAttempts));
    EXPECT_EQ(b.reads(), static_cast<size_t>(kReadConsistentAttempts));
}

// A writer updates three channels as one measurement per iteration, values and sample times all
// derived from the iteration number. Whatever readConsistent returns must be all from one
// iteration, however the reads interleave with the writes.
TEST(ReadConsistentTest, NeverReturnsTornSetUnderConcurrentWrites)
{
    TimeoutChannel a("a", "", 60000, 0);
    TimeoutChannel b("b", "", 60000, 0);
    TimeoutChannel c("c", "", 60000, 0);
    std::atomic<bool> stop{false};
    std::atomic<int> writes{0};

    std::thread writer(
        [&]()
        {
            for (int i = 1; !stop.load(); ++i)
            {
                auto time = kT0 + std::chrono::microseconds(i);
                auto now = Clock::now();
                a.set(i, time, now);
                b.set(2.0 * i, time, now);
                c.set(-i, time, now);
                writes++;
            }
        });

    int consistent = 0;
    int reads = 0;
    auto end = Clock::now() + 100ms;
    while (Clock::now() < end)
    {
        auto r = readConsistent<3>({&a, &b, &c});
        reads++;
        if (!r)
        {
            continue;
        }
        consistent++;

        const double i = (*r)[0].value;
        EXPECT_DOUBLE_EQ((*r)[1].value, 2.0 * i);
        EXPECT_DOUBLE_EQ((*r)[2].value, -i);
        EXPECT_EQ((*r)[0].time, kT0 + std::chrono::microseconds(static_cast<int>(i)));
    }

    stop.store(true);
    writer.join();

    EXPECT_GT(writes.load(), 100);
    EXPECT_GT(consistent, 0);
    EXPECT_GT(reads, 0);
}

// =============================================================================
// ChannelProviderBase tests
// =============================================================================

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
