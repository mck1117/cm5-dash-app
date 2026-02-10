#pragma once

#include <atomic>
#include <chrono>
#include <fstream>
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

    const std::string& path() const { return path_; }

private:
    const std::string path_;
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
