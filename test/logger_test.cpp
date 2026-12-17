#include <gtest/gtest.h>

#include "data/channel.h"
#include "data/channel_manager.h"
#include "log/logger.h"
#include "test_helpers.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

using namespace data;
using namespace logging;
using namespace std::chrono_literals;

class LoggerTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        // Create a unique temp directory for each test
        tempDir_ = std::filesystem::temp_directory_path() /
                   ("logger_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(tempDir_);
    }

    void TearDown() override
    {
        // Clean up temp directory
        std::filesystem::remove_all(tempDir_);
    }

    std::filesystem::path tempDir_;

    // Helper to find the log file (filename is timestamp-based)
    std::filesystem::path findLogFile()
    {
        for (const auto& entry : std::filesystem::directory_iterator(tempDir_))
        {
            if (entry.path().extension() == ".log")
            {
                return entry.path();
            }
        }
        return {};
    }

    // Helper to read file contents
    std::string readFile(const std::filesystem::path& path)
    {
        std::ifstream file(path);
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    // Helper to split string by delimiter
    std::vector<std::string> split(const std::string& str, char delimiter)
    {
        std::vector<std::string> result;
        std::stringstream ss(str);
        std::string item;
        while (std::getline(ss, item, delimiter))
        {
            result.push_back(item);
        }
        return result;
    }

    // Helper to get lines from file content
    std::vector<std::string> getLines(const std::string& content) { return split(content, '\n'); }
};

// =============================================================================
// Basic logging tests
// =============================================================================

TEST_F(LoggerTest, CreatesLogFileInSpecifiedDirectory)
{
    ControllableChannelProvider provider;
    provider.addChannel("test", "unit", 0);

    {
        Logger logger(provider, tempDir_.string());
    }

    auto logFile = findLogFile();
    ASSERT_FALSE(logFile.empty()) << "No log file created";
    EXPECT_TRUE(std::filesystem::exists(logFile));
}

TEST_F(LoggerTest, LogFileHasCorrectExtension)
{
    ControllableChannelProvider provider;
    provider.addChannel("test", "unit", 0);

    {
        Logger logger(provider, tempDir_.string());
    }

    auto logFile = findLogFile();
    EXPECT_EQ(logFile.extension(), ".log");
}

TEST_F(LoggerTest, WritesHeaderWithChannelNames)
{
    ControllableChannelProvider provider;
    provider.addChannel("speed", "km/h", 1);
    provider.addChannel("rpm", "RPM", 0);
    provider.addChannel("temp", "°C", 2);

    {
        Logger logger(provider, tempDir_.string());
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 2u) << "Expected at least header lines";

    // First line should be channel names
    auto names = split(lines[0], '\t');
    ASSERT_EQ(names.size(), 3u);
    EXPECT_EQ(names[0], "speed");
    EXPECT_EQ(names[1], "rpm");
    EXPECT_EQ(names[2], "temp");
}

TEST_F(LoggerTest, WritesHeaderWithChannelUnits)
{
    ControllableChannelProvider provider;
    provider.addChannel("speed", "km/h", 1);
    provider.addChannel("rpm", "RPM", 0);
    provider.addChannel("temp", "°C", 2);

    {
        Logger logger(provider, tempDir_.string());
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 2u);

    // Second line should be units
    auto units = split(lines[1], '\t');
    ASSERT_EQ(units.size(), 3u);
    EXPECT_EQ(units[0], "km/h");
    EXPECT_EQ(units[1], "RPM");
    EXPECT_EQ(units[2], "°C");
}

// =============================================================================
// Value logging tests
// =============================================================================

TEST_F(LoggerTest, LogsChannelValues)
{
    ControllableChannelProvider provider;
    auto* speed = provider.addChannel("speed", "km/h", 0);
    auto* rpm = provider.addChannel("rpm", "RPM", 0);

    speed->set(100.0);
    rpm->set(3000.0);

    {
        Logger logger(provider, tempDir_.string());
        logger.step();
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    // Should have header (2 lines) + exactly one data line
    ASSERT_GE(lines.size(), 3u) << "Expected header + data lines";

    auto values = split(lines[2], '\t');
    ASSERT_EQ(values.size(), 2u);
    EXPECT_EQ(values[0], "100");
    EXPECT_EQ(values[1], "3000");
}

TEST_F(LoggerTest, RespectsDigitsPrecision)
{
    ControllableChannelProvider provider;
    auto* precise = provider.addChannel("precise", "unit", 3);
    auto* integer = provider.addChannel("integer", "unit", 0);

    precise->set(3.14159);
    integer->set(42.999);

    {
        Logger logger(provider, tempDir_.string());
        logger.step();
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);

    auto values = split(lines[2], '\t');
    ASSERT_EQ(values.size(), 2u);
    EXPECT_EQ(values[0], "3.142"); // 3 decimal places
    EXPECT_EQ(values[1], "43");    // 0 decimal places (rounds)
}

TEST_F(LoggerTest, LogsEmptyForMissingValues)
{
    ControllableChannelProvider provider;
    auto* present = provider.addChannel("present", "unit", 0);
    provider.addChannel("missing", "unit", 0); // Never set

    present->set(42.0);

    {
        Logger logger(provider, tempDir_.string());
        logger.step();
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);

    // The line should have tab-separated values with empty for missing
    // "42\t" (empty after tab for missing value)
    EXPECT_TRUE(lines[2].find("42\t") != std::string::npos);
}

TEST_F(LoggerTest, FirstChannelMissingLogsZero)
{
    ControllableChannelProvider provider;
    provider.addChannel("missing_first", "unit", 0); // Never set
    auto* second = provider.addChannel("second", "unit", 0);

    second->set(100.0);

    {
        Logger logger(provider, tempDir_.string());
        logger.step();
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);

    auto values = split(lines[2], '\t');
    ASSERT_EQ(values.size(), 2u);
    EXPECT_EQ(values[0], "0"); // First channel missing -> 0
    EXPECT_EQ(values[1], "100");
}

TEST_F(LoggerTest, LogsUpdatedValues)
{
    ControllableChannelProvider provider;
    auto* channel = provider.addChannel("value", "unit", 0);

    {
        Logger logger(provider, tempDir_.string());

        channel->set(10.0);
        logger.step();

        channel->set(20.0);
        logger.step();

        channel->set(30.0);
        logger.step();
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    // Header (2 lines) + 3 data lines
    ASSERT_GE(lines.size(), 5u) << "Expected header + 3 data lines";

    EXPECT_EQ(lines[2], "10");
    EXPECT_EQ(lines[3], "20");
    EXPECT_EQ(lines[4], "30");
}

// =============================================================================
// Logging rate tests (threaded - inherently tests timing)
// =============================================================================

TEST_F(LoggerTest, LogsAtApproximateRate)
{
    ControllableChannelProvider provider;
    auto* channel = provider.addChannel("test", "unit", 0);
    channel->set(1.0);

    constexpr double logRateHz = 20.0; // 20 Hz = 50ms period
    constexpr int durationMs = 200;

    {
        Logger logger(provider, tempDir_.string(), logRateHz);
        std::this_thread::sleep_for(std::chrono::milliseconds(durationMs));
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    // Count non-empty data lines (after 2 header lines)
    int dataLines = 0;
    for (size_t i = 2; i < lines.size(); ++i)
    {
        if (!lines[i].empty())
        {
            dataLines++;
        }
    }

    // Expected: durationMs / (1000/logRateHz) = 200 / 50 = 4 lines
    // Allow some tolerance for timing
    int expectedLines = static_cast<int>(durationMs * logRateHz / 1000.0);
    EXPECT_GE(dataLines, expectedLines - 2);
    EXPECT_LE(dataLines, expectedLines + 2);
}

// =============================================================================
// Edge case tests
// =============================================================================

TEST_F(LoggerTest, HandlesEmptyProvider)
{
    ControllableChannelProvider provider;
    // No channels added

    {
        Logger logger(provider, tempDir_.string());
    }

    auto logFile = findLogFile();
    ASSERT_FALSE(logFile.empty());

    // File is created (though may be empty with no channels)
    EXPECT_TRUE(std::filesystem::exists(logFile));
}

TEST_F(LoggerTest, HandlesSingleChannel)
{
    ControllableChannelProvider provider;
    auto* channel = provider.addChannel("solo", "unit", 1);
    channel->set(42.5);

    {
        Logger logger(provider, tempDir_.string());
        logger.step();
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);
    EXPECT_EQ(lines[0], "solo");
    EXPECT_EQ(lines[1], "unit");
    EXPECT_EQ(lines[2], "42.5");
}

TEST_F(LoggerTest, HandlesNegativeValues)
{
    ControllableChannelProvider provider;
    auto* channel = provider.addChannel("temp", "°C", 1);
    channel->set(-40.5);

    {
        Logger logger(provider, tempDir_.string());
        logger.step();
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);
    EXPECT_EQ(lines[2], "-40.5");
}

TEST_F(LoggerTest, HandlesVeryLargeValues)
{
    ControllableChannelProvider provider;
    auto* channel = provider.addChannel("big", "unit", 0);
    channel->set(1e15);

    {
        Logger logger(provider, tempDir_.string());
        logger.step();
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);
    // Should be formatted as fixed-point
    EXPECT_EQ(lines[2], "1000000000000000");
}

TEST_F(LoggerTest, HandlesVerySmallValues)
{
    ControllableChannelProvider provider;
    auto* channel = provider.addChannel("small", "unit", 6);
    channel->set(0.000001);

    {
        Logger logger(provider, tempDir_.string());
        logger.step();
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u) << "Content was: " << content;
    EXPECT_EQ(lines[2], "0.000001");
}

TEST_F(LoggerTest, HandlesUnicodeInUnits)
{
    ControllableChannelProvider provider;
    provider.addChannel("temp", "°C", 1);
    provider.addChannel("angle", "°", 0);

    {
        Logger logger(provider, tempDir_.string());
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 2u);

    auto units = split(lines[1], '\t');
    ASSERT_EQ(units.size(), 2u);
    EXPECT_EQ(units[0], "°C");
    EXPECT_EQ(units[1], "°");
}

TEST_F(LoggerTest, ManyChannels)
{
    ControllableChannelProvider provider;

    for (int i = 0; i < 50; ++i)
    {
        auto* ch = provider.addChannel("ch" + std::to_string(i), "u" + std::to_string(i), 0);
        ch->set(static_cast<double>(i));
    }

    {
        Logger logger(provider, tempDir_.string());
        logger.step();
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);

    // Verify header has all channel names
    auto names = split(lines[0], '\t');
    EXPECT_EQ(names.size(), 50u);

    // Verify data line has all values
    auto values = split(lines[2], '\t');
    EXPECT_EQ(values.size(), 50u);

    // Spot check some values
    EXPECT_EQ(values[0], "0");
    EXPECT_EQ(values[25], "25");
    EXPECT_EQ(values[49], "49");
}

// =============================================================================
// Timeout behavior tests
// =============================================================================

TEST_F(LoggerTest, LogsEmptyWhenChannelCleared)
{
    ControllableChannelProvider provider;
    auto* ch1 = provider.addChannel("stable", "unit", 0);
    auto* ch2 = provider.addChannel("toggled", "unit", 0);

    {
        Logger logger(provider, tempDir_.string());

        ch1->set(100.0);
        ch2->set(200.0);
        logger.step();

        ch2->clear();
        logger.step();
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 4u) << "Expected header + 2 data lines\nContent:\n" << content;

    EXPECT_EQ(lines[2], "100\t200");
    // Second data line: ch1 still set, ch2 cleared (nothing after tab)
    EXPECT_TRUE(lines[3] == "100\t" || lines[3] == "100") << "Expected ch2 to be empty, got: " << lines[3];
}

// =============================================================================
// Clock step (late time sync) tests
// =============================================================================

namespace
{
std::string logName(std::chrono::system_clock::time_point t)
{
    return std::format("{:%Y-%m-%dT%H-%M-%SZ}.log", std::chrono::time_point_cast<std::chrono::seconds>(t));
}

size_t countLogFiles(const std::filesystem::path& dir)
{
    size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir))
    {
        count += entry.path().extension() == ".log";
    }
    return count;
}
} // namespace

TEST_F(LoggerTest, RenamesLogToCorrectedStartWhenClockSteps)
{
    ControllableChannelProvider provider;
    auto* ch = provider.addChannel("test", "unit", 0);

    {
        auto steadyStart = std::chrono::steady_clock::now();
        auto systemStart = std::chrono::system_clock::now();
        Logger logger(provider, tempDir_.string());
        auto originalPath = logger.path();

        ch->set(1.0);
        logger.step();

        // 10 s into the log, the clock is stepped forward an hour: the log really started an hour
        // later than the system clock said when it was opened.
        logger.checkClock(systemStart + 10s + 1h, steadyStart + 10s);

        EXPECT_NE(logger.path(), originalPath);
        EXPECT_FALSE(std::filesystem::exists(originalPath));
        // The logger read the clocks a moment after we did, which can cross a second boundary
        auto name = std::filesystem::path(logger.path()).filename().string();
        EXPECT_TRUE(name == logName(systemStart + 1h) || name == logName(systemStart + 1h + 1s)) << name;

        ch->set(2.0);
        logger.step();
    }

    // Rows written before and after the rename are all in the one, renamed, file.
    ASSERT_EQ(countLogFiles(tempDir_), 1u);
    auto lines = getLines(readFile(findLogFile()));
    ASSERT_GE(lines.size(), 4u);
    EXPECT_EQ(lines[2], "1");
    EXPECT_EQ(lines[3], "2");
}

TEST_F(LoggerTest, DoesNotRenameForSmallClockAdjustments)
{
    ControllableChannelProvider provider;
    provider.addChannel("test", "unit", 0);

    auto steadyStart = std::chrono::steady_clock::now();
    auto systemStart = std::chrono::system_clock::now();
    Logger logger(provider, tempDir_.string());
    auto originalPath = logger.path();

    // Slewing: 100 ms either way is not a step
    logger.checkClock(systemStart + 5s + 100ms, steadyStart + 5s);
    logger.checkClock(systemStart + 6s, steadyStart + 6s);

    EXPECT_EQ(logger.path(), originalPath);
    EXPECT_TRUE(std::filesystem::exists(originalPath));
}

TEST_F(LoggerTest, RenameDoesNotOverwriteAnExistingLog)
{
    ControllableChannelProvider provider;
    provider.addChannel("test", "unit", 0);

    auto steadyStart = std::chrono::steady_clock::now();
    auto systemStart = std::chrono::system_clock::now();
    Logger logger(provider, tempDir_.string());

    // Occupy both names the rename could pick
    std::ofstream(tempDir_ / logName(systemStart - 1h)) << "other";
    std::ofstream(tempDir_ / logName(systemStart - 1h + 1s)) << "other";

    logger.checkClock(systemStart + 1s - 1h, steadyStart + 1s);

    auto name = std::filesystem::path(logger.path()).filename().string();
    EXPECT_TRUE(name == logName(systemStart - 1h).replace(20, 4, "-1.log") ||
                name == logName(systemStart - 1h + 1s).replace(20, 4, "-1.log"))
        << name;
    EXPECT_EQ(readFile(tempDir_ / logName(systemStart - 1h)), "other");
    EXPECT_EQ(readFile(tempDir_ / logName(systemStart - 1h + 1s)), "other");
}

// Without an RTC battery every boot starts at the same stale time, so a new log can be opened under
// the name of one from a previous boot that never got renamed.
TEST_F(LoggerTest, OpeningDoesNotOverwriteAnExistingLog)
{
    ControllableChannelProvider provider;
    provider.addChannel("test", "unit", 0);

    auto systemStart = std::chrono::system_clock::now();
    for (auto t : {systemStart, systemStart + 1s})
    {
        std::ofstream(tempDir_ / logName(t)) << "previous boot";
    }

    {
        Logger logger(provider, tempDir_.string());
        EXPECT_EQ(std::filesystem::path(logger.path()).filename().string().substr(20), "-1.log") << logger.path();
    }

    EXPECT_EQ(readFile(tempDir_ / logName(systemStart)), "previous boot");
    EXPECT_EQ(countLogFiles(tempDir_), 3u);
}

// =============================================================================
// Write rate estimate
// =============================================================================

TEST_F(LoggerTest, AverageRowBytesIsTheMeanDataRowSize)
{
    ControllableChannelProvider provider;
    auto* speed = provider.addChannel("speed", "km/h", 0);
    auto* rpm = provider.addChannel("rpm", "RPM", 0);

    Logger logger(provider, tempDir_.string());
    EXPECT_FALSE(logger.averageRowBytes().has_value());

    speed->set(100.0); // "100\t3000\n": 9 bytes
    rpm->set(3000.0);
    logger.step();
    EXPECT_DOUBLE_EQ(logger.averageRowBytes().value(), 9.0);

    speed->set(5.0); // "5\t3000\n": 7 bytes
    logger.step();
    EXPECT_DOUBLE_EQ(logger.averageRowBytes().value(), 8.0);
}

TEST_F(LoggerTest, SteppedModeHasNoRateEstimate)
{
    ControllableChannelProvider provider;
    provider.addChannel("speed", "km/h", 0)->set(100.0);

    Logger logger(provider, tempDir_.string());
    logger.step();

    EXPECT_TRUE(logger.averageRowBytes().has_value());
    EXPECT_FALSE(logger.estimatedBytesPerSecond().has_value());
}

TEST_F(LoggerTest, ThreadedRateEstimateIsRowSizeTimesRate)
{
    ControllableChannelProvider provider;
    provider.addChannel("speed", "km/h", 0)->set(100.0); // "100\n": 4 bytes

    Logger logger(provider, tempDir_.string(), 50.0);

    // The first row is written as soon as the thread starts
    for (int i = 0; i < 100 && !logger.estimatedBytesPerSecond(); i++)
    {
        std::this_thread::sleep_for(10ms);
    }

    ASSERT_TRUE(logger.estimatedBytesPerSecond().has_value());
    EXPECT_DOUBLE_EQ(*logger.estimatedBytesPerSecond(), 4.0 * 50.0);
}

// =============================================================================
// Log directory
// =============================================================================

TEST_F(LoggerTest, CreatesAMissingLogDirectory)
{
    ControllableChannelProvider provider;
    provider.addChannel("speed", "km/h", 0)->set(100.0);

    const auto nested = tempDir_ / "not" / "there" / "yet";
    std::string path;
    {
        Logger logger(provider, nested.string());
        logger.step();
        path = logger.path();
    }

    ASSERT_TRUE(std::filesystem::is_directory(nested));
    EXPECT_EQ(std::filesystem::path(path).parent_path(), nested);

    const auto lines = getLines(readFile(path));
    ASSERT_GE(lines.size(), 3u); // name and unit headers, then the row
    EXPECT_EQ(lines[2], "100");
}
