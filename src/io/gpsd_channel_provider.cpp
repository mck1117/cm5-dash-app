#include "gpsd_channel_provider.h"

#include <libgpsmm.h>

#include <cmath>
#include <format>
#include <iostream>

namespace io
{

GpsdChannelProvider::GpsdChannelProvider(const nlohmann::json& config)
    : host_(config.value("host", "localhost"))
    , port_(config.value("port", "2947"))
{
    auto addChannel = [this](const std::string& name, const std::string& unit, int timeoutMs, size_t digits)
    {
        auto channel = std::make_unique<data::TimeoutChannel>(name, unit, timeoutMs, digits);
        auto* ptr = channel.get();
        channels_.push_back(std::move(channel));
        return ptr;
    };

    latitude_ = addChannel("gps.latitude", "deg", 2000, 8);
    longitude_ = addChannel("gps.longitude", "deg", 2000, 8);
    altitude_ = addChannel("gps.altitude", "m", 2000, 1);
    speed_ = addChannel("gps.speed", "kph", 2000, 1);
    heading_ = addChannel("gps.heading", "deg", 2000, 1);
    satellites_ = addChannel("gps.satellites", "", 2000, 0);
    eph_ = addChannel("gps.eph", "m", 2000, 1);
    mode_ = addChannel("gps.mode", "", 2000, 0);

    running_ = true;
    thread_ = std::thread(&GpsdChannelProvider::readLoop, this);
}

GpsdChannelProvider::~GpsdChannelProvider()
{
    running_ = false;
    if (thread_.joinable())
    {
        thread_.join();
    }
}

void GpsdChannelProvider::readLoop()
{
    gpsmm gps_rec(host_.c_str(), port_.c_str());

    if (!gps_rec.is_open())
    {
        std::cerr << std::format("gpsd: failed to connect to {}:{}", host_, port_) << std::endl;
        return;
    }

    if (gps_rec.stream(WATCH_ENABLE | WATCH_JSON) == nullptr)
    {
        std::cerr << "gpsd: failed to start streaming" << std::endl;
        return;
    }

    std::cout << std::format("gpsd: connected to {}:{}", host_, port_) << std::endl;

    while (running_)
    {
        if (!gps_rec.waiting(500000)) // 500ms timeout in microseconds
        {
            continue;
        }

        struct gps_data_t* data = gps_rec.read();
        if (data == nullptr)
        {
            std::cerr << "gpsd: read error, disconnecting" << std::endl;
            return;
        }

        // One gpsd report is one measurement: every channel set from it shares one sample time, so
        // latitude and longitude read consistently (data::readConsistent()).
        const auto now = data::now();
        auto set = [now](data::TimeoutChannel* channel, double value)
        {
            channel->set(value, now, now);
        };

        int fixMode = data->fix.mode;
        set(mode_, fixMode);

        // gpsd sends several SKY sentences per cycle; only some carry satellite counts, and the
        // rest zero out satellites_used rather than leaving it at its last value, so this has to
        // be gated on the SATELLITE_SET bit or the channel flickers between the real count and 0.
        if (data->set & SATELLITE_SET)
        {
            set(satellites_, data->satellites_used);
        }

        if (fixMode >= MODE_2D)
        {
            if (std::isfinite(data->fix.latitude))
            {
                set(latitude_, data->fix.latitude);
            }
            if (std::isfinite(data->fix.longitude))
            {
                set(longitude_, data->fix.longitude);
            }
            if (std::isfinite(data->fix.speed))
            {
                set(speed_, data->fix.speed * MPS_TO_KPH);
            }
            if (std::isfinite(data->fix.track))
            {
                set(heading_, data->fix.track);
            }
            if (std::isfinite(data->fix.eph))
            {
                set(eph_, data->fix.eph);
            }
        }

        if (fixMode >= MODE_3D)
        {
            if (std::isfinite(data->fix.altMSL))
            {
                set(altitude_, data->fix.altMSL);
            }
        }
    }
}

} // namespace io
