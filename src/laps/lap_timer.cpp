#include "lap_timer.h"

#include <fstream>
#include <iostream>
#include <sstream>

using std::chrono::steady_clock;

namespace
{
template<typename Clock, typename Duration>
auto lerp(std::chrono::time_point<Clock, Duration> A,
          std::chrono::time_point<Clock, Duration> B,
          double x)
{
    auto duration = B - A;
    // auto interpolated_duration = duration * x;
        auto interpolated_duration = std::chrono::duration_cast<Duration>(duration * x);
    return A + interpolated_duration;
}

data::TimeoutChannel* makeChannel(std::vector<std::unique_ptr<data::Channel>>& channels,
                                   const std::string& name, const std::string& unit,
                                   int timeoutMs, size_t digits)
{
    auto channel = std::make_unique<data::TimeoutChannel>(name, unit, timeoutMs, digits);
    auto channelPtr = channel.get();
    channels.push_back(std::move(channel));
    return channelPtr;
}
}

namespace lap_timer
{

// 24 hours in milliseconds - effectively "never expires"
static constexpr int kNoExpire = 24 * 60 * 60 * 1000;

LapTimer::LapTimer(std::function<std::optional<Vector2>()> getPosition, TrackPositionFinder tpf)
    : getPosition_(std::move(getPosition))
    , tpf_(std::move(tpf))
    // Track position channels
    , trackFractionChannel_(*makeChannel(channels_, "lap.trackFraction", "", 1000, 3))
    , distanceFromStartChannel_(*makeChannel(channels_, "lap.distanceFromStart", "m", 1000, 1))
    , crossTrackChannel_(*makeChannel(channels_, "lap.crossTrack", "m", 1000, 2))
    , positionXChannel_(*makeChannel(channels_, "lap.positionX", "m", 1000, 1))
    , positionYChannel_(*makeChannel(channels_, "lap.positionY", "m", 1000, 1))
    // Lap timing channels
    , lapNumberChannel_(*makeChannel(channels_, "lap.number", "", kNoExpire, 0))
    , currentTimeChannel_(*makeChannel(channels_, "lap.currentTime", "sec", 1000, 3))
    , lastTimeChannel_(*makeChannel(channels_, "lap.lastTime", "sec", kNoExpire, 3))
    , bestTimeChannel_(*makeChannel(channels_, "lap.bestTime", "sec", kNoExpire, 3))
{
}

void LapTimer::update()
{
    auto currentTime = steady_clock::now();

    auto trackPosition = updatePosition();
    if (!trackPosition) {
        return;
    }

    // Update lap number channel
    lapNumberChannel_.set(static_cast<double>(lapCount_));

    // Update current lap time if we have a start time
    if (lapStartTime_)
    {
        auto elapsed = std::chrono::duration<double>(currentTime - *lapStartTime_).count();
        currentTimeChannel_.set(elapsed);
    }

    // We just crossed the start/finish line
    if (trackPosition->trackFraction < 0.1 && lastLapFraction_ > 0.9)
    {
        // Interpolate exactly when we crossed start/finish

        // How far from start/finish was the last sample
        auto lastResidual = 1 - lastLapFraction_;

        // Total distance between the last position and the current position
        auto lastInterval = lastResidual + trackPosition->trackFraction;

        // How far between the last two segments were we when we crossed the line?
        auto startFinishFrac = lastResidual / lastInterval;

        // Interpolate between the last point and current point to determine the instant we crossed the line
        steady_clock::time_point crossTime = lerp(lastSampleTime_, currentTime, startFinishFrac);

        if (lapStartTime_)
        {
            // Only compute lap time after we've started a lap
            auto lapTime = std::chrono::duration<double>(crossTime - *lapStartTime_).count();

            std::cout << std::format("Lap {} time {}", lapCount_, lapTime) << std::endl;

            // Update lap time channels
            lastLapTime_ = lapTime;
            lastTimeChannel_.set(lastLapTime_);

            if (bestLapTime_ == 0 || lapTime < bestLapTime_)
            {
                bestLapTime_ = lapTime;
                bestTimeChannel_.set(bestLapTime_);
            }

            lapCount_++;
        }
        else
        {
            std::cout << "crossed start finish on first lap" << std::endl;

            lapCount_ = 0;
        }

        lapStartTime_ = crossTime;
    }

    lastLapFraction_ = trackPosition->trackFraction;
    lastSampleTime_ = currentTime;
}

std::optional<FindPositionResult> LapTimer::updatePosition()
{
    auto position = getPosition_();
    if (!position)
    {
        // car position invalid, don't update
        // anything (it might become valid later)
        return std::nullopt;
    }

    // Update X/Y position channels (valid even if not on track)
    positionXChannel_.set(position->x);
    positionYChannel_.set(position->y);

    auto trackPosition = tpf_.findPosition(position.value());
    if (!trackPosition)
    {
        // Vehicle position is valid, but position on track is not (maybe you're in the pits?)
        // TODO: reset things here?
        return std::nullopt;
    }

    // Update track position channels
    trackFractionChannel_.set(trackPosition->trackFraction);
    distanceFromStartChannel_.set(trackPosition->distanceFromStart);
    crossTrackChannel_.set(trackPosition->crossTrackPosition);

    return trackPosition;
}

std::unique_ptr<LapTimer> makeLapTimer(const nlohmann::json& j, const data::ChannelProvider& channels)
{
    using data::Channel;

    Channel* lat = channels.getChannel(j.value("latitudeChannel", "latitude"));
    Channel* lon = channels.getChannel(j.value("longitudeChannel", "longitude"));

    if (!lat || !lon)
    {
        std::cerr << "Couldn't find latitude/longitude channels" << std::endl;
        return nullptr;
    }

    std::filesystem::path trackPath = j.at("trackPath");

    std::ifstream file(trackPath);
    if (!file.is_open())
    {
        std::cerr << "Couldn't open track file: " << trackPath << std::endl;
        return nullptr;
    }

    std::vector<std::pair<double, double>> latLonPoints;
    std::string line;
    while (std::getline(file, line))
    {
        if (line.empty())
        {
            continue;
        }

        std::istringstream iss(line);
        double latVal, lonVal;
        char comma;

        if (iss >> latVal >> comma >> lonVal)
        {
            latLonPoints.emplace_back(latVal, lonVal);
        }
    }

    if (latLonPoints.empty())
    {
        std::cerr << "No track points found in: " << trackPath << std::endl;
        return nullptr;
    }

    // Use first point as reference for coordinate conversion
    CoordinateConverter converter(latLonPoints[0].first, latLonPoints[0].second);

    std::vector<Vector2> trackPoints;
    trackPoints.reserve(latLonPoints.size());

    for (const auto& [latVal, lonVal] : latLonPoints)
    {
        trackPoints.push_back(converter.convert(latVal, lonVal));
    }

    auto finder = makeTrackPositionFinder(trackPoints);

    return std::make_unique<LapTimer>(
            [converter, lat, lon]() -> std::optional<Vector2>
            {
                auto latVal = lat->get();
                auto lonVal = lon->get();

                if (!latVal || !lonVal)
                {
                    return std::nullopt;
                }

                return converter.convert(latVal.value(), lonVal.value());
            },
            std::move(finder)
        );
}

} // namespace lap_timer
