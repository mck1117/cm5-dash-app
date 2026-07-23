#include <gtest/gtest.h>

#include "annunciator/annunciator.h"
#include "annunciator/channel_annunciator_provider.h"
#include "test_helpers.h"

#include <nlohmann/json.hpp>

using namespace annunciator;
using json = nlohmann::json;
using namespace std::chrono_literals;

namespace
{

// Provider that emits a fixed list, for testing the manager itself
class FixedProvider : public Provider
{
public:
    explicit FixedProvider(std::vector<Annunciation> items)
        : items_(std::move(items))
    {
    }

    void poll(std::vector<Annunciation>& out, std::chrono::steady_clock::time_point) override
    {
        out.insert(out.end(), items_.begin(), items_.end());
    }

private:
    const std::vector<Annunciation> items_;
};

std::vector<std::string> texts(const Annunciator& a)
{
    std::vector<std::string> result;
    for (const auto& item : a.active())
    {
        result.push_back(item.text);
    }
    return result;
}

const auto t0 = std::chrono::steady_clock::time_point{};

} // anonymous namespace

// =============================================================================
// Annunciator ordering / composition
// =============================================================================

TEST(AnnunciatorTest, EmptyByDefault)
{
    Annunciator a;
    a.update(t0);

    EXPECT_TRUE(a.active().empty());
}

TEST(AnnunciatorTest, SortsMostSevereFirst)
{
    Annunciator a;
    a.add(std::make_unique<FixedProvider>(std::vector<Annunciation>{
        {"INFO", Level::Info, 0},
        {"CRIT", Level::Critical, 0},
        {"WARN", Level::Warn, 0},
    }));

    a.update(t0);

    EXPECT_EQ(texts(a), (std::vector<std::string>{"CRIT", "WARN", "INFO"}));
}

TEST(AnnunciatorTest, PriorityBreaksTiesWithinLevel)
{
    Annunciator a;
    a.add(std::make_unique<FixedProvider>(std::vector<Annunciation>{
        {"THIRD", Level::Warn, 30},
        {"FIRST", Level::Warn, 10},
        {"SECOND", Level::Warn, 20},
    }));

    a.update(t0);

    EXPECT_EQ(texts(a), (std::vector<std::string>{"FIRST", "SECOND", "THIRD"}));
}

TEST(AnnunciatorTest, LevelOutranksPriority)
{
    Annunciator a;
    a.add(std::make_unique<FixedProvider>(std::vector<Annunciation>{
        {"WARN", Level::Warn, 0},
        {"CRIT", Level::Critical, 99},
    }));

    a.update(t0);

    EXPECT_EQ(texts(a), (std::vector<std::string>{"CRIT", "WARN"}));
}

TEST(AnnunciatorTest, EqualLevelAndPrioritySortByText)
{
    Annunciator a;
    a.add(std::make_unique<FixedProvider>(std::vector<Annunciation>{
        {"BBB", Level::Warn, 0},
        {"AAA", Level::Warn, 0},
    }));

    a.update(t0);

    EXPECT_EQ(texts(a), (std::vector<std::string>{"AAA", "BBB"}));
}

TEST(AnnunciatorTest, MergesMultipleProviders)
{
    Annunciator a;
    a.add(std::make_unique<FixedProvider>(std::vector<Annunciation>{{"FROM A", Level::Warn, 0}}));
    a.add(std::make_unique<FixedProvider>(std::vector<Annunciation>{{"FROM B", Level::Critical, 0}}));

    a.update(t0);

    EXPECT_EQ(texts(a), (std::vector<std::string>{"FROM B", "FROM A"}));
}

TEST(AnnunciatorTest, UpdateReplacesPreviousList)
{
    Annunciator a;
    a.add(std::make_unique<FixedProvider>(std::vector<Annunciation>{{"X", Level::Warn, 0}}));

    a.update(t0);
    a.update(t0);

    EXPECT_EQ(a.active().size(), 1u);
}

TEST(AnnunciatorTest, ParseLevelRoundTrips)
{
    EXPECT_EQ(parseLevel("info"), Level::Info);
    EXPECT_EQ(parseLevel("warn"), Level::Warn);
    EXPECT_EQ(parseLevel("critical"), Level::Critical);
    EXPECT_EQ(parseLevel("nonsense"), Level::Warn); // default

    EXPECT_STREQ(levelName(Level::Info), "info");
    EXPECT_STREQ(levelName(Level::Warn), "warn");
    EXPECT_STREQ(levelName(Level::Critical), "critical");
}

// =============================================================================
// ChannelAnnunciatorProvider conditions
// =============================================================================

TEST(ChannelAnnunciatorTest, BelowThreshold)
{
    ControllableChannelProvider channels;
    auto* oilP = channels.addChannel("OilPress");

    json config = {{"channels", {{{"channel", "OilPress"}, {"text", "OIL P LOW"}, {"below", 20}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    std::vector<Annunciation> out;

    oilP->set(45);
    provider.poll(out, t0);
    EXPECT_TRUE(out.empty());

    oilP->set(15);
    provider.poll(out, t0);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].text, "OIL P LOW");
}

TEST(ChannelAnnunciatorTest, AboveThreshold)
{
    ControllableChannelProvider channels;
    auto* temp = channels.addChannel("CoolantTemp");

    json config = {
        {"channels", {{{"channel", "CoolantTemp"}, {"text", "ENG HOT"}, {"above", 110}, {"level", "critical"}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    std::vector<Annunciation> out;

    temp->set(110); // not strictly above
    provider.poll(out, t0);
    EXPECT_TRUE(out.empty());

    temp->set(111);
    provider.poll(out, t0);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].text, "ENG HOT");
    EXPECT_EQ(out[0].level, Level::Critical);
}

TEST(ChannelAnnunciatorTest, EqualsCondition)
{
    ControllableChannelProvider channels;
    auto* fault = channels.addChannel("EpasFault");

    json config = {{"channels", {{{"channel", "EpasFault"}, {"text", "EPAS FAIL"}, {"equals", 1}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    std::vector<Annunciation> out;

    fault->set(0);
    provider.poll(out, t0);
    EXPECT_TRUE(out.empty());

    fault->set(1);
    provider.poll(out, t0);
    EXPECT_EQ(out.size(), 1u);
}

TEST(ChannelAnnunciatorTest, AboveAndBelowFormWindow)
{
    ControllableChannelProvider channels;
    auto* afr = channels.addChannel("AFR");

    json config = {{"channels", {{{"channel", "AFR"}, {"text", "AFR ODD"}, {"above", 10}, {"below", 12}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    std::vector<Annunciation> out;

    afr->set(9);
    provider.poll(out, t0);
    EXPECT_TRUE(out.empty());

    afr->set(13);
    provider.poll(out, t0);
    EXPECT_TRUE(out.empty());

    afr->set(11);
    provider.poll(out, t0);
    EXPECT_EQ(out.size(), 1u);
}

TEST(ChannelAnnunciatorTest, NoValueDoesNotTriggerThreshold)
{
    ControllableChannelProvider channels;
    channels.addChannel("OilPress"); // never set, so get() is nullopt

    json config = {{"channels", {{{"channel", "OilPress"}, {"text", "OIL P LOW"}, {"below", 20}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    std::vector<Annunciation> out;
    provider.poll(out, t0);
    EXPECT_TRUE(out.empty());
}

TEST(ChannelAnnunciatorTest, InvalidCondition)
{
    ControllableChannelProvider channels;
    auto* rpm = channels.addChannel("RPM");

    json config = {{"channels", {{{"channel", "RPM"}, {"text", "NO ECU"}, {"invalid", true}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    std::vector<Annunciation> out;
    provider.poll(out, t0);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].text, "NO ECU");

    out.clear();
    rpm->set(3000);
    provider.poll(out, t0);
    EXPECT_TRUE(out.empty());
}

TEST(ChannelAnnunciatorTest, UnknownChannelIsDropped)
{
    ControllableChannelProvider channels;

    json config = {{"channels", {{{"channel", "NoSuchChannel"}, {"text", "NOPE"}, {"below", 1}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    EXPECT_EQ(provider.size(), 0u);
}

TEST(ChannelAnnunciatorTest, EntryWithoutConditionIsDropped)
{
    ControllableChannelProvider channels;
    channels.addChannel("RPM");

    json config = {{"channels", {{{"channel", "RPM"}, {"text", "NOTHING"}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    EXPECT_EQ(provider.size(), 0u);
}

TEST(ChannelAnnunciatorTest, TextDefaultsToChannelName)
{
    ControllableChannelProvider channels;
    auto* rpm = channels.addChannel("RPM");
    rpm->set(9000);

    json config = {{"channels", {{{"channel", "RPM"}, {"above", 8000}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    std::vector<Annunciation> out;
    provider.poll(out, t0);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].text, "RPM");
    EXPECT_EQ(out[0].level, Level::Warn); // default
}

// =============================================================================
// ChannelAnnunciatorProvider timing
// =============================================================================

TEST(ChannelAnnunciatorTest, DelayHoldsOffAnnunciation)
{
    ControllableChannelProvider channels;
    auto* oilP = channels.addChannel("OilPress");

    json config = {{"channels", {{{"channel", "OilPress"}, {"text", "OIL P LOW"}, {"below", 20}, {"delayMs", 1000}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    std::vector<Annunciation> out;

    oilP->set(5);
    provider.poll(out, t0);
    EXPECT_TRUE(out.empty());

    provider.poll(out, t0 + 999ms);
    EXPECT_TRUE(out.empty());

    provider.poll(out, t0 + 1000ms);
    EXPECT_EQ(out.size(), 1u);
}

TEST(ChannelAnnunciatorTest, DelayRestartsWhenConditionClears)
{
    ControllableChannelProvider channels;
    auto* oilP = channels.addChannel("OilPress");

    json config = {{"channels", {{{"channel", "OilPress"}, {"text", "OIL P LOW"}, {"below", 20}, {"delayMs", 1000}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    std::vector<Annunciation> out;

    oilP->set(5);
    provider.poll(out, t0);
    provider.poll(out, t0 + 900ms);
    ASSERT_TRUE(out.empty());

    oilP->set(50);
    provider.poll(out, t0 + 950ms);

    oilP->set(5);
    provider.poll(out, t0 + 1000ms);
    EXPECT_TRUE(out.empty()); // timer restarted at 1000ms

    provider.poll(out, t0 + 2000ms);
    EXPECT_EQ(out.size(), 1u);
}

TEST(ChannelAnnunciatorTest, HoldKeepsAnnunciationAfterConditionClears)
{
    ControllableChannelProvider channels;
    auto* oilP = channels.addChannel("OilPress");

    json config = {{"channels", {{{"channel", "OilPress"}, {"text", "OIL P LOW"}, {"below", 20}, {"holdMs", 2000}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    std::vector<Annunciation> out;

    oilP->set(5);
    provider.poll(out, t0);
    ASSERT_EQ(out.size(), 1u);

    out.clear();
    oilP->set(50);
    provider.poll(out, t0 + 1000ms);
    EXPECT_EQ(out.size(), 1u); // still held

    out.clear();
    provider.poll(out, t0 + 2000ms);
    EXPECT_TRUE(out.empty()); // hold expired
}

TEST(ChannelAnnunciatorTest, LatchStaysActiveForever)
{
    ControllableChannelProvider channels;
    auto* fault = channels.addChannel("EpasFault");

    json config = {{"channels", {{{"channel", "EpasFault"}, {"text", "EPAS FAIL"}, {"equals", 1}, {"latch", true}}}}};
    ChannelAnnunciatorProvider provider(config, channels);

    std::vector<Annunciation> out;

    fault->set(1);
    provider.poll(out, t0);
    ASSERT_EQ(out.size(), 1u);

    out.clear();
    fault->set(0);
    provider.poll(out, t0 + 1h);
    EXPECT_EQ(out.size(), 1u);
}

TEST(ChannelAnnunciatorTest, MultipleEntriesFlowThroughAnnunciator)
{
    ControllableChannelProvider channels;
    auto* oilP = channels.addChannel("OilPress");
    auto* temp = channels.addChannel("CoolantTemp");
    auto* fault = channels.addChannel("EpasFault");

    json config = {{"channels",
                    {
                        {{"channel", "OilPress"}, {"text", "OIL P LOW"}, {"below", 20}, {"level", "critical"}},
                        {{"channel", "CoolantTemp"}, {"text", "ENG HOT"}, {"above", 110}, {"level", "critical"}},
                        {{"channel", "EpasFault"}, {"text", "EPAS FAIL"}, {"equals", 1}, {"level", "warn"}},
                    }}};

    Annunciator a;
    a.add(std::make_unique<ChannelAnnunciatorProvider>(config, channels));

    oilP->set(50);
    temp->set(90);
    fault->set(0);
    a.update(t0);
    EXPECT_TRUE(a.active().empty());

    oilP->set(5);
    fault->set(1);
    a.update(t0);
    EXPECT_EQ(texts(a), (std::vector<std::string>{"OIL P LOW", "EPAS FAIL"}));

    temp->set(120);
    a.update(t0);
    EXPECT_EQ(texts(a), (std::vector<std::string>{"ENG HOT", "OIL P LOW", "EPAS FAIL"}));
}
