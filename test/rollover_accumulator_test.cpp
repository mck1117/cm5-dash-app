#include <gtest/gtest.h>

#include "data/rollover_accumulator.h"
#include "test_helpers.h"

using data::RolloverAccumulator;

// =============================================================================
// RolloverAccumulator — direct construction
// =============================================================================

class RolloverAccumulatorTest : public ::testing::Test
{
protected:
    ControllableChannelProvider channels_;
};

TEST_F(RolloverAccumulatorTest, FirstSampleEstablishesBaselineWithoutAddingToTotal)
{
    auto* source = channels_.addChannel("raw");
    RolloverAccumulator acc(source, /*period=*/2.0, "total", "L", 3, 500);

    source->set(1.5);
    acc.update();

    EXPECT_DOUBLE_EQ(acc.getChannel("total")->get().value(), 0.0);
}

TEST_F(RolloverAccumulatorTest, AccumulatesNormalIncreases)
{
    auto* source = channels_.addChannel("raw");
    RolloverAccumulator acc(source, /*period=*/2.0, "total", "L", 3, 500);

    source->set(0.1);
    acc.update();
    source->set(0.4);
    acc.update();
    source->set(1.9);
    acc.update();

    EXPECT_NEAR(acc.getChannel("total")->get().value(), 1.8, 1e-9);
}

// The case from the bug report: FuelInjectedRollingCount counts 0..2 litres then wraps. Going
// from 1.9999 to 0.0001 should add ~0.0002 L to the total, not read as a ~2 L jump.
TEST_F(RolloverAccumulatorTest, WrapAroundAddsOnlyTheSmallResidual)
{
    auto* source = channels_.addChannel("raw");
    RolloverAccumulator acc(source, /*period=*/2.0, "total", "L", 4, 500);

    source->set(1.9999);
    acc.update();
    source->set(0.0001);
    acc.update();

    EXPECT_NEAR(acc.getChannel("total")->get().value(), 0.0002, 1e-9);
}

TEST_F(RolloverAccumulatorTest, MultipleWrapsKeepAccumulating)
{
    auto* source = channels_.addChannel("raw");
    RolloverAccumulator acc(source, /*period=*/2.0, "total", "L", 3, 500);

    source->set(1.0);
    acc.update(); // total 0 (baseline)
    source->set(0.5);
    acc.update(); // wrap: +1.5 -> total 1.5
    source->set(0.5);
    acc.update(); // no change -> total 1.5
    source->set(1.5);
    acc.update(); // +1.0 -> total 2.5
    source->set(0.5);
    acc.update(); // wrap: +1.0 -> total 3.5

    EXPECT_NEAR(acc.getChannel("total")->get().value(), 3.5, 1e-9);
}

TEST_F(RolloverAccumulatorTest, StaleSourceHoldsLastTotal)
{
    auto* source = channels_.addChannel("raw");
    RolloverAccumulator acc(source, /*period=*/2.0, "total", "L", 3, 500);

    source->set(0.2);
    acc.update();
    source->set(0.8);
    acc.update();

    source->clear();
    acc.update();

    EXPECT_NEAR(acc.getChannel("total")->get().value(), 0.6, 1e-9);
}

TEST_F(RolloverAccumulatorTest, ResetChannelZeroesTotalOnRisingEdge)
{
    auto* source = channels_.addChannel("raw");
    auto* reset = channels_.addChannel("reset");
    reset->set(0.0);
    RolloverAccumulator acc(source, /*period=*/2.0, "total", "L", 3, 500, reset);

    source->set(0.2);
    acc.update();
    source->set(0.8);
    acc.update();
    ASSERT_NEAR(acc.getChannel("total")->get().value(), 0.6, 1e-9);

    reset->set(1.0);
    acc.update();
    EXPECT_DOUBLE_EQ(acc.getChannel("total")->get().value(), 0.0);

    // Held high -- no further reset until it drops back to zero and rises again.
    source->set(1.0);
    acc.update();
    EXPECT_NEAR(acc.getChannel("total")->get().value(), 0.2, 1e-9);
}

// =============================================================================
// makeAccumulators — JSON factory
// =============================================================================

TEST(MakeAccumulatorsTest, SingleObjectBuildsOneAccumulator)
{
    ControllableChannelProvider channels;
    auto* source = channels.addChannel("FuelInjectedRollingCount");
    source->set(0.0);

    nlohmann::json cfg = {{"name", "FuelUsed"}, {"source", "FuelInjectedRollingCount"}, {"max", 2.0}};

    auto accumulators = data::makeAccumulators(cfg, channels);

    ASSERT_EQ(accumulators.size(), 1u);
    EXPECT_NE(accumulators.front()->getChannel("FuelUsed"), nullptr);
}

TEST(MakeAccumulatorsTest, ArrayBuildsMultipleAccumulators)
{
    ControllableChannelProvider channels;
    channels.addChannel("A")->set(0.0);
    channels.addChannel("B")->set(0.0);

    nlohmann::json cfg = nlohmann::json::array({{{"name", "TotalA"}, {"source", "A"}, {"max", 2.0}},
                                                {{"name", "TotalB"}, {"source", "B"}, {"max", 10.0}}});

    auto accumulators = data::makeAccumulators(cfg, channels);

    ASSERT_EQ(accumulators.size(), 2u);
}

TEST(MakeAccumulatorsTest, UnresolvableSourceIsSkipped)
{
    ControllableChannelProvider channels;

    nlohmann::json cfg = {{"name", "FuelUsed"}, {"source", "DoesNotExist"}, {"max", 2.0}};

    auto accumulators = data::makeAccumulators(cfg, channels);

    EXPECT_TRUE(accumulators.empty());
}

TEST(MakeAccumulatorsTest, DefaultsUnitAndDigitsFromSourceChannel)
{
    ControllableChannelProvider channels;
    auto* source = channels.addChannel("raw", "L", 4);
    source->set(0.0);

    nlohmann::json cfg = {{"name", "total"}, {"source", "raw"}, {"max", 2.0}};

    auto accumulators = data::makeAccumulators(cfg, channels);

    ASSERT_EQ(accumulators.size(), 1u);
    auto* channel = accumulators.front()->getChannel("total");
    ASSERT_NE(channel, nullptr);
    EXPECT_EQ(channel->units(), "L");
    EXPECT_EQ(channel->digits(), 4u);
}
