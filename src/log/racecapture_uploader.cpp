#include "racecapture_uploader.h"

#include "data/channel_manager.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <iostream>
#include <vector>

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

using std::chrono::duration;
using std::chrono::duration_cast;
using std::chrono::steady_clock;

namespace
{

void sleepInChunks(std::atomic<bool>& running, std::chrono::milliseconds total)
{
    constexpr auto chunk = std::chrono::milliseconds(100);
    auto remaining = total;
    while (running && remaining > std::chrono::milliseconds(0))
    {
        auto sleep = std::min(chunk, remaining);
        std::this_thread::sleep_for(sleep);
        remaining -= sleep;
    }
}

#define NORM_NAME(in, out)                                                                                             \
    if (name == in)                                                                                                    \
    {                                                                                                                  \
        return out;                                                                                                    \
    }

std::string normalizeChannelName(const std::string& name)
{
    NORM_NAME("lap.distanceFromStart", "Distance");
    NORM_NAME("lap.number", "LapCount");
    NORM_NAME("lap.currentTime", "ElapsedTime");
    NORM_NAME("lap.lastTime", "LapTime");
    NORM_NAME("lap.bestTime", "BestLap");
    NORM_NAME("lap.predictedTime", "PredTime");
    NORM_NAME("lap.deltaFromBest", "LapDelta");

    NORM_NAME("Time", "Interval");

    return name;
}

double normalizeChannelValue(const std::string& name, double value)
{
    // RaceCapture expects lap/sector times in decimal minutes; we store them in seconds
    if (name == "lap.currentTime" || name == "lap.lastTime" || name == "lap.bestTime" || name == "lap.predictedTime" ||
        name == "lap.deltaFromBest")
    {
        return value / 60.0;
    }

    // Racecapture expects distance in miles
    if (name == "lap.distanceFromStart")
    {
        return value / 1609.34;
    }

    // Racecapture expects UTC channel in tenths of a second
    if (name == "Utc")
    {
        return value * 10;
    }

    // Time (sec) -> Interval (ms)
    if (name == "Time")
    {
        return uint64_t(value * 1000);
    }

    return value;
}

} // namespace

namespace logging
{

RaceCaptureUploader::RaceCaptureUploader(
    const data::ChannelProvider& provider, std::string host, int port, std::string deviceId, double uploadRateHz)
    : channels_(provider.getChannels())
    , host_(std::move(host))
    , port_(port)
    , deviceId_(std::move(deviceId))
    , uploadRateHz_(static_cast<int>(uploadRateHz))
    , period_(duration_cast<steady_clock::duration>(duration<double>(1.0 / uploadRateHz)))
    , thread_(&RaceCaptureUploader::loop, this)
{
    std::cerr << "RaceCaptureUploader: streaming to " << host_ << ":" << port_ << "\n";
}

RaceCaptureUploader::~RaceCaptureUploader()
{
    running_ = false;
    if (thread_.joinable())
    {
        thread_.join();
    }
}

void RaceCaptureUploader::loop()
{
    while (running_)
    {
        int fd = connectWithTimeout(5);
        if (fd == -1)
        {
            std::cerr << "RaceCaptureUploader: connect failed, retrying in 2s\n";
            sleepInChunks(running_, std::chrono::seconds(2));
            continue;
        }

        struct timeval tv;
        tv.tv_sec = 5;
        tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

        if (!sendAuth(fd))
        {
            std::cerr << "RaceCaptureUploader: failed to send auth\n";
            close(fd);
            sleepInChunks(running_, std::chrono::seconds(2));
            continue;
        }

        auto authResp = recvLine(fd);
        if (authResp.find("\"status\":\"ok\"") == std::string::npos)
        {
            std::cerr << "RaceCaptureUploader: auth rejected: " << authResp << "\n";
            close(fd);
            sleepInChunks(running_, std::chrono::seconds(2));
            continue;
        }

        // Seed tick from server's last confirmed tick so we resume seamlessly
        try
        {
            const auto j = nlohmann::json::parse(authResp);
            if (j.contains("lt"))
            {
                tick_ = j["lt"].get<int>() + 1;
                std::cerr << "RaceCaptureUploader: seeding tick to " << tick_ << "\n";
            }
        }
        catch (const nlohmann::json::exception&)
        {
        }

        if (!sendMeta(fd))
        {
            std::cerr << "RaceCaptureUploader: failed to send meta\n";
            close(fd);
            sleepInChunks(running_, std::chrono::seconds(2));
            continue;
        }

        std::cerr << "RaceCaptureUploader: connected, streaming " << channels_.size() << " channels\n";

        std::string incomingBuf;
        auto nextSend = steady_clock::now();

        while (running_)
        {
            std::this_thread::sleep_until(nextSend);
            nextSend += period_;

            if (!sendData(fd, tick_++))
            {
                break;
            }

            processIncoming(fd, incomingBuf);
        }

        close(fd);
        std::cerr << "RaceCaptureUploader: disconnected\n";
        sleepInChunks(running_, std::chrono::seconds(1));
    }
}

int RaceCaptureUploader::connectWithTimeout(int timeoutSec)
{
    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    std::string portStr = std::to_string(port_);
    struct addrinfo* res = nullptr;
    int gaRet = getaddrinfo(host_.c_str(), portStr.c_str(), &hints, &res);
    if (gaRet != 0)
    {
        std::cerr << "RaceCaptureUploader: getaddrinfo: " << gai_strerror(gaRet) << "\n";
        return -1;
    }

    int fd = -1;
    for (struct addrinfo* ai = res; ai != nullptr; ai = ai->ai_next)
    {
        int sock = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (sock == -1)
        {
            continue;
        }

        int flags = fcntl(sock, F_GETFL, 0);
        if (flags == -1)
        {
            close(sock);
            continue;
        }

        if (fcntl(sock, F_SETFL, flags | O_NONBLOCK) == -1)
        {
            close(sock);
            continue;
        }

        int ret = connect(sock, ai->ai_addr, ai->ai_addrlen);
        if (ret == 0)
        {
            // Connected immediately (e.g. loopback)
            if (fcntl(sock, F_SETFL, flags) == -1)
            {
                close(sock);
                continue;
            }
            fd = sock;
            break;
        }

        if (errno != EINPROGRESS)
        {
            close(sock);
            continue;
        }

        fd_set writefds;
        FD_ZERO(&writefds);
        FD_SET(sock, &writefds);

        struct timeval tv;
        tv.tv_sec = timeoutSec;
        tv.tv_usec = 0;

        int selRet = select(sock + 1, nullptr, &writefds, nullptr, &tv);
        if (selRet <= 0)
        {
            close(sock);
            continue;
        }

        int sockErr = 0;
        socklen_t sockErrLen = sizeof(sockErr);
        if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &sockErr, &sockErrLen) == -1 || sockErr != 0)
        {
            close(sock);
            continue;
        }

        if (fcntl(sock, F_SETFL, flags) == -1)
        {
            close(sock);
            continue;
        }

        fd = sock;
        break;
    }

    freeaddrinfo(res);
    return fd;
}

bool RaceCaptureUploader::sendLine(int fd, const std::string& s)
{
    std::string line = s + '\n';
    ssize_t sent = send(fd, line.c_str(), line.size(), 0);
    return sent == static_cast<ssize_t>(line.size());
}

std::string RaceCaptureUploader::recvLine(int fd)
{
    std::string result;
    char c = '\0';
    while (true)
    {
        ssize_t n = recv(fd, &c, 1, 0);
        if (n <= 0)
        {
            return "";
        }
        if (c == '\n')
        {
            break;
        }
        result += c;
    }
    return result;
}

bool RaceCaptureUploader::sendAuth(int fd)
{
    nlohmann::json j;
    j["cmd"]["auth"]["deviceId"] = deviceId_;
    j["cmd"]["auth"]["apiVer"] = 1.1;
    return sendLine(fd, j.dump());
}

bool RaceCaptureUploader::sendMeta(int fd)
{
    nlohmann::json metaArray = nlohmann::json::array();
    for (const data::Channel* ch : channels_)
    {
        nlohmann::json entry;
        entry["nm"] = normalizeChannelName(ch->name());
        entry["ut"] = ch->units();
        entry["prec"] = ch->digits();
        entry["sr"] = uploadRateHz_;
        // entry["min"] = 0;
        // entry["max"] = 0;
        metaArray.push_back(std::move(entry));
    }

    nlohmann::json j;
    j["s"]["meta"] = std::move(metaArray);
    return sendLine(fd, j.dump());
}

bool RaceCaptureUploader::sendData(int fd, int tick)
{
    nlohmann::json dataArray = nlohmann::json::array();

    // One uint32 bitmask per 32 channels; always at least one.
    // Bit N within bitmask[N/32] is set when channel N has a valid value.
    // Bitmasks are appended after all channel values, matching the firmware's
    // api_send_sample_record() encoding.
    const size_t numBitmasks = std::max(size_t{1}, (channels_.size() + 31) / 32);
    std::vector<uint32_t> bitmasks(numBitmasks, 0);

    for (size_t i = 0; i < channels_.size(); ++i)
    {
        const auto val = channels_[i]->get();
        if (val)
        {
            bitmasks[i / 32] |= (1u << (i % 32));
            dataArray.push_back(normalizeChannelValue(channels_[i]->name(), *val));
        }
    }

    for (const uint32_t mask : bitmasks)
    {
        dataArray.push_back(mask);
    }

    nlohmann::json j;
    j["s"]["d"] = std::move(dataArray);
    j["s"]["t"] = tick;
    return sendLine(fd, j.dump());
}

void RaceCaptureUploader::processIncoming(int fd, std::string& buf)
{
    // Non-blocking drain into line buffer
    char chunk[512];
    ssize_t n;
    while ((n = recv(fd, chunk, sizeof(chunk), MSG_DONTWAIT)) > 0)
    {
        buf.append(chunk, static_cast<size_t>(n));
    }

    // Process any complete lines
    size_t pos;
    while ((pos = buf.find('\n')) != std::string::npos)
    {
        std::string line = buf.substr(0, pos);
        buf.erase(0, pos + 1);
        if (line.empty())
        {
            continue;
        }

        try
        {
            const auto j = nlohmann::json::parse(line);
            if (j.contains("hb"))
            {
                // Server heartbeat: extract confirmed tick, then reply with our uptime
                int lt = 0;
                const auto& hb = j["hb"];
                if (hb.is_object() && hb.contains("lt"))
                {
                    lt = hb["lt"].get<int>();
                }

                const auto uptimeSec =
                    static_cast<int>(duration_cast<std::chrono::seconds>(steady_clock::now() - start_).count());

                nlohmann::json reply;
                reply["hb"] = uptimeSec;
                if (!sendLine(fd, reply.dump()))
                {
                    std::cerr << "RaceCaptureUploader: failed to send heartbeat reply\n";
                }
                else
                {
                    std::cerr << "RaceCaptureUploader: hb server_lt=" << lt << " uptime=" << uptimeSec << "\n";
                }
            }
            // All other server messages (API commands, alerts, etc.) are silently ignored
        }
        catch (const nlohmann::json::exception&)
        {
            std::cerr << "RaceCaptureUploader: unparseable server message: " << line << "\n";
        }
    }
}

} // namespace logging
