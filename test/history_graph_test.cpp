#include <gtest/gtest.h>

#include "test_helpers.h"
#include "ui/gauges/history_graph.h"

#include <algorithm>
#include <vector>

namespace
{

// 100 px wide, so 100 columns; 10 seconds of history means one column every 0.1s.
constexpr float kWidth = 100.0f;
constexpr double kSeconds = 10.0;

struct Fixture
{
    ControllableChannel brake{"Brake", "%", 0};
    ControllableChannel throttle{"Throttle", "%", 0};

    ui::HistoryGraph graph{{{&brake, "Brake", 0.0, 100.0, RED}, {&throttle, "Throttle", 0.0, 100.0, GREEN}},
                           kSeconds,
                           {0, 0},
                           {kWidth, 50.0f}};
};

} // anonymous namespace

TEST(HistoryGraphTest, OneColumnPerPixelOfWidth)
{
    Fixture f;

    EXPECT_EQ(f.graph.columns(), 100u);
    EXPECT_EQ(f.graph.traceCount(), 2u);
}

TEST(HistoryGraphTest, StartsEmpty)
{
    Fixture f;

    for (size_t column = 0; column < f.graph.columns(); column++)
    {
        EXPECT_FALSE(f.graph.valueAt(0, column).has_value()) << "column " << column;
    }
}

TEST(HistoryGraphTest, NewestSampleLandsInTheLastColumn)
{
    Fixture f;

    f.brake.set(42);
    f.graph.sample(0.0);

    EXPECT_EQ(f.graph.valueAt(0, f.graph.columns() - 1), 42.0);
    EXPECT_FALSE(f.graph.valueAt(0, f.graph.columns() - 2).has_value());
}

TEST(HistoryGraphTest, SamplesScrollLeftOneColumnPerColumnInterval)
{
    Fixture f;

    // One sample per column interval: 10, 20, 30 land in the last three columns in order.
    f.brake.set(10);
    f.graph.sample(0.0);
    f.brake.set(20);
    f.graph.sample(0.1);
    f.brake.set(30);
    f.graph.sample(0.2);

    const size_t last = f.graph.columns() - 1;
    EXPECT_EQ(f.graph.valueAt(0, last), 30.0);
    EXPECT_EQ(f.graph.valueAt(0, last - 1), 20.0);
    EXPECT_EQ(f.graph.valueAt(0, last - 2), 10.0);
}

TEST(HistoryGraphTest, FastFramesOverwriteTheOpenColumn)
{
    Fixture f;

    // Four frames inside one 0.1s column: the column holds the last value, and nothing
    // has scrolled.
    f.brake.set(10);
    f.graph.sample(0.0);
    f.brake.set(11);
    f.graph.sample(0.02);
    f.brake.set(12);
    f.graph.sample(0.05);
    f.brake.set(13);
    f.graph.sample(0.09);

    const size_t last = f.graph.columns() - 1;
    EXPECT_EQ(f.graph.valueAt(0, last), 13.0);
    EXPECT_FALSE(f.graph.valueAt(0, last - 1).has_value());
}

TEST(HistoryGraphTest, SlowFramesFillEveryColumnTheGapSpanned)
{
    Fixture f;

    f.brake.set(10);
    f.graph.sample(0.0);

    // A 0.35s frame covers three whole columns; all three hold the value read now, so the
    // time axis stays linear.
    f.brake.set(70);
    f.graph.sample(0.35);

    const size_t last = f.graph.columns() - 1;
    EXPECT_EQ(f.graph.valueAt(0, last), 70.0);
    EXPECT_EQ(f.graph.valueAt(0, last - 1), 70.0);
    EXPECT_EQ(f.graph.valueAt(0, last - 2), 70.0);
    EXPECT_EQ(f.graph.valueAt(0, last - 3), 10.0);
}

TEST(HistoryGraphTest, ColumnPhaseDoesNotDriftOnRaggedFrames)
{
    Fixture f;

    f.graph.sample(0.0);

    // 0.09s frames: every column boundary is still crossed exactly once per 0.1s, so
    // after 1.0s the history has advanced ten columns, not eleven.
    for (int i = 1; i <= 11; i++)
    {
        f.brake.set(i);
        f.graph.sample(i * 0.09);
    }

    const size_t last = f.graph.columns() - 1;

    // 11 frames at 0.09s = 0.99s elapsed, so nine complete columns behind the newest.
    EXPECT_TRUE(f.graph.valueAt(0, last - 9).has_value());
    EXPECT_FALSE(f.graph.valueAt(0, last - 10).has_value());
}

TEST(HistoryGraphTest, OldSamplesScrollOffTheLeftEdge)
{
    Fixture f;

    f.brake.set(10);
    f.graph.sample(0.0);

    // Nine seconds on, the first sample has scrolled 90 of the 100 columns left but is
    // still inside the window. The sample times sit mid-column throughout, so the test
    // isn't asserting which side of a column boundary a float division lands on.
    f.brake.set(20);
    f.graph.sample(9.05);
    EXPECT_EQ(f.graph.valueAt(0, 9), 10.0);

    // Another 0.9s puts it on the left edge...
    f.graph.sample(9.95);
    EXPECT_EQ(f.graph.valueAt(0, 0), 10.0);

    // ...and one more column pushes it off entirely.
    f.brake.set(30);
    f.graph.sample(10.05);
    EXPECT_NE(f.graph.valueAt(0, 0), 10.0);
    EXPECT_EQ(f.graph.valueAt(0, f.graph.columns() - 1), 30.0);
}

TEST(HistoryGraphTest, GapLongerThanTheWindowClearsRatherThanBridging)
{
    Fixture f;

    f.brake.set(10);
    f.graph.sample(0.0);
    f.brake.set(20);
    f.graph.sample(1.0);

    // The page was off screen for a minute; everything held is older than the window.
    f.brake.set(30);
    f.graph.sample(61.0);

    for (size_t column = 0; column + 1 < f.graph.columns(); column++)
    {
        EXPECT_FALSE(f.graph.valueAt(0, column).has_value()) << "column " << column;
    }
    EXPECT_EQ(f.graph.valueAt(0, f.graph.columns() - 1), 30.0);
}

TEST(HistoryGraphTest, MissingChannelDataLeavesAHole)
{
    Fixture f;

    f.brake.set(10);
    f.graph.sample(0.0);
    f.brake.clear();
    f.graph.sample(0.1);
    f.brake.set(30);
    f.graph.sample(0.2);

    const size_t last = f.graph.columns() - 1;
    EXPECT_EQ(f.graph.valueAt(0, last - 2), 10.0);
    EXPECT_FALSE(f.graph.valueAt(0, last - 1).has_value());
    EXPECT_EQ(f.graph.valueAt(0, last), 30.0);
}

TEST(HistoryGraphTest, TracesAreSampledIndependently)
{
    Fixture f;

    f.brake.set(80);
    f.throttle.set(5);
    f.graph.sample(0.0);

    const size_t last = f.graph.columns() - 1;
    EXPECT_EQ(f.graph.valueAt(0, last), 80.0);
    EXPECT_EQ(f.graph.valueAt(1, last), 5.0);
}

TEST(HistoryGraphTest, EachTraceNormalisesAgainstItsOwnRange)
{
    ControllableChannel steering{"Steering", "deg", 0};
    ControllableChannel rpm{"RPM", "rpm", 0};

    // Ranges that share no units and don't even share a sign.
    ui::HistoryGraph graph{{{&steering, "Steer", -180.0, 180.0, BLUE}, {&rpm, "RPM", 1000.0, 7000.0, RED}},
                           kSeconds,
                           {0, 0},
                           {kWidth, 50.0f}};

    EXPECT_DOUBLE_EQ(graph.normalise(0, -180.0), 0.0);
    EXPECT_DOUBLE_EQ(graph.normalise(0, 0.0), 0.5);
    EXPECT_DOUBLE_EQ(graph.normalise(0, 180.0), 1.0);

    EXPECT_DOUBLE_EQ(graph.normalise(1, 4000.0), 0.5);

    // Out of range pins to the edge rather than drawing outside the gauge.
    EXPECT_DOUBLE_EQ(graph.normalise(1, 500.0), 0.0);
    EXPECT_DOUBLE_EQ(graph.normalise(1, 9000.0), 1.0);
}

TEST(HistoryGraphTest, DegenerateRangeSitsOnTheFloor)
{
    ControllableChannel channel{"Flat", "", 0};

    ui::HistoryGraph graph{{{&channel, "Flat", 50.0, 50.0, WHITE}}, kSeconds, {0, 0}, {kWidth, 50.0f}};

    EXPECT_DOUBLE_EQ(graph.normalise(0, 50.0), 0.0);
    EXPECT_DOUBLE_EQ(graph.normalise(0, 99.0), 0.0);
}

TEST(HistoryGraphTest, NarrowGaugeStillHasTwoColumns)
{
    ControllableChannel channel{"Brake", "%", 0};

    ui::HistoryGraph graph{{{&channel, "Brake", 0.0, 100.0, RED}}, kSeconds, {0, 0}, {1.0f, 10.0f}};

    EXPECT_EQ(graph.columns(), 2u);
}

TEST(HistoryGraphTest, TimeGoingBackwardsRestartsInsteadOfSpinning)
{
    Fixture f;

    f.brake.set(10);
    f.graph.sample(100.0);

    f.brake.set(20);
    f.graph.sample(0.0);

    EXPECT_EQ(f.graph.valueAt(0, f.graph.columns() - 1), 20.0);
}

// --- config parsing, through the real gauge factory ------------------------------------

#include "app/config_validate.h"
#include "ui/page.h"

namespace
{

nlohmann::json pageWithGraph(const nlohmann::json& graph)
{
    nlohmann::json placed = graph;
    placed["center_x"] = 0.5;
    placed["center_y"] = 0.5;
    placed["width"] = 0.5;
    placed["height"] = 0.5;

    return nlohmann::json{{"gauges", nlohmann::json::array({placed})}};
}

} // anonymous namespace

TEST(HistoryGraphTest, FactoryBuildsFromConfig)
{
    ControllableChannelProvider channels;
    channels.addChannel("Brake");
    channels.addChannel("Throttle");

    const nlohmann::json graph = {{"type", "history_graph"},
                                  {"seconds", 15},
                                  {"channels",
                                   {{{"channel", "Brake"}, {"min", 0}, {"max", 100}, {"color", "red"}},
                                    {{"channel", "Throttle"}, {"min", 0}, {"max", 100}, {"color", "green"}}}}};

    EXPECT_EQ(ui::Page(pageWithGraph(graph), channels).gaugeCount(), 1u);
}

TEST(HistoryGraphTest, FactorySkipsMissingChannelsAndDropsAnEmptyGraph)
{
    ControllableChannelProvider channels;
    channels.addChannel("Brake");

    nlohmann::json graph = {
        {"type", "history_graph"},
        {"channels",
         {{{"channel", "Brake"}, {"min", 0}, {"max", 100}}, {{"channel", "Nonexistent"}, {"min", 0}, {"max", 100}}}}};

    // One bad trace doesn't cost the gauge...
    EXPECT_EQ(ui::Page(pageWithGraph(graph), channels).gaugeCount(), 1u);

    // ...but a graph with nothing left to draw is dropped rather than drawn empty.
    graph["channels"] = {{{"channel", "Nonexistent"}, {"min", 0}, {"max", 100}}};
    EXPECT_EQ(ui::Page(pageWithGraph(graph), channels).gaugeCount(), 0u);
}

TEST(HistoryGraphTest, ValidatorAcceptsAWellFormedGraph)
{
    const nlohmann::json config = {
        {"providers", nlohmann::json::object()},
        {"pages",
         {{{"gauges",
            {{{"type", "history_graph"},
              {"seconds", 10},
              {"center_x", 0.5},
              {"center_y", 0.5},
              {"width", 1.0},
              {"height", 0.4},
              {"channels", {{{"channel", "Brake"}, {"min", 0}, {"max", 100}, {"color", "red"}}}}}}}}}}};

    const auto result = app::validate(config);

    EXPECT_TRUE(result.errors.empty()) << result.errors.front();
    EXPECT_TRUE(result.warnings.empty()) << result.warnings.front();
}

TEST(HistoryGraphTest, ValidatorReportsMalformedChannelLists)
{
    // True when some error names this key, so the assertions can't be satisfied by an
    // unrelated complaint about the rest of the config.
    auto complainsAbout = [](const nlohmann::json& graph, const std::string& key)
    {
        nlohmann::json placed = graph;
        placed["center_x"] = 0.5;
        placed["center_y"] = 0.5;
        placed["width"] = 1.0;
        placed["height"] = 0.4;

        const nlohmann::json config = {{"providers", nlohmann::json::object()}, {"pages", {{{"gauges", {placed}}}}}};

        const auto errors = app::validate(config).errors;

        return std::any_of(
            errors.begin(), errors.end(), [&](const std::string& e) { return e.find(key) != std::string::npos; });
    };

    // "channels" is what stands in for "channel" here, so its absence is the same error.
    EXPECT_TRUE(complainsAbout({{"type", "history_graph"}}, "channels"));
    EXPECT_TRUE(complainsAbout({{"type", "history_graph"}, {"channels", nlohmann::json::array()}}, "channels"));

    // Each entry needs a name and a range; nothing else can be defaulted sensibly.
    EXPECT_TRUE(complainsAbout({{"type", "history_graph"}, {"channels", {{{"min", 0}, {"max", 1}}}}}, "channel"));
    EXPECT_TRUE(complainsAbout({{"type", "history_graph"}, {"channels", {{{"channel", "Brake"}, {"max", 1}}}}}, "min"));

    // A window with no width would be a divide by zero waiting to happen.
    EXPECT_TRUE(complainsAbout(
        {{"type", "history_graph"}, {"seconds", 0}, {"channels", {{{"channel", "Brake"}, {"min", 0}, {"max", 1}}}}},
        "seconds"));
}
