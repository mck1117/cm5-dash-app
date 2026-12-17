#include <gtest/gtest.h>

#include "sysinfo/system_status.h"

#include <filesystem>
#include <fstream>
#include <sstream>

using sysinfo::AccessPoint;

namespace
{

std::optional<AccessPoint> parse(const std::string& text)
{
    std::istringstream in(text);
    return sysinfo::parseAccessPoint(in);
}

} // namespace

TEST(AccessPointFileTest, ReadsSsidAndPsk)
{
    const auto ap = parse("ssid=raydash\npsk=abcdefgh\n");

    ASSERT_TRUE(ap.has_value());
    EXPECT_EQ(ap->ssid, "raydash");
    EXPECT_EQ(ap->psk, "abcdefgh");
}

TEST(AccessPointFileTest, IgnoresCommentsBlanksAndWhitespace)
{
    const auto ap = parse("# made by dash-wifi-ap\n\n  ssid = raydash \r\npsk=abcdefgh\nother=1\nnonsense\n");

    ASSERT_TRUE(ap.has_value());
    EXPECT_EQ(ap->ssid, "raydash");
    EXPECT_EQ(ap->psk, "abcdefgh");
}

TEST(AccessPointFileTest, NoSsidIsNoAccessPoint)
{
    EXPECT_FALSE(parse("psk=abcdefgh\n").has_value());
    EXPECT_FALSE(parse("").has_value());
}

TEST(AccessPointFileTest, MissingFileIsNoAccessPoint)
{
    EXPECT_FALSE(sysinfo::readAccessPoint("/nonexistent/wifi-ap.conf").has_value());
}

TEST(DiskUsageTest, MeasuresAnExistingDirectory)
{
    const auto usage = sysinfo::diskUsage(std::filesystem::temp_directory_path());

    ASSERT_TRUE(usage.has_value());
    EXPECT_GT(usage->totalBytes, 0u);
    EXPECT_LE(usage->availableBytes, usage->totalBytes);
    EXPECT_EQ(usage->usedBytes(), usage->totalBytes - usage->availableBytes);
}

TEST(DiskUsageTest, MissingDirectoryIsMeasuredAtItsNearestAncestor)
{
    const auto missing = std::filesystem::temp_directory_path() / "raydash-no-such-dir" / "logs";
    const auto usage = sysinfo::diskUsage(missing);
    const auto parent = sysinfo::diskUsage(std::filesystem::temp_directory_path());

    ASSERT_TRUE(usage.has_value());
    ASSERT_TRUE(parent.has_value());
    EXPECT_EQ(usage->path, missing); // reported as asked, not as probed
    EXPECT_EQ(usage->totalBytes, parent->totalBytes);
}

TEST(DiskUsageTest, EmptyPathIsNotLogging)
{
    EXPECT_FALSE(sysinfo::diskUsage({}).has_value());
}

TEST(FormatBytesTest, ThreeSignificantFiguresInDecimalUnits)
{
    EXPECT_EQ(sysinfo::formatBytes(0), "0 B");
    EXPECT_EQ(sysinfo::formatBytes(999), "999 B");
    EXPECT_EQ(sysinfo::formatBytes(1000), "1.00 kB");
    EXPECT_EQ(sysinfo::formatBytes(1'430'000'000), "1.43 GB");
    EXPECT_EQ(sysinfo::formatBytes(28'900'000'000), "28.9 GB");
    EXPECT_EQ(sysinfo::formatBytes(143'000'000'000), "143 GB");
    EXPECT_EQ(sysinfo::formatBytes(5'000'000'000'000'000), "5000 TB");
}

TEST(FormatDurationTest, LargestUnitAboveOne)
{
    EXPECT_EQ(sysinfo::formatDuration(45), "45 s");
    EXPECT_EQ(sysinfo::formatDuration(12 * 60 + 59), "12 min");
    EXPECT_EQ(sysinfo::formatDuration(31 * 3600), "31 h");
    EXPECT_EQ(sysinfo::formatDuration(47.9 * 3600), "47 h");
    EXPECT_EQ(sysinfo::formatDuration(9 * 86400 + 3600), "9 days");
    EXPECT_EQ(sysinfo::formatDuration(1e12), "9999+ days");
    EXPECT_EQ(sysinfo::formatDuration(-1), "0 s");
}

TEST(WifiQrPayloadTest, WpaNetwork)
{
    EXPECT_EQ(sysinfo::wifiQrPayload({"raydash-q4mb", "vjefixsn"}), "WIFI:T:WPA;S:raydash-q4mb;P:vjefixsn;;");
}

TEST(WifiQrPayloadTest, ReservedCharactersEscaped)
{
    EXPECT_EQ(sysinfo::wifiQrPayload({"pit;lane:1", R"(a\b,"c")"}), R"(WIFI:T:WPA;S:pit\;lane\:1;P:a\\b\,\"c\";;)");
}

TEST(WifiQrPayloadTest, NoPasswordIsOpen)
{
    EXPECT_EQ(sysinfo::wifiQrPayload({"raydash-q4mb", ""}), "WIFI:T:nopass;S:raydash-q4mb;;");
}

TEST(WebPageUrlTest, PrefersTheAccessPoint)
{
    EXPECT_EQ(sysinfo::webPageUrl({{"eth0", "192.168.1.20"}, {"wlan0", "10.42.0.1"}}), "http://10.42.0.1/");
    EXPECT_EQ(sysinfo::webPageUrl({{"eth0", "192.168.1.20"}, {"usb0", "172.16.0.2"}}), "http://192.168.1.20/");
    EXPECT_FALSE(sysinfo::webPageUrl({}).has_value());
}

TEST(CaptureTest, ReadsTheAccessPointFileItIsGiven)
{
    const auto file = std::filesystem::temp_directory_path() / "raydash-status-test-wifi-ap.conf";
    {
        std::ofstream out(file);
        out << "ssid=raydash\npsk=qwertyui\n";
    }

    const auto status = sysinfo::capture({}, file);
    std::filesystem::remove(file);

    ASSERT_TRUE(status.accessPoint.has_value());
    EXPECT_EQ(status.accessPoint->psk, "qwertyui");
    EXPECT_FALSE(status.logDisk.has_value());
    EXPECT_FALSE(status.hostname.empty());
}
