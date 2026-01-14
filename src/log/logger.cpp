#include "logger.h"

#include "data/channel_manager.h"

#include <iostream>
#include <ranges>

using data::Channel;

namespace
{
std::string makeLogFilePath()
{
    auto now = std::chrono::system_clock::now();
    auto in_time_t = std::chrono::system_clock::to_time_t(now);
    std::stringstream filename;
    filename << std::put_time(std::localtime(&in_time_t), "%FT%TZ") << ".log";

    return filename.str();
}
}

namespace logging
{

Logger::Logger(const data::ChannelProvider& channelProvider)
    : path_(makeLogFilePath())
    , channels_(channelProvider.getChannels())
    , thread_(&Logger::loop, this)
{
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

    auto nextTime = std::chrono::steady_clock::now();

    while (running_)
    {
        std::this_thread::sleep_until(nextTime);

        writeLogLine();

        nextTime += std::chrono::milliseconds(50);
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
    if (!channels_.empty())
    {
        logFile_ << channels_[0]->get().value_or(0);
    }

    for (Channel* ch : channels_ | std::ranges::views::drop(1))
    {
        logFile_ << '\t' << ch->get().value_or(0);
    }

    logFile_ << '\n';

    logFile_.flush();
}

} // namespace logging