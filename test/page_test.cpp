#include <gtest/gtest.h>

#include "data/channel_manager.h"
#include "test_helpers.h"
#include "ui/page.h"

#include <nlohmann/json.hpp>

using json = nlohmann::json;

// Covers the wiring between a page's config and the layout pass. What each gauge's rect ends up
// as is layout_test.cpp's job; this is about Page picking the right root and building the gauges
// the tree describes. Page construction needs no window -- only draw() would.

namespace
{

class PageTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        auto provider = std::make_unique<ControllableChannelProvider>();
        provider->addChannel("A", "psi");
        provider->addChannel("B", "degC");
        provider->addChannel("C", "rpm");
        channels_.add(std::move(provider));
    }

    data::ChannelManager channels_;
};

json gauge(const std::string& channel)
{
    return json{{"channel", channel}};
}

json placedGauge(const std::string& channel)
{
    return json{{"channel", channel}, {"center_x", 0.5}, {"center_y", 0.5}, {"width", 0.2}, {"height", 0.2}};
}

} // namespace

TEST_F(PageTest, LegacyGaugesArrayStillBuilds)
{
    json config = {{"name", "legacy"}, {"gauges", json::array({placedGauge("A"), placedGauge("B")})}};

    ui::Page page(config, channels_);

    EXPECT_EQ(page.gaugeCount(), 2u);
}

TEST_F(PageTest, GridLayoutBuildsEveryCell)
{
    json config = {{"name", "grid"},
                   {"layout",
                    {{"type", "grid"},
                     {"rows", 2},
                     {"cols", 2},
                     {"gap", 8},
                     {"children", json::array({gauge("A"), gauge("B"), gauge("C")})}}}};

    ui::Page page(config, channels_);

    EXPECT_EQ(page.gaugeCount(), 3u);
}

TEST_F(PageTest, NestedContainersBuildTheirLeaves)
{
    json inner = {{"type", "grid"}, {"rows", 2}, {"cols", 1}, {"children", json::array({gauge("B"), gauge("C")})}};
    inner["center_x"] = 0.5;
    inner["center_y"] = 0.5;
    inner["width"] = 0.5;
    inner["height"] = 0.5;

    json config = {{"name", "nested"},
                   {"layout", {{"type", "absolute"}, {"children", json::array({placedGauge("A"), inner})}}}};

    ui::Page page(config, channels_);

    // One leaf from the absolute container, two from the grid nested inside it.
    EXPECT_EQ(page.gaugeCount(), 3u);
}

TEST_F(PageTest, LayoutTakesPrecedenceOverGauges)
{
    json config = {{"name", "both"},
                   {"gauges", json::array({placedGauge("A"), placedGauge("B"), placedGauge("C")})},
                   {"layout", {{"type", "grid"}, {"cols", 1}, {"children", json::array({gauge("A")})}}}};

    ui::Page page(config, channels_);

    EXPECT_EQ(page.gaugeCount(), 1u);
}

TEST_F(PageTest, GaugeThatCannotBePlacedIsDroppedNotDrawn)
{
    json overflowing = gauge("B");
    overflowing["row"] = 1;
    overflowing["col"] = 1;
    overflowing["colSpan"] = 9;

    json layout = {{"type", "grid"}, {"rows", 1}, {"cols", 3}};
    layout["children"] = json::array({gauge("A"), overflowing});

    json config = {{"name", "overflow"}, {"layout", layout}};

    ui::Page page(config, channels_);

    // The rest of the page still builds -- one bad span doesn't take the whole page with it.
    EXPECT_EQ(page.gaugeCount(), 1u);
}

TEST_F(PageTest, EmptyAndMissingLayoutsAreHarmless)
{
    json empty = {{"name", "empty"}};
    json noChildren = {{"name", "childless"}, {"layout", {{"type", "grid"}, {"cols", 2}}}};

    EXPECT_EQ(ui::Page(empty, channels_).gaugeCount(), 0u);
    EXPECT_EQ(ui::Page(noChildren, channels_).gaugeCount(), 0u);
}
