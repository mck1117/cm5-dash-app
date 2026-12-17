#include <gtest/gtest.h>

#include "ui/gauges/status_panel.h"

#include <algorithm>

using sysinfo::SystemStatus;

namespace
{

const ui::StatusLine* find(const std::vector<ui::StatusLine>& lines, const std::string& label)
{
    const auto it = std::find_if(lines.begin(), lines.end(), [&](const auto& l) { return l.label == label; });
    return it == lines.end() ? nullptr : &*it;
}

SystemStatus fullStatus()
{
    return SystemStatus{
        .hostname = "raydash",
        .addresses = {{"eth0", "192.168.1.20"}, {"wlan0", "10.42.0.1"}, {"eth0", "192.168.2.20"}},
        .accessPoint = sysinfo::AccessPoint{"raydash", "abcdefgh"},
        .logDisk = sysinfo::DiskUsage{"/home/pi/logs", 10'000'000'000, 4'000'000'000},
        .logBytesPerSecond = 20'000.0,
    };
}

} // namespace

TEST(StatusLinesTest, ShowsAccessPointFirst)
{
    const auto lines = ui::statusLines(fullStatus());

    ASSERT_GE(lines.size(), 2u);
    EXPECT_EQ(lines[0].label, "Wi-Fi");
    EXPECT_EQ(lines[0].value, "raydash");
    EXPECT_EQ(lines[1].label, "Password");
    EXPECT_EQ(lines[1].value, "abcdefgh");
}

TEST(StatusLinesTest, HostnameIncludesMdnsName)
{
    const auto lines = ui::statusLines(fullStatus());
    const auto* line = find(lines, "Hostname");

    ASSERT_NE(line, nullptr);
    EXPECT_NE(line->value.find("raydash.local"), std::string::npos);
}

TEST(StatusLinesTest, OneLinePerAddress)
{
    const auto lines = ui::statusLines(fullStatus());

    const auto count = [&](const std::string& name)
    {
        return std::count_if(lines.begin(), lines.end(), [&](const auto& l) { return l.label == name; });
    };

    EXPECT_EQ(count("eth0"), 2);
    EXPECT_EQ(count("wlan0"), 1);
}

TEST(StatusLinesTest, DiskLineCarriesUsedFraction)
{
    const auto lines = ui::statusLines(fullStatus());
    const auto* line = find(lines, "Log disk");

    ASSERT_NE(line, nullptr);
    EXPECT_EQ(line->value, "4.00 GB free of 10.0 GB");
    ASSERT_TRUE(line->fraction.has_value());
    EXPECT_FLOAT_EQ(*line->fraction, 0.6f);
}

TEST(StatusLinesTest, LogRateWithTimeUntilFull)
{
    const auto lines = ui::statusLines(fullStatus());
    const auto* line = find(lines, "Log rate");

    // 4 GB free at 20 kB/s: 200000 s, 2.3 days
    ASSERT_NE(line, nullptr);
    EXPECT_EQ(line->value, "20.0 kB/s, 72.0 MB/h: full in 2 days");
}

TEST(StatusLinesTest, NoLogRateBeforeTheFirstRow)
{
    auto status = fullStatus();
    status.logBytesPerSecond.reset();

    EXPECT_EQ(find(ui::statusLines(status), "Log rate"), nullptr);
}

TEST(StatusLinesTest, NearlyFullDiskIsRed)
{
    auto status = fullStatus();
    status.logDisk->availableBytes = 100'000'000;

    const auto lines = ui::statusLines(status);
    const auto* line = find(lines, "Log disk");

    ASSERT_NE(line, nullptr);
    const Color red = RED;
    EXPECT_EQ(line->color.r, red.r);
    EXPECT_EQ(line->color.g, red.g);
}

TEST(StatusLinesTest, SaysWhatIsMissing)
{
    const auto lines = ui::statusLines(SystemStatus{});

    ASSERT_NE(find(lines, "Wi-Fi"), nullptr);
    EXPECT_EQ(find(lines, "Wi-Fi")->value, "no access point");
    EXPECT_EQ(find(lines, "Password"), nullptr);
    ASSERT_NE(find(lines, "Network"), nullptr);
    ASSERT_NE(find(lines, "Log disk"), nullptr);
    EXPECT_EQ(find(lines, "Log disk")->value, "not logging");
}

TEST(StatusQrCodesTest, JoinThenOpen)
{
    const auto codes = ui::statusQrCodes(fullStatus(), true);

    ASSERT_EQ(codes.size(), 2u);
    EXPECT_EQ(codes[0].caption, "Join Wi-Fi");
    EXPECT_EQ(codes[0].text, "WIFI:T:WPA;S:raydash;P:abcdefgh;;");
    EXPECT_EQ(codes[1].caption, "Open dash page");
    EXPECT_EQ(codes[1].text, "http://10.42.0.1/");
}

TEST(StatusQrCodesTest, OnlyWhatThereIs)
{
    auto status = fullStatus();
    status.accessPoint.reset();

    // No web interface built: no page to open either
    EXPECT_TRUE(ui::statusQrCodes(status, false).empty());

    const auto codes = ui::statusQrCodes(status, true);
    ASSERT_EQ(codes.size(), 1u);
    EXPECT_EQ(codes[0].caption, "Open dash page");
}

TEST(StatusLinesTest, WebPageLineOnlyWithTheWebInterface)
{
    const auto with = ui::statusLines(fullStatus(), true);
    ASSERT_NE(find(with, "Web page"), nullptr);
    EXPECT_EQ(find(with, "Web page")->value, "http://10.42.0.1/");

    const auto without = ui::statusLines(fullStatus(), false);
    EXPECT_EQ(find(without, "Web page"), nullptr);
}
