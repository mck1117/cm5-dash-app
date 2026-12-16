#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace data
{
class Channel;
struct ChannelProvider;
} // namespace data

namespace logging
{

class Logger
{
public:
    // Threaded mode: logs at logRateHz in a background thread
    explicit Logger(const data::ChannelProvider& channelProvider, const std::string& logDir, double logRateHz);

    // Stepped mode: no background thread, caller drives via step()
    explicit Logger(const data::ChannelProvider& channelProvider, const std::string& logDir);

    ~Logger();

    // Write one log line (stepped mode only)
    void step();

    // The log file's current path. It can change while logging: see checkClock().
    std::string path() const;

    // The file is named for the system time it was opened, but at boot the system clock may not be
    // synced yet (chrony steps it once GPS/NTP arrive, possibly after logging started). So the
    // threaded logger calls this every tick: if the system clock has stepped against the steady
    // clock since the last call, the open file is renamed to its start time on the corrected clock.
    // Rows aren't rewritten. Public so tests can feed it a stepped clock.
    void checkClock(std::chrono::system_clock::time_point systemNow, std::chrono::steady_clock::time_point steadyNow);

private:
    const std::filesystem::path logDir_;
    const std::chrono::steady_clock::time_point openedAt_;
    std::chrono::system_clock::duration clockOffset_; // system - steady, at the last check

    mutable std::mutex pathMutex_;
    std::string path_;

    const std::vector<data::Channel*> channels_;
    std::chrono::steady_clock::duration logPeriod_{};

    std::ofstream logFile_;
    std::chrono::steady_clock::time_point lastFlush_{};
    std::atomic<bool> running_{true};

    std::optional<std::thread> thread_;

    void openAndWriteHeader();
    void loop();

    void writeHeader();
    void writeLogLine();
};

} // namespace logging
