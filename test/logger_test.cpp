#include <gtest/gtest.h>

#include "data/channel.h"
#include "data/channel_manager.h"
#include "log/logger.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

using namespace data;
using namespace logging;
using namespace std::chrono_literals;

// Controllable channel for testing - value can be set/cleared without timeouts
// Thread-safe since logger reads from background thread
class ControllableChannel : public Channel {
public:
    ControllableChannel(const std::string& name, const std::string& unit, size_t digits)
        : Channel(name, unit, digits) {}

    std::optional<double> get() const override {
        std::scoped_lock lock(mutex_);
        return value_;
    }

    void set(double value) {
        std::scoped_lock lock(mutex_);
        value_ = value;
    }

    void clear() {
        std::scoped_lock lock(mutex_);
        value_ = std::nullopt;
    }

private:
    mutable std::mutex mutex_;
    std::optional<double> value_;
};

// Test channel provider with controllable channels
class TestLoggingProvider : public ChannelProviderBase {
public:
    ControllableChannel* addChannel(const std::string& name, const std::string& unit, size_t digits) {
        auto channel = std::make_unique<ControllableChannel>(name, unit, digits);
        ControllableChannel* ptr = channel.get();
        channels_.push_back(std::move(channel));
        return ptr;
    }
};

class LoggerTest : public ::testing::Test {
protected:
    void SetUp() override {
        // Create a unique temp directory for each test
        tempDir_ = std::filesystem::temp_directory_path() /
                   ("logger_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(tempDir_);
    }

    void TearDown() override {
        // Clean up temp directory
        std::filesystem::remove_all(tempDir_);
    }

    std::filesystem::path tempDir_;

    // Helper to find the log file (filename is timestamp-based)
    std::filesystem::path findLogFile() {
        for (const auto& entry : std::filesystem::directory_iterator(tempDir_)) {
            if (entry.path().extension() == ".log") {
                return entry.path();
            }
        }
        return {};
    }

    // Helper to read file contents
    std::string readFile(const std::filesystem::path& path) {
        std::ifstream file(path);
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    // Helper to split string by delimiter
    std::vector<std::string> split(const std::string& str, char delimiter) {
        std::vector<std::string> result;
        std::stringstream ss(str);
        std::string item;
        while (std::getline(ss, item, delimiter)) {
            result.push_back(item);
        }
        return result;
    }

    // Helper to get lines from file content
    std::vector<std::string> getLines(const std::string& content) {
        return split(content, '\n');
    }
};

// =============================================================================
// Basic logging tests
// =============================================================================

TEST_F(LoggerTest, CreatesLogFileInSpecifiedDirectory) {
    TestLoggingProvider provider;
    provider.addChannel("test", "unit", 0);

    {
        Logger logger(provider, tempDir_.string(), 50.0);
        std::this_thread::sleep_for(100ms);
    }

    auto logFile = findLogFile();
    ASSERT_FALSE(logFile.empty()) << "No log file created";
    EXPECT_TRUE(std::filesystem::exists(logFile));
}

TEST_F(LoggerTest, LogFileHasCorrectExtension) {
    TestLoggingProvider provider;
    provider.addChannel("test", "unit", 0);

    {
        Logger logger(provider, tempDir_.string(), 50.0);
        std::this_thread::sleep_for(100ms);
    }

    auto logFile = findLogFile();
    EXPECT_EQ(logFile.extension(), ".log");
}

TEST_F(LoggerTest, WritesHeaderWithChannelNames) {
    TestLoggingProvider provider;
    provider.addChannel("speed", "km/h", 1);
    provider.addChannel("rpm", "RPM", 0);
    provider.addChannel("temp", "°C", 2);

    {
        Logger logger(provider, tempDir_.string(), 50.0);
        std::this_thread::sleep_for(100ms);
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

TEST_F(LoggerTest, WritesHeaderWithChannelUnits) {
    TestLoggingProvider provider;
    provider.addChannel("speed", "km/h", 1);
    provider.addChannel("rpm", "RPM", 0);
    provider.addChannel("temp", "°C", 2);

    {
        Logger logger(provider, tempDir_.string(), 50.0);
        std::this_thread::sleep_for(100ms);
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

TEST_F(LoggerTest, LogsChannelValues) {
    TestLoggingProvider provider;
    auto* speed = provider.addChannel("speed", "km/h", 0);
    auto* rpm = provider.addChannel("rpm", "RPM", 0);

    speed->set(100.0);
    rpm->set(3000.0);

    {
        Logger logger(provider, tempDir_.string(), 100.0);
        std::this_thread::sleep_for(100ms);  // Allow a few log cycles
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    // Should have header (2 lines) + at least one data line
    ASSERT_GE(lines.size(), 3u) << "Expected header + data lines";

    // Check a data line
    auto values = split(lines[2], '\t');
    ASSERT_EQ(values.size(), 2u);
    EXPECT_EQ(values[0], "100");
    EXPECT_EQ(values[1], "3000");
}

TEST_F(LoggerTest, RespectsDigitsPrecision) {
    TestLoggingProvider provider;
    auto* precise = provider.addChannel("precise", "unit", 3);
    auto* integer = provider.addChannel("integer", "unit", 0);

    precise->set(3.14159);
    integer->set(42.999);

    {
        Logger logger(provider, tempDir_.string(), 100.0);
        std::this_thread::sleep_for(100ms);
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);

    auto values = split(lines[2], '\t');
    ASSERT_EQ(values.size(), 2u);
    EXPECT_EQ(values[0], "3.142");  // 3 decimal places
    EXPECT_EQ(values[1], "43");     // 0 decimal places (rounds)
}

TEST_F(LoggerTest, LogsEmptyForMissingValues) {
    TestLoggingProvider provider;
    auto* present = provider.addChannel("present", "unit", 0);
    provider.addChannel("missing", "unit", 0);  // Never set

    present->set(42.0);

    {
        Logger logger(provider, tempDir_.string(), 100.0);
        std::this_thread::sleep_for(100ms);
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);

    // The line should have tab-separated values with empty for missing
    // "42\t" (empty after tab for missing value)
    EXPECT_TRUE(lines[2].find("42\t") != std::string::npos);
}

TEST_F(LoggerTest, FirstChannelMissingLogsZero) {
    TestLoggingProvider provider;
    provider.addChannel("missing_first", "unit", 0);  // Never set
    auto* second = provider.addChannel("second", "unit", 0);

    second->set(100.0);

    {
        Logger logger(provider, tempDir_.string(), 100.0);
        std::this_thread::sleep_for(100ms);
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);

    auto values = split(lines[2], '\t');
    ASSERT_EQ(values.size(), 2u);
    EXPECT_EQ(values[0], "0");    // First channel missing -> 0
    EXPECT_EQ(values[1], "100");
}

TEST_F(LoggerTest, LogsUpdatedValues) {
    TestLoggingProvider provider;
    auto* channel = provider.addChannel("value", "unit", 0);

    channel->set(10.0);

    {
        Logger logger(provider, tempDir_.string(), 50.0);  // 50 Hz = 20ms period
        std::this_thread::sleep_for(50ms);  // Log ~2 lines with value 10

        channel->set(20.0);
        std::this_thread::sleep_for(50ms);  // Log ~2 lines with value 20

        channel->set(30.0);
        std::this_thread::sleep_for(50ms);  // Log ~2 lines with value 30
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    // Should have multiple data lines
    ASSERT_GE(lines.size(), 5u) << "Expected multiple data lines";

    // Find lines with each value
    bool found10 = false, found20 = false, found30 = false;
    for (size_t i = 2; i < lines.size(); ++i) {
        if (lines[i].empty()) continue;
        if (lines[i] == "10") found10 = true;
        if (lines[i] == "20") found20 = true;
        if (lines[i] == "30") found30 = true;
    }

    EXPECT_TRUE(found10) << "Expected to find value 10 logged";
    EXPECT_TRUE(found20) << "Expected to find value 20 logged";
    EXPECT_TRUE(found30) << "Expected to find value 30 logged";
}

// =============================================================================
// Logging rate tests
// =============================================================================

TEST_F(LoggerTest, LogsAtApproximateRate) {
    TestLoggingProvider provider;
    auto* channel = provider.addChannel("test", "unit", 0);
    channel->set(1.0);

    constexpr double logRateHz = 20.0;  // 20 Hz = 50ms period
    constexpr int durationMs = 200;

    {
        Logger logger(provider, tempDir_.string(), logRateHz);
        std::this_thread::sleep_for(std::chrono::milliseconds(durationMs));
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    // Count non-empty data lines (after 2 header lines)
    int dataLines = 0;
    for (size_t i = 2; i < lines.size(); ++i) {
        if (!lines[i].empty()) dataLines++;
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

TEST_F(LoggerTest, HandlesEmptyProvider) {
    TestLoggingProvider provider;
    // No channels added

    {
        Logger logger(provider, tempDir_.string(), 50.0);
        std::this_thread::sleep_for(100ms);
    }

    auto logFile = findLogFile();
    ASSERT_FALSE(logFile.empty());

    // File is created (though may be empty with no channels)
    EXPECT_TRUE(std::filesystem::exists(logFile));
}

TEST_F(LoggerTest, HandlesSingleChannel) {
    TestLoggingProvider provider;
    auto* channel = provider.addChannel("solo", "unit", 1);
    channel->set(42.5);

    {
        Logger logger(provider, tempDir_.string(), 50.0);
        std::this_thread::sleep_for(100ms);
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);
    EXPECT_EQ(lines[0], "solo");
    EXPECT_EQ(lines[1], "unit");
    EXPECT_EQ(lines[2], "42.5");
}

TEST_F(LoggerTest, HandlesNegativeValues) {
    TestLoggingProvider provider;
    auto* channel = provider.addChannel("temp", "°C", 1);
    channel->set(-40.5);

    {
        Logger logger(provider, tempDir_.string(), 50.0);
        std::this_thread::sleep_for(100ms);
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);
    EXPECT_EQ(lines[2], "-40.5");
}

TEST_F(LoggerTest, HandlesVeryLargeValues) {
    TestLoggingProvider provider;
    auto* channel = provider.addChannel("big", "unit", 0);
    channel->set(1e15);

    {
        Logger logger(provider, tempDir_.string(), 50.0);
        std::this_thread::sleep_for(100ms);
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u);
    // Should be formatted as fixed-point
    EXPECT_EQ(lines[2], "1000000000000000");
}

TEST_F(LoggerTest, HandlesVerySmallValues) {
    TestLoggingProvider provider;
    auto* channel = provider.addChannel("small", "unit", 6);
    channel->set(0.000001);

    {
        Logger logger(provider, tempDir_.string(), 50.0);
        std::this_thread::sleep_for(100ms);
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 3u) << "Content was: " << content;
    EXPECT_EQ(lines[2], "0.000001");
}

TEST_F(LoggerTest, LogFileIsFlushedOnEachLine) {
    TestLoggingProvider provider;
    auto* channel = provider.addChannel("test", "unit", 0);
    channel->set(42.0);

    auto logFile = std::filesystem::path{};
    {
        Logger logger(provider, tempDir_.string(), 10.0);  // 10 Hz
        std::this_thread::sleep_for(150ms);  // Should write ~1-2 lines

        logFile = findLogFile();
        ASSERT_FALSE(logFile.empty());

        // Read while logger is still running - should have content due to flush
        auto content = readFile(logFile);
        EXPECT_FALSE(content.empty()) << "Log file should be flushed while logging";
    }
}

TEST_F(LoggerTest, HandlesUnicodeInUnits) {
    TestLoggingProvider provider;
    provider.addChannel("temp", "°C", 1);
    provider.addChannel("angle", "°", 0);

    {
        Logger logger(provider, tempDir_.string(), 50.0);
        std::this_thread::sleep_for(100ms);
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    ASSERT_GE(lines.size(), 2u);

    auto units = split(lines[1], '\t');
    ASSERT_EQ(units.size(), 2u);
    EXPECT_EQ(units[0], "°C");
    EXPECT_EQ(units[1], "°");
}

TEST_F(LoggerTest, ManyChannels) {
    TestLoggingProvider provider;

    for (int i = 0; i < 50; ++i) {
        auto* ch = provider.addChannel("ch" + std::to_string(i), "u" + std::to_string(i), 0);
        ch->set(static_cast<double>(i));
    }

    {
        Logger logger(provider, tempDir_.string(), 50.0);
        std::this_thread::sleep_for(100ms);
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

TEST_F(LoggerTest, LogsEmptyWhenChannelCleared) {
    TestLoggingProvider provider;
    auto* ch1 = provider.addChannel("stable", "unit", 0);
    auto* ch2 = provider.addChannel("toggled", "unit", 0);

    ch1->set(100.0);
    ch2->set(200.0);

    {
        Logger logger(provider, tempDir_.string(), 20.0);  // 20 Hz = 50ms period
        std::this_thread::sleep_for(80ms);  // Log with both values

        ch2->clear();  // Clear ch2
        std::this_thread::sleep_for(80ms);  // Log with ch2 cleared
    }

    auto content = readFile(findLogFile());
    auto lines = getLines(content);

    // Should have some lines where ch2 has a value, and some where it doesn't
    bool foundWithValue = false;
    bool foundWithoutValue = false;

    for (size_t i = 2; i < lines.size(); ++i) {
        const auto& line = lines[i];
        if (line.empty()) continue;

        // Check for line with both values: "100\t200"
        if (line == "100\t200") {
            foundWithValue = true;
        }
        // Check for line with empty second value: "100\t" (ends with tab)
        else if (line == "100\t" || line == "100") {
            // Logger writes "100\t" when second channel is nullopt (nothing after tab)
            // Line might be "100\t" or just "100" depending on how newlines are handled
            foundWithoutValue = true;
        }
    }

    EXPECT_TRUE(foundWithValue) << "Expected at least one line with ch2 value\nFile content:\n" << content;
    EXPECT_TRUE(foundWithoutValue) << "Expected at least one line with ch2 cleared (empty)\nFile content:\n" << content;
}
