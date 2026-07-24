#include <gtest/gtest.h>

#include "data/channel_manager.h"
#include "test_helpers.h"
#include "ui/gauges/channel_table.h"

using namespace data;

namespace
{

// A 720p page, matching the default PageDimensions the pager builds the debug page with.
constexpr Vector2 kOrigin = {0.0f, 0.0f};
constexpr Vector2 kPageSize = {1280.0f, 720.0f};

// Anything from a couple of channels to a CAN bus dumping everything it has.
const std::vector<int> kChannelCounts = {1, 2, 5, 17, 40, 99, 200};

void fill(ChannelManager& manager, int channelCount)
{
    auto provider = std::make_unique<TestChannelProvider>();

    for (int i = 0; i < channelCount; i++)
    {
        provider->addChannel("channel" + std::to_string(i));
    }

    manager.add(std::move(provider));
}

} // anonymous namespace

TEST(ChannelTableTest, GridHoldsEveryChannel)
{
    for (int count : kChannelCounts)
    {
        ChannelManager cm;
        fill(cm, count);

        ui::ChannelTable table(cm, kOrigin, kPageSize);

        EXPECT_GE(table.rows() * table.columns(), count) << "channel count: " << count;

        // Column-major fill, so the last channel lands in column (count - 1) / rows.
        // It has to stay on the page.
        EXPECT_LT((count - 1) / table.rows(), table.columns()) << "channel count: " << count;
    }
}

TEST(ChannelTableTest, GridHasNoEmptyColumns)
{
    for (int count : kChannelCounts)
    {
        ChannelManager cm;
        fill(cm, count);

        ui::ChannelTable table(cm, kOrigin, kPageSize);

        // Filling column-major, the last column is only reached if the preceding ones are
        // full -- otherwise part of the page would be blank while cells stay cramped.
        EXPECT_LT(table.rows() * (table.columns() - 1), count) << "channel count: " << count;
    }
}

TEST(ChannelTableTest, EmptyProviderIsHarmless)
{
    ChannelManager cm;
    ui::ChannelTable table(cm, kOrigin, kPageSize);

    EXPECT_EQ(table.rows(), 1);
    EXPECT_EQ(table.columns(), 1);
}

TEST(ChannelTableTest, ZeroSizedAreaIsHarmless)
{
    ChannelManager cm;
    fill(cm, 10);

    ui::ChannelTable table(cm, kOrigin, {0.0f, 0.0f});

    EXPECT_EQ(table.rows(), 1);
    EXPECT_EQ(table.columns(), 1);
}
