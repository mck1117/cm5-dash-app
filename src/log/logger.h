#pragma once

#include <atomic>
#include <chrono>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace data
{
class Channel;
struct ChannelProvider;
}

namespace logging
{

class Logger
{
public:
    explicit Logger(const data::ChannelProvider& channelProvider, const std::string& logDir, double logRateHz);
    ~Logger();

private:
    const std::string path_;
    const std::vector<data::Channel*> channels_;
    std::chrono::steady_clock::duration logPeriod_;

    std::thread thread_;  // Must be after logPeriod_ - thread uses it immediately

    std::ofstream logFile_;
    std::atomic<bool> running_{true};

    void loop();

    void writeHeader();
    void writeLogLine();
};

} // namespace log