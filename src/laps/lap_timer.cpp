#include "lap_timer.h"
#include "track_file.h"

#include <iostream>

using std::chrono::steady_clock;

namespace
{
template <typename Clock, typename Duration>
auto lerp(std::chrono::time_point<Clock, Duration> A, std::chrono::time_point<Clock, Duration> B, double x)
{
    auto duration = B - A;
    // auto interpolated_duration = duration * x;
    auto interpolated_duration = std::chrono::duration_cast<Duration>(duration * x);
    return A + interpolated_duration;
}

data::TimeoutChannel* makeChannel(std::vector<std::unique_ptr<data::Channel>>& channels,
                                  const std::string& name,
                                  const std::string& unit,
                                  int timeoutMs,
                                  size_t digits)
{
    auto channel = std::make_unique<data::TimeoutChannel>(name, unit, timeoutMs, digits);
    auto channelPtr = channel.get();
    channels.push_back(std::move(channel));
    return channelPtr;
}
} // namespace

namespace lap_timer
{

// 24 hours in milliseconds - effectively "never expires"
static constexpr int kNoExpire = 24 * 60 * 60 * 1000;

LapTimer::LapTimer(std::function<std::optional<Vector2>()> getPosition,
                   std::function<std::optional<FindPositionResult>(Vector2)> findPosition,
                   double distanceIntervalM,
                   double filterTimeConstant,
                   data::Channel* resetChannel,
                   std::vector<Vector2> trackPoints,
                   std::string prefix)
    : getPosition_(std::move(getPosition))
    , findPosition_(std::move(findPosition))
    , prefix_(std::move(prefix))
    , distanceIntervalM_(distanceIntervalM)
    , trackPoints_(std::move(trackPoints))
    , resetChannel_(resetChannel)
    , predictedFilter_(filterTimeConstant)
    , deltaFilter_(filterTimeConstant)
    , speedFilter_(filterTimeConstant)
    // Track position channels
    , trackFractionChannel_(*makeChannel(channels_, prefix_ + ".trackFraction", "", 1000, 3))
    , distanceFromStartChannel_(*makeChannel(channels_, prefix_ + ".distanceFromStart", "m", 1000, 3))
    , crossTrackChannel_(*makeChannel(channels_, prefix_ + ".crossTrack", "m", 1000, 3))
    , positionXChannel_(*makeChannel(channels_, prefix_ + ".positionX", "m", 1000, 3))
    , positionYChannel_(*makeChannel(channels_, prefix_ + ".positionY", "m", 1000, 3))
    // Lap timing channels
    , lapNumberChannel_(*makeChannel(channels_, prefix_ + ".number", "", kNoExpire, 0))
    , currentTimeChannel_(*makeChannel(channels_, prefix_ + ".currentTime", "sec", 1000, 3))
    , lastTimeChannel_(*makeChannel(channels_, prefix_ + ".lastTime", "sec", kNoExpire, 3))
    , bestTimeChannel_(*makeChannel(channels_, prefix_ + ".bestTime", "sec", kNoExpire, 3))
    , predictedTimeChannel_(*makeChannel(channels_, prefix_ + ".predictedTime", "sec", kNoExpire, 3))
    , deltaFromBestChannel_(*makeChannel(channels_, prefix_ + ".deltaFromBest", "sec", 1000, 3))
    , crossTrackDeltaChannel_(*makeChannel(channels_, prefix_ + ".crossTrackDelta", "m", 1000, 3))
    // Speed channels
    , trackSpeedChannel_(*makeChannel(channels_, prefix_ + ".trackSpeed", "m/s", 1000, 1))
    , dDeltaDtChannel_(*makeChannel(channels_, prefix_ + ".dDeltaDt", "", 1000, 2))
{
}

std::optional<LapSample> LapTimer::interpolateAtDistance(const LapProfile& profile, double distance, double intervalM)
{
    if (profile.size() < 2)
    {
        return std::nullopt;
    }

    size_t index = static_cast<size_t>(distance / intervalM);

    if (index + 1 >= profile.size())
    {
        // Past reference data - extrapolate using last segment's rate
        const auto& prev = profile[profile.size() - 2];
        const auto& last = profile.back();
        double overshoot = distance - (profile.size() - 1) * intervalM;
        double elapsedRate = (last.elapsed - prev.elapsed) / intervalM;
        double crossTrackRate = (last.crossTrack - prev.crossTrack) / intervalM;
        double speedRate = (last.speed - prev.speed) / intervalM;
        return LapSample{last.elapsed + elapsedRate * overshoot,
                         last.crossTrack + crossTrackRate * overshoot,
                         last.speed + speedRate * overshoot};
    }

    double fraction = (distance - index * intervalM) / intervalM;
    const auto& a = profile[index];
    const auto& b = profile[index + 1];
    return LapSample{a.elapsed + fraction * (b.elapsed - a.elapsed),
                     a.crossTrack + fraction * (b.crossTrack - a.crossTrack),
                     a.speed + fraction * (b.speed - a.speed)};
}

void LapTimer::sampleDistanceIntervals(double currentDistance,
                                       double currentCrossTrack,
                                       double currentSpeed,
                                       steady_clock::time_point currentTime)
{
    // Skip near start/finish line to avoid glitches during crossing
    if (currentDistance < 20.0)
    {
        return;
    }

    // Sample at each distance interval we've crossed since the last update
    size_t nextIndex = currentLapProfile_.size();
    double nextThreshold = nextIndex * distanceIntervalM_;

    while (nextThreshold <= currentDistance)
    {
        // Interpolate the elapsed time at this distance threshold
        double crossingFraction = (nextThreshold - lastDistanceFromStart_) / (currentDistance - lastDistanceFromStart_);

        // Interpolate the time when we crossed this threshold
        steady_clock::time_point crossTime = lerp(lastSampleTime_, currentTime, crossingFraction);
        double elapsedAtCrossing = std::chrono::duration<double>(crossTime - *lapStartTime_).count();

        double crossTrackAtCrossing = lastCrossTrack_ + crossingFraction * (currentCrossTrack - lastCrossTrack_);
        double speedAtCrossing = lastSpeed_ + crossingFraction * (currentSpeed - lastSpeed_);
        currentLapProfile_.push_back({elapsedAtCrossing, crossTrackAtCrossing, speedAtCrossing});

        nextIndex = currentLapProfile_.size();
        nextThreshold = nextIndex * distanceIntervalM_;
    }
}

void LapTimer::updatePredictedTime(double currentDistance,
                                   double currentElapsed,
                                   double currentCrossTrack,
                                   double currentSpeed,
                                   steady_clock::time_point currentTime)
{
    // Skip near start/finish line to avoid glitches during crossing
    if (currentDistance < 20.0)
    {
        return;
    }

    if (referenceLapProfile_.empty())
    {
        // No reference lap yet
        return;
    }

    auto ref = interpolateAtDistance(referenceLapProfile_, currentDistance, distanceIntervalM_);
    if (!ref)
    {
        return;
    }

    // Delta = current - reference (positive = behind, negative = ahead)
    double delta = deltaFilter_.update(currentElapsed - ref->elapsed, currentTime);

    // Predicted = reference total - reference time at position + current elapsed
    double predicted = predictedFilter_.update(referenceLapTotalTime_ - ref->elapsed + currentElapsed, currentTime);

    deltaFromBestChannel_.set(delta);
    predictedTimeChannel_.set(predicted);

    // Cross-track delta = current cross-track - reference cross-track
    double crossTrackDelta = currentCrossTrack - ref->crossTrack;
    crossTrackDeltaChannel_.set(crossTrackDelta);

    // Rate of change of time gap: 1 - v/v_ref (positive = losing time, negative = gaining)
    if (ref->speed > 0.1)
    {
        dDeltaDtChannel_.set(1.0 - currentSpeed / ref->speed);
    }
}

void LapTimer::resetBests()
{
    lapCount_ = 0;
    lapStartTime_ = std::nullopt;
    lastLapFraction_ = 0;
    lastDistanceFromStart_ = 0;
    lastCrossTrack_ = 0;
    lastSpeed_ = 0;
    hasLastPosition_ = false;
    lastLapTime_ = 0;
    bestLapTime_ = 0;
    currentLapProfile_.clear();
    referenceLapProfile_.clear();
    referenceLapTotalTime_ = 0;
    predictedFilter_.reset();
    deltaFilter_.reset();
    speedFilter_.reset();

    lapNumberChannel_.clear();
    lastTimeChannel_.clear();
    bestTimeChannel_.clear();
    predictedTimeChannel_.clear();
    dDeltaDtChannel_.clear();
}

void LapTimer::update()
{
    update(steady_clock::now());
}

void LapTimer::update(steady_clock::time_point currentTime)
{
    if (resetChannel_)
    {
        auto resetVal = resetChannel_->get();
        bool resetActive = resetVal && *resetVal != 0.0;
        if (resetActive && !lastResetActive_)
        {
            resetBests();
        }
        lastResetActive_ = resetActive;
    }

    auto trackPosition = updatePosition();
    if (!trackPosition)
    {
        return;
    }

    // Compute speed along the track centerline (m/s) from change in distanceFromStart.
    // Skip if this is the first valid position or if distance went backward (lap crossing).
    double currentSpeed = 0.0;
    if (hasLastPosition_)
    {
        double distDelta = trackPosition->distanceFromStart - lastDistanceFromStart_;
        double dt = std::chrono::duration<double>(currentTime - lastSampleTime_).count();
        if (distDelta >= 0.0 && dt > 0.0)
        {
            currentSpeed = speedFilter_.update(distDelta / dt, currentTime);
        }
        else
        {
            // Lap crossing or stale sample — carry last filtered value forward
            currentSpeed = speedFilter_.value().value_or(0.0);
        }
    }
    trackSpeedChannel_.set(currentSpeed);

    // Update lap number channel
    lapNumberChannel_.set(static_cast<double>(lapCount_));

    // Update current lap time if we have a start time
    double currentElapsed = 0;
    if (lapStartTime_)
    {
        currentElapsed = std::chrono::duration<double>(currentTime - *lapStartTime_).count();
        currentTimeChannel_.set(currentElapsed);

        // Sample distance intervals and update predicted time
        sampleDistanceIntervals(
            trackPosition->distanceFromStart, trackPosition->crossTrackPosition, currentSpeed, currentTime);
        updatePredictedTime(trackPosition->distanceFromStart,
                            currentElapsed,
                            trackPosition->crossTrackPosition,
                            currentSpeed,
                            currentTime);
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

            std::cout << std::format("[{}] Lap {} time {}", prefix_, lapCount_, lapTime) << std::endl;

            // Update lap time channels
            lastLapTime_ = lapTime;
            lastTimeChannel_.set(lastLapTime_);

            if (bestLapTime_ == 0 || lapTime < bestLapTime_)
            {
                bestLapTime_ = lapTime;
                bestTimeChannel_.set(bestLapTime_);

                // Update reference lap profile with the new best lap
                referenceLapProfile_ = std::move(currentLapProfile_);
                referenceLapTotalTime_ = lapTime;
            }

            lapCount_++;
        }
        else
        {
            std::cout << std::format("[{}] crossed start finish on first lap", prefix_) << std::endl;

            lapCount_ = 1;
        }

        lapStartTime_ = crossTime;

        // Reset current lap profile and filter state for new lap
        currentLapProfile_.clear();
        currentLapProfile_.push_back({0.0, trackPosition->crossTrackPosition, currentSpeed});
        predictedFilter_.reset();
        deltaFilter_.reset();
    }

    lastLapFraction_ = trackPosition->trackFraction;
    lastSampleTime_ = currentTime;
    lastDistanceFromStart_ = trackPosition->distanceFromStart;
    lastCrossTrack_ = trackPosition->crossTrackPosition;
    lastSpeed_ = currentSpeed;
    hasLastPosition_ = true;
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

    auto trackPosition = findPosition_(position.value());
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

    std::string prefix = j.value("prefix", "lap");

    Channel* lat = channels.getChannel(j.value("latitudeChannel", "latitude"));
    Channel* lon = channels.getChannel(j.value("longitudeChannel", "longitude"));

    if (!lat || !lon)
    {
        std::cerr << prefix << ": couldn't find latitude/longitude channels" << std::endl;
        return nullptr;
    }

    auto track = loadTrackFile(j.at("trackPath").get<std::filesystem::path>());
    if (!track)
    {
        return nullptr;
    }

    const CoordinateConverter converter = track->converter;
    auto finder = makeTrackPositionFinder(track->points);

    double distanceIntervalM = j.value("distanceIntervalM", 10.0);
    double filterTimeConstant = j.value("filterTimeConstant", 0.2);

    data::Channel* resetChannel = nullptr;
    if (j.contains("resetChannel"))
    {
        resetChannel = channels.getChannel(j.at("resetChannel").get<std::string>());
        if (!resetChannel)
        {
            std::cerr << prefix << ": couldn't find lap timer reset channel: " << j.at("resetChannel") << std::endl;
        }
    }

    return std::make_unique<LapTimer>(
        [converter, lat, lon]() -> std::optional<Vector2>
        {
            auto latVal = lat->get();
            auto lonVal = lon->get();

            if (!latVal || !lonVal)
            {
                return std::nullopt;
            }

            auto result = converter.convert(latVal.value(), lonVal.value());

            // if the resolved point is far away from the reference point, it's probably bad GPS (null island?)
            if (result.magnitude() > 10000)
            {
                return std::nullopt;
            }

            return result;
        },
        [finder = std::move(finder)](Vector2 p) mutable -> std::optional<FindPositionResult>
        { return finder.findPosition(p); },
        distanceIntervalM,
        filterTimeConstant,
        resetChannel,
        std::move(track->points),
        std::move(prefix));
}

std::vector<std::unique_ptr<LapTimer>> makeLapTimers(const nlohmann::json& j, const data::ChannelProvider& channels)
{
    std::vector<std::unique_ptr<LapTimer>> timers;

    // A single object is the one-timer case, which is what every config wrote before there
    // could be more than one.
    const nlohmann::json entries = j.is_array() ? j : nlohmann::json::array({j});

    for (const auto& entry : entries)
    {
        if (auto timer = makeLapTimer(entry, channels))
        {
            timers.push_back(std::move(timer));
        }
    }

    return timers;
}

const LapTimer* findTimer(const std::vector<LapTimer*>& timers, std::string_view prefix)
{
    if (prefix.empty())
    {
        return timers.empty() ? nullptr : timers.front();
    }

    for (const LapTimer* timer : timers)
    {
        if (timer->prefix() == prefix)
        {
            return timer;
        }
    }

    return nullptr;
}

} // namespace lap_timer
