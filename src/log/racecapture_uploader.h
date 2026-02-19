#pragma once

#include <atomic>
#include <chrono>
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

class RaceCaptureUploader
{
public:
    explicit RaceCaptureUploader(
        const data::ChannelProvider& provider, std::string host, int port, std::string deviceId, double uploadRateHz);

    ~RaceCaptureUploader();

private:
    const std::vector<data::Channel*> channels_;
    const std::string host_;
    const int port_;
    const std::string deviceId_;
    const int uploadRateHz_;
    const std::chrono::steady_clock::duration period_;
    std::atomic<bool> running_{true};
    std::thread thread_;
    int tick_{0};
    const std::chrono::steady_clock::time_point start_{std::chrono::steady_clock::now()};

    void loop();
    int connectWithTimeout(int timeoutSec);
    bool sendLine(int fd, const std::string& s);
    std::string recvLine(int fd);
    bool sendAuth(int fd);
    bool sendMeta(int fd);
    bool sendData(int fd, int tick);
    void processIncoming(int fd, std::string& buf);
};

} // namespace logging
