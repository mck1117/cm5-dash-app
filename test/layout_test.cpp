#include <gtest/gtest.h>

#include "ui/layout.h"

#include <nlohmann/json.hpp>

using nlohmann::json;

namespace
{

// A minimal gauge leaf. The resolver never looks past the type, so the channel is only here to
// make failures readable.
json gauge(const std::string& channel)
{
    return json{{"type", "digital_gauge"}, {"channel", channel}};
}

json grid(json rows, json cols, json children)
{
    return json{{"type", "grid"}, {"rows", rows}, {"cols", cols}, {"children", children}};
}

// Page builds exactly this wrapper around a legacy "gauges" array (src/ui/page.cpp).
json absolute(json children)
{
    return json{{"type", "absolute"}, {"children", children}};
}

constexpr Rectangle kPage = {0.0f, 0.0f, 1280.0f, 720.0f};

void expectRect(const Rectangle& actual, float x, float y, float width, float height)
{
    EXPECT_NEAR(actual.x, x, 0.01) << "x";
    EXPECT_NEAR(actual.y, y, 0.01) << "y";
    EXPECT_NEAR(actual.width, width, 0.01) << "width";
    EXPECT_NEAR(actual.height, height, 0.01) << "height";
}

std::string channelOf(const ui::layout::Item& item)
{
    return item.node->value<std::string>("channel", "");
}

} // namespace

TEST(LayoutTest, EqualGridTilesItsBoundsExactly)
{
    json page = grid(2, 3, json::array({gauge("a"), gauge("b"), gauge("c"), gauge("d"), gauge("e"), gauge("f")}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 300, 200});
    ASSERT_EQ(items.size(), 6u);

    // Auto-flow is column-major, so the first two fill the left column top to bottom.
    expectRect(items[0].rect, 0, 0, 100, 100);
    expectRect(items[1].rect, 0, 100, 100, 100);
    expectRect(items[2].rect, 100, 0, 100, 100);
    expectRect(items[3].rect, 100, 100, 100, 100);
    expectRect(items[4].rect, 200, 0, 100, 100);
    expectRect(items[5].rect, 200, 100, 100, 100);
}

TEST(LayoutTest, AutoFlowFillsEachColumnBeforeStartingTheNext)
{
    // Three rows, two columns, five children: the sixth cell is the one left over.
    json page = grid(3, 2, json::array({gauge("a"), gauge("b"), gauge("c"), gauge("d"), gauge("e")}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 200, 300});
    ASSERT_EQ(items.size(), 5u);

    // a, b, c go down the left column; d, e start the right one.
    expectRect(items[0].rect, 0, 0, 100, 100);
    expectRect(items[1].rect, 0, 100, 100, 100);
    expectRect(items[2].rect, 0, 200, 100, 100);
    expectRect(items[3].rect, 100, 0, 100, 100);
    expectRect(items[4].rect, 100, 100, 100, 100);
}

TEST(LayoutTest, WeightedTracksSplitProportionally)
{
    json page = grid(1, json::array({1, 3}), json::array({gauge("narrow"), gauge("wide")}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 400, 100});
    ASSERT_EQ(items.size(), 2u);

    expectRect(items[0].rect, 0, 0, 100, 100);
    expectRect(items[1].rect, 100, 0, 300, 100);
}

TEST(LayoutTest, WeightsAreRelativeSoScaleDoesNotMatter)
{
    json byOnes = grid(1, json::array({1, 8, 1}), json::array({gauge("a"), gauge("b"), gauge("c")}));
    json byFractions = grid(1, json::array({0.1, 0.8, 0.1}), json::array({gauge("a"), gauge("b"), gauge("c")}));

    auto ones = ui::layout::resolve(byOnes, kPage);
    auto fractions = ui::layout::resolve(byFractions, kPage);

    ASSERT_EQ(ones.size(), 3u);
    ASSERT_EQ(fractions.size(), 3u);

    for (size_t i = 0; i < ones.size(); ++i)
    {
        expectRect(fractions[i].rect, ones[i].rect.x, ones[i].rect.y, ones[i].rect.width, ones[i].rect.height);
    }
}

TEST(LayoutTest, GapSitsBetweenTracksButNotAtTheEdges)
{
    json page = grid(1, 3, json::array({gauge("a"), gauge("b"), gauge("c")}));
    page["gap"] = 20;

    // 320 wide, two interior gaps of 20 => 280 shared three ways.
    auto items = ui::layout::resolve(page, Rectangle{0, 0, 320, 100});
    ASSERT_EQ(items.size(), 3u);

    const float cell = 280.0f / 3.0f;

    expectRect(items[0].rect, 0, 0, cell, 100);
    expectRect(items[1].rect, cell + 20, 0, cell, 100);
    expectRect(items[2].rect, 2 * (cell + 20), 0, cell, 100);

    // The last track still ends flush with the right edge.
    EXPECT_NEAR(items[2].rect.x + items[2].rect.width, 320.0f, 0.01);
}

TEST(LayoutTest, PaddingInsetsAllFourSides)
{
    json page = grid(1, 1, json::array({gauge("only")}));
    page["padding"] = 12;

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 200, 100});
    ASSERT_EQ(items.size(), 1u);

    expectRect(items[0].rect, 12, 12, 176, 76);
}

TEST(LayoutTest, PaddingAppliesOnceRegardlessOfTrackCount)
{
    json page = grid(2, 4, json::array({gauge("a")}));
    page["padding"] = 10;

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 400, 200});
    ASSERT_EQ(items.size(), 1u);

    // Content is 380x180; the first of four columns and two rows.
    expectRect(items[0].rect, 10, 10, 95, 90);
}

TEST(LayoutTest, ColSpanCoversTheInteriorGapToo)
{
    json spanning = gauge("wide");
    spanning["row"] = 1;
    spanning["col"] = 1;
    spanning["colSpan"] = 2;

    json page = grid(1, 3, json::array({spanning}));
    page["gap"] = 10;

    // 320 wide, two gaps of 10 => cells of 100.
    auto items = ui::layout::resolve(page, Rectangle{0, 0, 320, 100});
    ASSERT_EQ(items.size(), 1u);

    // Two cells *plus* the gap that would have separated them.
    expectRect(items[0].rect, 0, 0, 210, 100);
}

TEST(LayoutTest, RowSpanWorksTheSameWayDown)
{
    json tall = gauge("tall");
    tall["row"] = 1;
    tall["col"] = 1;
    tall["rowSpan"] = 3;

    json page = grid(3, 1, json::array({tall}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 100, 300});
    ASSERT_EQ(items.size(), 1u);

    expectRect(items[0].rect, 0, 0, 100, 300);
}

TEST(LayoutTest, RowOneIsTheTop)
{
    json bottom = gauge("bottom");
    bottom["row"] = 2;
    bottom["col"] = 1;

    json page = grid(2, 1, json::array({bottom}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 100, 200});
    ASSERT_EQ(items.size(), 1u);

    // Row 2 of 2 is the lower half: grid rows count downwards, unlike absolute's center_y.
    expectRect(items[0].rect, 0, 100, 100, 100);
}

TEST(LayoutTest, ExplicitPlacementWinsOverAutoFlow)
{
    json pinned = gauge("pinned");
    pinned["row"] = 1;
    pinned["col"] = 1;

    // "flowing" comes first in document order, but "pinned" has claimed (1,1) already, so
    // auto-flow has to put it in the second cell.
    json page = grid(1, 2, json::array({gauge("flowing"), pinned}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 200, 100});
    ASSERT_EQ(items.size(), 2u);

    // Results stay in document order even though placement resolved out of order.
    EXPECT_EQ(channelOf(items[0]), "flowing");
    EXPECT_EQ(channelOf(items[1]), "pinned");

    expectRect(items[0].rect, 100, 0, 100, 100);
    expectRect(items[1].rect, 0, 0, 100, 100);
}

TEST(LayoutTest, PinnedRowFlowsAcrossFreeColumns)
{
    // A row with no column: "give me the first free columns of row 2". Independent of which way
    // auto-flow runs, since the row is fixed.
    json corner = gauge("corner");
    corner["row"] = 1;
    corner["col"] = 1;

    json banner = gauge("banner");
    banner["row"] = 2;
    banner["colSpan"] = 3;

    json page = grid(2, 3, json::array({corner, banner}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 300, 200});
    ASSERT_EQ(items.size(), 2u);

    expectRect(items[0].rect, 0, 0, 100, 100);
    expectRect(items[1].rect, 0, 100, 300, 100);
}

TEST(LayoutTest, PinnedRowSkipsColumnsAlreadyTaken)
{
    json corner = gauge("corner");
    corner["row"] = 1;
    corner["col"] = 1;

    // Row 1 with two columns to find, but column 1 of it is gone.
    json pair = gauge("pair");
    pair["row"] = 1;
    pair["colSpan"] = 2;

    json page = grid(2, 3, json::array({corner, pair}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 300, 200});
    ASSERT_EQ(items.size(), 2u);

    expectRect(items[1].rect, 100, 0, 200, 100);
}

TEST(LayoutTest, PinnedColumnFlowsDownFreeRows)
{
    // The mirror of the pinned row, and the more natural one now that flow is column-major.
    json corner = gauge("corner");
    corner["row"] = 1;
    corner["col"] = 1;

    json column = gauge("column");
    column["col"] = 2;
    column["rowSpan"] = 2;

    json page = grid(2, 3, json::array({corner, column}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 300, 200});
    ASSERT_EQ(items.size(), 2u);

    expectRect(items[1].rect, 100, 0, 100, 200);
}

TEST(LayoutTest, NestedContainersChainTheirRects)
{
    // The worked example from the plan: hand-placed root, grid in the middle of it.
    json inner = grid(1, 2, json::array({gauge("oil"), gauge("water")}));
    inner["center_x"] = 0.5;
    inner["center_y"] = 0.5;
    inner["width"] = 1.0;
    inner["height"] = 0.5;

    json page = absolute(json::array({inner}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 400, 400});
    ASSERT_EQ(items.size(), 2u);

    // The grid occupies the middle half of the page: y from 100 to 300.
    expectRect(items[0].rect, 0, 100, 200, 200);
    expectRect(items[1].rect, 200, 100, 200, 200);
}

TEST(LayoutTest, GridInsideGridInsideAbsolute)
{
    json innermost = grid(2, 1, json::array({gauge("deep_a"), gauge("deep_b")}));
    innermost["row"] = 1;
    innermost["col"] = 2;

    json middle = grid(1, 2, json::array({gauge("shallow"), innermost}));
    middle["center_x"] = 0.5;
    middle["center_y"] = 0.5;
    middle["width"] = 1.0;
    middle["height"] = 1.0;

    json page = absolute(json::array({middle}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 400, 400});
    ASSERT_EQ(items.size(), 3u);

    EXPECT_EQ(channelOf(items[0]), "shallow");
    expectRect(items[0].rect, 0, 0, 200, 400);

    // Right-hand half, split into two rows.
    expectRect(items[1].rect, 200, 0, 200, 200);
    expectRect(items[2].rect, 200, 200, 200, 200);
}

// The legacy path has to keep producing byte-identical layout: this reproduces the arithmetic
// parseGauge() used to do inline (src/ui/page.cpp, before the layout pass existed) against a
// gauge copied straight out of the committed config.json.
TEST(LayoutTest, AbsoluteMatchesTheOldParseGaugeMath)
{
    const float centerXFraction = 0.11279296875f;
    const float centerYFraction = 0.3932019308125502f;
    const float widthFraction = 0.218f;
    const float heightFraction = 0.175f;

    json oilPressure = gauge("OilPress");
    oilPressure["center_x"] = centerXFraction;
    oilPressure["center_y"] = centerYFraction;
    oilPressure["width"] = widthFraction;
    oilPressure["height"] = heightFraction;

    json page = absolute(json::array({oilPressure}));

    auto items = ui::layout::resolve(page, kPage);
    ASSERT_EQ(items.size(), 1u);

    const float centerX = centerXFraction * kPage.width;
    const float centerY = kPage.height - centerYFraction * kPage.height; // y measured from the bottom
    const float width = widthFraction * kPage.width;
    const float height = heightFraction * kPage.height;

    expectRect(items[0].rect, centerX - width / 2.0f, centerY - height / 2.0f, width, height);
}

TEST(LayoutTest, AbsoluteNestsRelativeToItsOwnBounds)
{
    json child = gauge("nested");
    child["center_x"] = 0.5;
    child["center_y"] = 0.5;
    child["width"] = 1.0;
    child["height"] = 1.0;

    json outerChild = absolute(json::array({child}));
    outerChild["center_x"] = 0.75;
    outerChild["center_y"] = 0.5;
    outerChild["width"] = 0.5;
    outerChild["height"] = 0.5;

    json page = absolute(json::array({outerChild}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 400, 400});
    ASSERT_EQ(items.size(), 1u);

    // The inner container fills its parent, which sits in the right-hand half, vertically centred.
    expectRect(items[0].rect, 200, 100, 200, 200);
}

TEST(LayoutTest, NoChildrenYieldsNoItems)
{
    const json emptyGrid = grid(2, 2, json::array());
    const json emptyAbsolute = absolute(json::array());
    const json bare = json::object();
    const json childless = json{{"type", "grid"}};

    EXPECT_TRUE(ui::layout::resolve(emptyGrid, kPage).empty());
    EXPECT_TRUE(ui::layout::resolve(emptyAbsolute, kPage).empty());
    EXPECT_TRUE(ui::layout::resolve(bare, kPage).empty());
    EXPECT_TRUE(ui::layout::resolve(childless, kPage).empty());
}

TEST(LayoutTest, OutOfRangePlacementIsSkippedNotClamped)
{
    json overflowing = gauge("too_wide");
    overflowing["row"] = 1;
    overflowing["col"] = 1;
    overflowing["colSpan"] = 9;

    json page = grid(1, 3, json::array({overflowing, gauge("fine")}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 300, 100});

    // The bad one is dropped; the rest of the page still lays out.
    ASSERT_EQ(items.size(), 1u);
    EXPECT_EQ(channelOf(items[0]), "fine");
}

TEST(LayoutTest, ChildrenBeyondTheLastFreeCellAreDropped)
{
    json page = grid(1, 2, json::array({gauge("a"), gauge("b"), gauge("c")}));

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 200, 100});

    ASSERT_EQ(items.size(), 2u);
    EXPECT_EQ(channelOf(items[0]), "a");
    EXPECT_EQ(channelOf(items[1]), "b");
}

TEST(LayoutTest, GapWiderThanTheContainerClampsToZeroRatherThanGoingNegative)
{
    json page = grid(1, 3, json::array({gauge("a"), gauge("b"), gauge("c")}));
    page["gap"] = 500;

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 100, 100});
    ASSERT_EQ(items.size(), 3u);

    for (const auto& item : items)
    {
        EXPECT_GE(item.rect.width, 0.0f);
        EXPECT_NEAR(item.rect.width, 0.0f, 0.01);
    }
}

TEST(LayoutTest, PaddingLargerThanTheContainerClampsToZero)
{
    json page = grid(1, 1, json::array({gauge("a")}));
    page["padding"] = 500;

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 100, 100});
    ASSERT_EQ(items.size(), 1u);

    EXPECT_NEAR(items[0].rect.width, 0.0f, 0.01);
    EXPECT_NEAR(items[0].rect.height, 0.0f, 0.01);
}

TEST(LayoutTest, MalformedTracksFallBackToASingleTrack)
{
    // A junk "cols" shouldn't take the reload down, just lay out as one column.
    json page = json{{"type", "grid"}, {"cols", "three"}, {"children", json::array({gauge("a")})}};

    auto items = ui::layout::resolve(page, Rectangle{0, 0, 100, 100});
    ASSERT_EQ(items.size(), 1u);
    expectRect(items[0].rect, 0, 0, 100, 100);
}

TEST(LayoutTest, UnknownContainerTypeIsTreatedAsALeaf)
{
    // A typo'd container type falls through to the gauge factory, which reports it. What must
    // not happen is that its children get laid out as if the typo weren't there.
    json typo = json{{"type", "gird"}, {"children", json::array({gauge("hidden")})}};
    typo["center_x"] = 0.5;
    typo["center_y"] = 0.5;
    typo["width"] = 1.0;
    typo["height"] = 1.0;

    json page = absolute(json::array({typo}));

    auto items = ui::layout::resolve(page, kPage);

    ASSERT_EQ(items.size(), 1u);
    EXPECT_EQ(items[0].node->value<std::string>("type", ""), "gird");
}

TEST(LayoutTest, RecursionIsCapped)
{
    // Deeper than ui::layout's cap: the tail of the chain is dropped rather than blowing the
    // stack. Each level fills its parent, so a working resolver would place the leaf exactly.
    json node = gauge("leaf");
    for (int i = 0; i < 40; ++i)
    {
        json wrapper = absolute(json::array({node}));
        wrapper["center_x"] = 0.5;
        wrapper["center_y"] = 0.5;
        wrapper["width"] = 1.0;
        wrapper["height"] = 1.0;
        node = wrapper;
    }

    EXPECT_TRUE(ui::layout::resolve(node, kPage).empty());
}

TEST(LayoutTest, DiagnoseGridReportsUnplacedChildren)
{
    json overflowing = gauge("too_wide");
    overflowing["row"] = 1;
    overflowing["col"] = 1;
    overflowing["colSpan"] = 9;

    auto diagnosis = ui::layout::diagnoseGrid(grid(1, 3, json::array({gauge("fine"), overflowing})));

    ASSERT_EQ(diagnosis.unplaced.size(), 1u);
    EXPECT_EQ(diagnosis.unplaced[0], 1u);
    EXPECT_TRUE(diagnosis.overlapping.empty());
}

TEST(LayoutTest, DiagnoseGridReportsOverlaps)
{
    json first = gauge("first");
    first["row"] = 1;
    first["col"] = 1;

    json second = gauge("second");
    second["row"] = 1;
    second["col"] = 1;

    auto diagnosis = ui::layout::diagnoseGrid(grid(2, 2, json::array({first, second})));

    ASSERT_EQ(diagnosis.overlapping.size(), 1u);
    EXPECT_EQ(diagnosis.overlapping[0], 1u); // the later child is the one flagged
    EXPECT_TRUE(diagnosis.unplaced.empty());
}

TEST(LayoutTest, DiagnoseGridIsQuietOnAHealthyGrid)
{
    auto diagnosis = ui::layout::diagnoseGrid(grid(2, 2, json::array({gauge("a"), gauge("b"), gauge("c")})));

    EXPECT_TRUE(diagnosis.unplaced.empty());
    EXPECT_TRUE(diagnosis.overlapping.empty());
}

TEST(LayoutTest, DiagnoseGridIgnoresNonGrids)
{
    auto diagnosis = ui::layout::diagnoseGrid(absolute(json::array({gauge("a")})));

    EXPECT_TRUE(diagnosis.unplaced.empty());
    EXPECT_TRUE(diagnosis.overlapping.empty());
}

TEST(LayoutTest, IsContainerKnowsTheTwoContainerTypes)
{
    EXPECT_TRUE(ui::layout::isContainer("grid"));
    EXPECT_TRUE(ui::layout::isContainer("absolute"));

    EXPECT_FALSE(ui::layout::isContainer("digital_gauge"));
    EXPECT_FALSE(ui::layout::isContainer("annunciator"));
    EXPECT_FALSE(ui::layout::isContainer(""));
}
