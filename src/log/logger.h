#pragma once

#include <atomic>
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
    explicit Logger(const std::string& path, const data::ChannelProvider& channelProvider);
    ~Logger();

private:
    const std::string path_;
    const std::vector<data::Channel*> channels_;
    std::thread thread_;

    std::ofstream logFile_;
    std::atomic<bool> running_{true};

    void loop();

    void writeHeader();
    void writeLogLine();
};

} // namespace log