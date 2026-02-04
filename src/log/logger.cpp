#include "logger.h"

#include "data/channel_manager.h"

#include <filesystem>
#include <iostream>
#include <ranges>

using data::Channel;

using std::chrono::duration;
using std::chrono::duration_cast;
using std::chrono::steady_clock;

namespace
{
std::string makeLogFilePath(const std::filesystem::path& logDir)
{
    auto now = std::chrono::time_point_cast<std::chrono::seconds>(std::chrono::system_clock::now());

    return logDir / std::format("{:%Y-%m-%dT%H-%M-%SZ}.log", now);
}
}

namespace logging
{

Logger::Logger(const data::ChannelProvider& channelProvider, const std::string& logDir, double logRateHz)
    : path_(makeLogFilePath(logDir))
    , channels_(channelProvider.getChannels())
    , thread_(&Logger::loop, this)
    , logPeriod_(duration_cast<steady_clock::duration>(duration<double>(1.0 / logRateHz)))
{
    std::cout << std::format("Writing log to {} at {} hz", path_, logRateHz) << std::endl;
}

Logger::~Logger()
{
    if (running_)
    {
        running_ = false;
        if (thread_.joinable())
        {
            thread_.join();
        }
    }
}

void Logger::loop()
{
    logFile_.open(path_, std::ios::trunc | std::ios::out);

    writeHeader();

    auto nextTime = steady_clock::now();

    while (running_)
    {
        std::this_thread::sleep_until(nextTime);

        writeLogLine();

        nextTime += logPeriod_;
    }
}

void Logger::writeHeader()
{
    std::stringstream firstLine;
    std::stringstream secondLine;

    if (!channels_.empty())
    {
        firstLine << channels_[0]->name();
        secondLine << channels_[0]->units();
    }

    for (Channel* ch : channels_ | std::ranges::views::drop(1))
    {
        firstLine << '\t' << ch->name();
        secondLine << '\t' << ch->units();
    }

    logFile_ << firstLine.rdbuf() << '\n' << secondLine.rdbuf() << '\n';
}

void Logger::writeLogLine()
{
    logFile_ << std::fixed;

    if (!channels_.empty())
    {
        logFile_ << std::setprecision(channels_[0]->digits()) << channels_[0]->get().value_or(0);
    }

    for (Channel* ch : channels_ | std::ranges::views::drop(1))
    {
        logFile_ << '\t';

        if (auto val = ch->get())
        {
            logFile_ << std::setprecision(ch->digits()) << *val;
        }
    }

    logFile_ << '\n';

    // Flush on every line as we could get killed/lose power
    logFile_.flush();
}

} // namespace logging