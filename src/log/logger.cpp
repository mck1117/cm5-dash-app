#include "logger.h"

#include "data/channel_manager.h"

#include <filesystem>
#include <iomanip>
#include <iostream>
#include <ranges>
#include <string_view>

using data::Channel;

using std::chrono::duration;
using std::chrono::duration_cast;
using std::chrono::steady_clock;
using std::chrono::system_clock;

namespace
{
// A step smaller than this is left alone. chrony slews far slower than this, and the name only has
// one-second resolution anyway.
constexpr auto clockStepThreshold = std::chrono::milliseconds(500);

std::chrono::system_clock::duration clockOffset(system_clock::time_point systemNow, steady_clock::time_point steadyNow)
{
    return systemNow.time_since_epoch() - duration_cast<system_clock::duration>(steadyNow.time_since_epoch());
}

// The log name for a start time, with -1, -2, ... added if another file already has it. With no RTC
// battery every boot starts at the same stale wall-clock time, so a log that never got renamed (no
// sync that session) would otherwise be truncated by the next boot's. `own` is the logger's current
// path, which doesn't count as taken.
std::string
makeLogFilePath(const std::filesystem::path& logDir, system_clock::time_point start, const std::string& own = {})
{
    auto stem = std::format("{:%Y-%m-%dT%H-%M-%SZ}", std::chrono::time_point_cast<std::chrono::seconds>(start));

    for (int n = 0;; n++)
    {
        std::string candidate = logDir / (n == 0 ? stem + ".log" : std::format("{}-{}.log", stem, n));

        std::error_code ec;
        if (candidate == own || !std::filesystem::exists(candidate, ec))
        {
            return candidate;
        }
    }
}
} // namespace

namespace logging
{

Logger::Logger(const data::ChannelProvider& channelProvider, const std::string& logDir, double logRateHz)
    : logDir_(logDir)
    , openedAt_(steady_clock::now())
    , clockOffset_(clockOffset(system_clock::now(), openedAt_))
    , path_(makeLogFilePath(logDir_, system_clock::time_point(openedAt_.time_since_epoch() + clockOffset_)))
    , channels_(channelProvider.getChannels())
    , logPeriod_(duration_cast<steady_clock::duration>(duration<double>(1.0 / logRateHz)))
    , logRateHz_(logRateHz)
{
    std::cout << std::format("Writing log to {} at {} hz", path_, logRateHz) << std::endl;
    openAndWriteHeader();
    thread_.emplace(&Logger::loop, this);
}

Logger::Logger(const data::ChannelProvider& channelProvider, const std::string& logDir)
    : logDir_(logDir)
    , openedAt_(steady_clock::now())
    , clockOffset_(clockOffset(system_clock::now(), openedAt_))
    , path_(makeLogFilePath(logDir_, system_clock::time_point(openedAt_.time_since_epoch() + clockOffset_)))
    , channels_(channelProvider.getChannels())
{
    std::cout << std::format("Writing log to {}", path_) << std::endl;
    openAndWriteHeader();
}

Logger::~Logger()
{
    running_ = false;
    if (thread_ && thread_->joinable())
    {
        thread_->join();
    }
}

void Logger::openAndWriteHeader()
{
    // A fresh image has no log directory until something makes one: the config's log.dir is the
    // only place that says where it is, so the logger creates it.
    std::error_code ec;
    std::filesystem::create_directories(logDir_, ec);
    if (ec)
    {
        std::cerr << std::format("Couldn't create log directory {}: {}", logDir_.string(), ec.message()) << std::endl;
    }

    logFile_.open(path_, std::ios::trunc | std::ios::out | std::ios::binary);
    if (!logFile_.is_open())
    {
        std::cerr << std::format("Couldn't open log file {}: nothing will be logged", path_) << std::endl;
    }
    writeHeader();
}

std::string Logger::path() const
{
    std::lock_guard lock(pathMutex_);
    return path_;
}

std::optional<double> Logger::averageRowBytes() const
{
    const double average = averageRowBytes_.load();
    if (average <= 0.0)
    {
        return std::nullopt;
    }
    return average;
}

std::optional<double> Logger::estimatedBytesPerSecond() const
{
    const auto average = averageRowBytes();
    if (!average || !logRateHz_)
    {
        return std::nullopt;
    }
    return *average * *logRateHz_;
}

void Logger::checkClock(system_clock::time_point systemNow, steady_clock::time_point steadyNow)
{
    auto offset = clockOffset(systemNow, steadyNow);
    auto step = offset - clockOffset_;
    clockOffset_ = offset;

    if (step < clockStepThreshold && step > -clockStepThreshold)
    {
        return;
    }

    std::lock_guard lock(pathMutex_);

    // Never clobbers another log: a reload within the same second, or a clock that was set back.
    auto newPath = makeLogFilePath(logDir_, system_clock::time_point(openedAt_.time_since_epoch() + offset), path_);
    if (newPath == path_)
    {
        return;
    }

    std::error_code ec;
    // The stream keeps writing through its open descriptor, so renaming needs no reopen.
    std::filesystem::rename(path_, newPath, ec);
    if (ec)
    {
        std::cerr << std::format("Clock stepped, but renaming log {} to {} failed: {}", path_, newPath, ec.message())
                  << std::endl;
        return;
    }

    std::cout << std::format("Clock stepped {}: log renamed {} -> {}",
                             duration_cast<std::chrono::milliseconds>(step),
                             path_,
                             newPath)
              << std::endl;
    path_ = std::move(newPath);
}

void Logger::step()
{
    writeLogLine();
}

void Logger::loop()
{
    auto nextTime = steady_clock::now();

    while (running_)
    {
        std::this_thread::sleep_until(nextTime);

        writeLogLine();
        checkClock(system_clock::now(), steady_clock::now());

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
    line_.str({});
    line_ << std::fixed;

    if (!channels_.empty())
    {
        line_ << std::setprecision(channels_[0]->digits()) << channels_[0]->get().value_or(0);
    }

    for (Channel* ch : channels_ | std::ranges::views::drop(1))
    {
        line_ << '\t';

        if (auto val = ch->get())
        {
            line_ << std::setprecision(ch->digits()) << *val;
        }
    }

    line_ << '\n';

    const std::string_view row = line_.view();
    logFile_.write(row.data(), static_cast<std::streamsize>(row.size()));

    rowCount_++;
    rowBytes_ += row.size();
    averageRowBytes_.store(static_cast<double>(rowBytes_) / static_cast<double>(rowCount_));

    auto now = steady_clock::now();
    if (now - lastFlush_ >= std::chrono::seconds(1))
    {
        logFile_.flush();
        lastFlush_ = now;
    }
}

} // namespace logging
