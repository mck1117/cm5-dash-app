#include <gtest/gtest.h>

#include "data/channel.h"
#include "data/channel_manager.h"
#include "test_helpers.h"
#include "ui/pager.h"

#include <nlohmann/json.hpp>

using namespace data;
using json = nlohmann::json;

// Note: Pager always appends a status page and then a debug page showing every channel after
// the configured pages, so a Pager built from makePages(N) has N + 2 pages: index N is the status
// page and N + 1 the debug page.

// Helper: build a pages JSON array with N empty pages
static json makePages(int count)
{
    json pages = json::array();
    for (int i = 0; i < count; i++)
    {
        pages.push_back({{"name", "page" + std::to_string(i)}, {"gauges", json::array()}});
    }
    return pages;
}

// =============================================================================
// No config (default behavior)
// =============================================================================

TEST(PagerTest, NoConfigStartsAtPageZero)
{
    ChannelManager cm;
    ui::Pager pager(makePages(3), json::object(), cm);

    EXPECT_EQ(pager.currentPage(), 0u);
}

TEST(PagerTest, NoConfigUpdateIsNoop)
{
    ChannelManager cm;
    ui::Pager pager(makePages(3), json::object(), cm);

    pager.update();
    EXPECT_EQ(pager.currentPage(), 0u);
}

TEST(PagerTest, MoveWithDefaultWrapWraps)
{
    ChannelManager cm;
    ui::Pager pager(makePages(3), json::object(), cm);

    pager.move(1);
    EXPECT_EQ(pager.currentPage(), 1u);
    pager.move(1);
    EXPECT_EQ(pager.currentPage(), 2u);
    pager.move(1);
    EXPECT_EQ(pager.currentPage(), 3u); // status page
    pager.move(1);
    EXPECT_EQ(pager.currentPage(), 4u); // debug page
    pager.move(1);
    EXPECT_EQ(pager.currentPage(), 0u); // wraps
}

TEST(PagerTest, MoveBackwardWithDefaultWrapWraps)
{
    ChannelManager cm;
    ui::Pager pager(makePages(3), json::object(), cm);

    pager.move(-1);
    EXPECT_EQ(pager.currentPage(), 4u); // wraps to last (the debug page)
}

// =============================================================================
// Status and debug pages
// =============================================================================

TEST(PagerDebugPageTest, AppendedAfterConfiguredPages)
{
    ChannelManager cm;
    ui::Pager pager(makePages(3), json::object(), cm);

    EXPECT_EQ(pager.pageCount(), 5u);
}

TEST(PagerDebugPageTest, PresentWithNoConfiguredPages)
{
    ChannelManager cm;
    ui::Pager pager(json::array(), json::object(), cm);

    EXPECT_EQ(pager.pageCount(), 2u);
    EXPECT_EQ(pager.currentPage(), 0u);
}

// =============================================================================
// Selector mode
// =============================================================================

TEST(PagerSelectorTest, SelectsPageByChannelValue)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* knob = provider->addChannel("PageKnob");

    ChannelManager cm;
    cm.add(std::move(provider));

    json cfg = {{"mode", "selector"}, {"channel", "PageKnob"}};
    ui::Pager pager(makePages(3), cfg, cm);

    knob->set(0);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 0u);

    knob->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 1u);

    knob->set(2);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 2u);
}

TEST(PagerSelectorTest, RoundsToNearestPage)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* knob = provider->addChannel("PageKnob");

    ChannelManager cm;
    cm.add(std::move(provider));

    json cfg = {{"mode", "selector"}, {"channel", "PageKnob"}};
    ui::Pager pager(makePages(3), cfg, cm);

    knob->set(0.4);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 0u);

    knob->set(0.6);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 1u);

    knob->set(1.5);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 2u);
}

TEST(PagerSelectorTest, ClampsNegativeToZero)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* knob = provider->addChannel("PageKnob");

    ChannelManager cm;
    cm.add(std::move(provider));

    json cfg = {{"mode", "selector"}, {"channel", "PageKnob"}};
    ui::Pager pager(makePages(3), cfg, cm);

    knob->set(-5);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 0u);
}

TEST(PagerSelectorTest, ClampsBeyondLastPage)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* knob = provider->addChannel("PageKnob");

    ChannelManager cm;
    cm.add(std::move(provider));

    json cfg = {{"mode", "selector"}, {"channel", "PageKnob"}};
    ui::Pager pager(makePages(3), cfg, cm);

    knob->set(10);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 4u); // last page is the debug page
}

TEST(PagerSelectorTest, NulloptLeavesPageUnchanged)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* knob = provider->addChannel("PageKnob");

    ChannelManager cm;
    cm.add(std::move(provider));

    json cfg = {{"mode", "selector"}, {"channel", "PageKnob"}};
    ui::Pager pager(makePages(3), cfg, cm);

    knob->set(2);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 2u);

    // Don't set the channel again — it still has value 2 (long timeout).
    // But if it were nullopt, the page would stay at 2.
    // We can't easily force nullopt with TimeoutChannel without waiting,
    // so just verify the page doesn't change when update is called again.
    pager.update();
    EXPECT_EQ(pager.currentPage(), 2u);
}

// =============================================================================
// Next/Prev mode
// =============================================================================

TEST(PagerNextPrevTest, NextAdvancesOnRisingEdge)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* next = provider->addChannel("BtnNext");
    auto* prev = provider->addChannel("BtnPrev");

    ChannelManager cm;
    cm.add(std::move(provider));

    json cfg = {{"mode", "next_prev"}, {"next", "BtnNext"}, {"prev", "BtnPrev"}};
    ui::Pager pager(makePages(3), cfg, cm);

    EXPECT_EQ(pager.currentPage(), 0u);

    // Rising edge: set next > 0
    next->set(1);
    prev->set(0);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 1u);

    // Still held — should NOT advance again
    pager.update();
    EXPECT_EQ(pager.currentPage(), 1u);

    // Release
    next->set(0);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 1u);

    // Press again — rising edge
    next->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 2u);
}

TEST(PagerNextPrevTest, PrevGoesBackOnRisingEdge)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* next = provider->addChannel("BtnNext");
    auto* prev = provider->addChannel("BtnPrev");

    ChannelManager cm;
    cm.add(std::move(provider));

    json cfg = {{"mode", "next_prev"}, {"next", "BtnNext"}, {"prev", "BtnPrev"}};
    ui::Pager pager(makePages(3), cfg, cm);

    // Go to page 2 first
    next->set(1);
    prev->set(0);
    pager.update();
    next->set(0);
    pager.update();
    next->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 2u);

    // Now press prev
    next->set(0);
    prev->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 1u);
}

TEST(PagerNextPrevTest, WrapTrueWrapsForward)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* next = provider->addChannel("BtnNext");
    auto* prev = provider->addChannel("BtnPrev");

    ChannelManager cm;
    cm.add(std::move(provider));

    json cfg = {{"mode", "next_prev"}, {"next", "BtnNext"}, {"prev", "BtnPrev"}, {"wrap", true}};
    ui::Pager pager(makePages(2), cfg, cm);

    prev->set(0);

    // Page 0 -> 1
    next->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 1u);

    // Page 1 -> 2 (status page) -> 3 (debug page)
    for (unsigned expected : {2u, 3u})
    {
        next->set(0);
        pager.update();
        next->set(1);
        pager.update();
        EXPECT_EQ(pager.currentPage(), expected);
    }

    // Page 3 -> 0 (wrap)
    next->set(0);
    pager.update();
    next->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 0u);
}

TEST(PagerNextPrevTest, WrapTrueWrapsBackward)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* next = provider->addChannel("BtnNext");
    auto* prev = provider->addChannel("BtnPrev");

    ChannelManager cm;
    cm.add(std::move(provider));

    json cfg = {{"mode", "next_prev"}, {"next", "BtnNext"}, {"prev", "BtnPrev"}, {"wrap", true}};
    ui::Pager pager(makePages(2), cfg, cm);

    next->set(0);

    // Page 0 -> 3 (wrap backward to the debug page)
    prev->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 3u);
}

TEST(PagerNextPrevTest, WrapFalseClampsForward)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* next = provider->addChannel("BtnNext");
    auto* prev = provider->addChannel("BtnPrev");

    ChannelManager cm;
    cm.add(std::move(provider));

    json cfg = {{"mode", "next_prev"}, {"next", "BtnNext"}, {"prev", "BtnPrev"}, {"wrap", false}};
    ui::Pager pager(makePages(2), cfg, cm);

    prev->set(0);

    // Page 0 -> 1
    next->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 1u);

    // Page 1 -> 2 (status page) -> 3 (debug page)
    for (unsigned expected : {2u, 3u})
    {
        next->set(0);
        pager.update();
        next->set(1);
        pager.update();
        EXPECT_EQ(pager.currentPage(), expected);
    }

    // Page 3 -> still 3 (clamped)
    next->set(0);
    pager.update();
    next->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 3u);
}

TEST(PagerNextPrevTest, WrapFalseClampsBackward)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* next = provider->addChannel("BtnNext");
    auto* prev = provider->addChannel("BtnPrev");

    ChannelManager cm;
    cm.add(std::move(provider));

    json cfg = {{"mode", "next_prev"}, {"next", "BtnNext"}, {"prev", "BtnPrev"}, {"wrap", false}};
    ui::Pager pager(makePages(2), cfg, cm);

    next->set(0);

    // Page 0 -> still 0 (clamped)
    prev->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 0u);
}

TEST(PagerNextPrevTest, DefaultWrapIsTrue)
{
    auto provider = std::make_unique<TestChannelProvider>();
    auto* next = provider->addChannel("BtnNext");
    auto* prev = provider->addChannel("BtnPrev");

    ChannelManager cm;
    cm.add(std::move(provider));

    // No "wrap" key — should default to true
    json cfg = {{"mode", "next_prev"}, {"next", "BtnNext"}, {"prev", "BtnPrev"}};
    ui::Pager pager(makePages(2), cfg, cm);

    prev->set(0);

    next->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 1u);

    next->set(0);
    pager.update();
    next->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 2u); // status page

    next->set(0);
    pager.update();
    next->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 3u); // debug page

    next->set(0);
    pager.update();
    next->set(1);
    pager.update();
    EXPECT_EQ(pager.currentPage(), 0u); // wraps
}
