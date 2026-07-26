#include <gtest/gtest.h>

#include "test_helpers.h"
#include "ui/gauges/shift_lights.h"

#include <nlohmann/json.hpp>

namespace
{

// The gauge only reads the channel inside draw(), so the lighting logic can be exercised
// without a window or a live value.
ControllableChannel rpm{"EngineSpeed", "rpm", 0};

ui::ShiftLights makeLights(const nlohmann::json& j)
{
    return ui::ShiftLights(rpm, j, {0, 0}, {800, 60});
}

// 8 blocks over 5000..6800: block 0 at 5000, then every 257.14 rpm, block 7 at 6800.
const nlohmann::json kBasic = {{"min", 5000}, {"max", 6800}, {"count", 8}};

bool sameColor(Color a, Color b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

} // anonymous namespace

TEST(ShiftLightsTest, BlocksLightEvenlyFromMinToMax)
{
    auto lights = makeLights(kBasic);

    ASSERT_EQ(lights.count(), 8);

    // Dark below min, first block exactly at min.
    EXPECT_EQ(lights.litBlocks(4999), 0);
    EXPECT_EQ(lights.litBlocks(5000), 1);

    // Seven gaps across 1800 rpm, so a block every 257.14.
    EXPECT_EQ(lights.litBlocks(5256), 1);
    EXPECT_EQ(lights.litBlocks(5258), 2);
    EXPECT_EQ(lights.litBlocks(5900), 4);

    // The last block lights at the shift point, and nothing goes past full.
    EXPECT_EQ(lights.litBlocks(6799), 7);
    EXPECT_EQ(lights.litBlocks(6800), 8);
    EXPECT_EQ(lights.litBlocks(9000), 8);
}

TEST(ShiftLightsTest, FlashesFromMaxByDefault)
{
    auto lights = makeLights(kBasic);

    EXPECT_FALSE(lights.flashing(6799));
    EXPECT_TRUE(lights.flashing(6800));
    EXPECT_TRUE(lights.flashing(7200));
}

TEST(ShiftLightsTest, FlashThresholdCanSitAboveMax)
{
    // Strip full at 6800, but no flash until the limiter at 7000.
    auto lights = makeLights({{"min", 5000}, {"max", 6800}, {"flash", 7000}, {"count", 8}});

    EXPECT_EQ(lights.litBlocks(6900), 8);
    EXPECT_FALSE(lights.flashing(6900));
    EXPECT_TRUE(lights.flashing(7000));
}

TEST(ShiftLightsTest, DefaultColorsAreGreenYellowRedInThirds)
{
    auto lights = makeLights(kBasic);

    EXPECT_TRUE(sameColor(lights.blockColor(0), GREEN));
    EXPECT_TRUE(sameColor(lights.blockColor(2), GREEN));
    EXPECT_TRUE(sameColor(lights.blockColor(3), YELLOW));
    EXPECT_TRUE(sameColor(lights.blockColor(5), YELLOW));
    EXPECT_TRUE(sameColor(lights.blockColor(6), RED));
    EXPECT_TRUE(sameColor(lights.blockColor(7), RED));
}

TEST(ShiftLightsTest, ColorListSetsBothColorsAndCount)
{
    auto lights = makeLights({{"min", 5000}, {"max", 6800}, {"colors", {"green", "GOLD", "sky_blue"}}});

    // The list wins over any count, so the two can't disagree.
    ASSERT_EQ(lights.count(), 3);

    // Names match case- and separator-insensitively.
    EXPECT_TRUE(sameColor(lights.blockColor(0), GREEN));
    EXPECT_TRUE(sameColor(lights.blockColor(1), GOLD));
    EXPECT_TRUE(sameColor(lights.blockColor(2), SKYBLUE));

    // Three blocks, so two gaps: 5000, 5900, 6800.
    EXPECT_EQ(lights.litBlocks(5000), 1);
    EXPECT_EQ(lights.litBlocks(5900), 2);
    EXPECT_EQ(lights.litBlocks(6800), 3);
}

TEST(ShiftLightsTest, UnknownColorFallsBackToWhite)
{
    auto lights = makeLights({{"min", 5000}, {"max", 6800}, {"colors", {"green", "chartreuse"}}});

    EXPECT_TRUE(sameColor(lights.blockColor(0), GREEN));
    EXPECT_TRUE(sameColor(lights.blockColor(1), WHITE));
}

TEST(ShiftLightsTest, SingleBlockLightsAtMin)
{
    auto lights = makeLights({{"min", 5000}, {"max", 6800}, {"count", 1}});

    ASSERT_EQ(lights.count(), 1);
    EXPECT_EQ(lights.litBlocks(4999), 0);
    EXPECT_EQ(lights.litBlocks(5000), 1);
    EXPECT_EQ(lights.litBlocks(6800), 1);
}

TEST(ShiftLightsTest, DegenerateRangeLightsEverythingAtMin)
{
    // max <= min has no sensible spacing; treat anything at or above min as full.
    auto lights = makeLights({{"min", 6800}, {"max", 6800}, {"count", 4}});

    EXPECT_EQ(lights.litBlocks(6799), 0);
    EXPECT_EQ(lights.litBlocks(6800), 4);
    EXPECT_TRUE(lights.flashing(6800));
}
