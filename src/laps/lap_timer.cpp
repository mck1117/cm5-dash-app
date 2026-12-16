#include "lap_timer.h"
#include "track_file.h"

#include "resources/resources.h"

#include <algorithm>
#include <array>
#include <format>
#include <iostream>

using data::Clock;

namespace
{
template <typename ClockT, typename Duration>
auto lerp(std::chrono::time_point<ClockT, Duration> A, std::chrono::time_point<ClockT, Duration> B, double x)
{
    auto duration = B - A;
    // auto interpolated_duration = duration * x;
    auto interpolated_duration = std::chrono::duration_cast<Duration>(duration * x);
    return A + interpolated_duration;
}

// Read the position channels (latitude, longitude, then the time channel if there is one) as one
// measurement, and turn them into a fix in track-local metres.
template <size_t N>
lap_timer::PositionRead readPosition(const lap_timer::CoordinateConverter& converter,
                                     const std::array<const data::Channel*, N>& channels)
{
    auto samples = data::readConsistent(channels);
    if (!samples)
    {
        // Missing or mismatched? Only a mismatch -- every channel has a value, just not from one
        // measurement -- is worth reporting; missing just means no fix right now.
        bool allPresent =
            std::all_of(channels.begin(), channels.end(), [](auto* c) { return c->sample().has_value(); });
        return {std::nullopt, allPresent};
    }

    auto position = converter.convert((*samples)[0].value, (*samples)[1].value);

    // if the resolved point is far away from the reference point, it's probably bad GPS (null island?)
    if (position.magnitude() > 10000)
    {
        return {};
    }

    const Clock::time_point sampleTime = (*samples)[0].time;
    Clock::time_point time = sampleTime;
    if constexpr (N == 3)
    {
        // GPS time in seconds, as a time point on its own timeline: only differences are taken
        time = Clock::time_point(
            std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>((*samples)[2].value)));
    }

    return {lap_timer::PositionSample{position, sampleTime, time}, false};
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

LapTimer::LapTimer(std::function<PositionRead()> getPosition,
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
                                       Clock::time_point currentTime)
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
        Clock::time_point crossTime = lerp(lastSampleTime_, currentTime, crossingFraction);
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
                                   Clock::time_point currentTime)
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

    publish(deltaFromBestChannel_, delta);
    publish(predictedTimeChannel_, predicted);

    // Cross-track delta = current cross-track - reference cross-track
    double crossTrackDelta = currentCrossTrack - ref->crossTrack;
    publish(crossTrackDeltaChannel_, crossTrackDelta);

    // Rate of change of time gap: 1 - v/v_ref (positive = losing time, negative = gaining)
    if (ref->speed > 0.1)
    {
        publish(dDeltaDtChannel_, 1.0 - currentSpeed / ref->speed);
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

void LapTimer::abandonLap()
{
    currentTimeChannel_.clear();
    lapStartTime_ = std::nullopt;
    lastLapFraction_ = 0;
    hasLastPosition_ = false;
    currentLapProfile_.clear();
    predictedFilter_.reset();
    deltaFilter_.reset();
    speedFilter_.reset();
}

void LapTimer::publish(data::TimeoutChannel& channel, double value)
{
    channel.set(value, publishSampleTime_, data::now());
}

void LapTimer::update()
{
    update(data::now());
}

void LapTimer::update(Clock::time_point now)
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

    const PositionRead read = getPosition_();
    trackMismatch(read.mismatch, now);

    if (!read.sample)
    {
        // No position (no fix, or the channels have expired): nothing to process, and
        // currentTime is left to time out, so a gauge goes blank rather than counting on.
        return;
    }

    // Only a fix newer than the last one processed is new; anything else is the same fix held,
    // seen again on a later frame.
    if (!lastProcessedSampleTime_ || read.sample->sampleTime > *lastProcessedSampleTime_)
    {
        lastProcessedSampleTime_ = read.sample->sampleTime;
        processSample(*read.sample, now);
    }

    publishCurrentTime(now);
}

void LapTimer::trackMismatch(bool mismatch, Clock::time_point now)
{
    if (!mismatch)
    {
        mismatchSince_.reset();
        problem_.reset();
        return;
    }

    if (!mismatchSince_)
    {
        mismatchSince_ = now;
    }

    if (!problem_ && now - *mismatchSince_ >= kMismatchReportAfter)
    {
        problem_ = std::format("lap_timer \"{}\": position channels never arrive as one measurement "
                               "(different CAN messages or providers?) -- no laps are being timed",
                               prefix_);
        std::cerr << *problem_ << std::endl;
    }
}

void LapTimer::publishCurrentTime(Clock::time_point now)
{
    if (!lapStartTime_ || !lastSampleOnTrack_)
    {
        return;
    }

    // Time at the last fix, plus how long ago (on the dash's clock) that fix was processed: the
    // display counts up smoothly between fixes instead of stepping at the fix rate. It lags by
    // the fix's delivery delay, which isn't visible on screen.
    auto sinceFix = std::max(Clock::duration::zero(), now - lastSampleProcessedAt_);
    double elapsed = std::chrono::duration<double>(lastSampleTime_ - *lapStartTime_ + sinceFix).count();
    currentTimeChannel_.set(elapsed);
}

void LapTimer::processSample(const PositionSample& sample, Clock::time_point now)
{
    publishSampleTime_ = sample.sampleTime;
    const Clock::time_point currentTime = sample.time;

    if (hasLastPosition_ && currentTime <= lastSampleTime_)
    {
        if (currentTime < lastSampleTime_)
        {
            std::cerr << std::format("[{}] fix time went backwards; abandoning the lap in progress", prefix_)
                      << std::endl;
            abandonLap();
        }
        else
        {
            // A new fix at the same instant as the last: nothing to interpolate over
            return;
        }
    }

    // Update X/Y position channels (valid even if not on track)
    publish(positionXChannel_, sample.position.x);
    publish(positionYChannel_, sample.position.y);

    auto trackPosition = findPosition_(sample.position);
    if (!trackPosition)
    {
        // Vehicle position is valid, but position on track is not (maybe you're in the pits?).
        // The last on-track fix stays the "last sample", so a return to the track interpolates
        // across the gap.
        lastSampleOnTrack_ = false;
        return;
    }

    lastSampleOnTrack_ = true;
    lastSampleProcessedAt_ = now;

    publish(trackFractionChannel_, trackPosition->trackFraction);
    publish(distanceFromStartChannel_, trackPosition->distanceFromStart);
    publish(crossTrackChannel_, trackPosition->crossTrackPosition);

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
            // Lap crossing or backwards jitter -- carry last filtered value forward
            currentSpeed = speedFilter_.value().value_or(0.0);
        }
    }
    publish(trackSpeedChannel_, currentSpeed);

    if (lapStartTime_)
    {
        double currentElapsed = std::chrono::duration<double>(currentTime - *lapStartTime_).count();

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
    if (hasLastPosition_ && trackPosition->trackFraction < 0.1 && lastLapFraction_ > 0.9)
    {
        // Interpolate exactly when we crossed start/finish, between this fix and the last

        // How far from start/finish was the last sample
        auto lastResidual = 1 - lastLapFraction_;

        // Total distance between the last position and the current position
        auto lastInterval = lastResidual + trackPosition->trackFraction;

        // How far between the last two segments were we when we crossed the line?
        auto startFinishFrac = lastResidual / lastInterval;

        // Interpolate between the last point and current point to determine the instant we crossed the line
        Clock::time_point crossTime = lerp(lastSampleTime_, currentTime, startFinishFrac);

        if (lapStartTime_)
        {
            // Only compute lap time after we've started a lap
            auto lapTime = std::chrono::duration<double>(crossTime - *lapStartTime_).count();

            std::cout << std::format("[{}] Lap {} time {}", prefix_, lapCount_, lapTime) << std::endl;

            // Update lap time channels
            lastLapTime_ = lapTime;
            publish(lastTimeChannel_, lastLapTime_);

            if (bestLapTime_ == 0 || lapTime < bestLapTime_)
            {
                bestLapTime_ = lapTime;
                publish(bestTimeChannel_, bestLapTime_);

                // Update reference lap profile with the new best lap
                referenceLapProfile_ = std::move(currentLapProfile_);
                referenceLapTotalTime_ = lapTime;
            }

            lapCount_++;
        }
        else
        {
            std::cout << std::format("[{}] crossed start finish on first lap", prefix_) << std::endl;

            lapCount_ = std::max<size_t>(lapCount_, 1);
        }

        lapStartTime_ = crossTime;

        // Reset current lap profile and filter state for new lap
        currentLapProfile_.clear();
        currentLapProfile_.push_back({0.0, trackPosition->crossTrackPosition, currentSpeed});
        predictedFilter_.reset();
        deltaFilter_.reset();
    }

    // After the crossing, so the count changes on the fix that crossed the line
    publish(lapNumberChannel_, static_cast<double>(lapCount_));

    lastLapFraction_ = trackPosition->trackFraction;
    lastSampleTime_ = currentTime;
    lastDistanceFromStart_ = trackPosition->distanceFromStart;
    lastCrossTrack_ = trackPosition->crossTrackPosition;
    lastSpeed_ = currentSpeed;
    hasLastPosition_ = true;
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

    // A track resource name ("ridge_new/ridge.csv") or a path
    const auto trackName = j.at("trackPath").get<std::string>();
    auto trackPath = resources::find(resources::kTracks, trackName);
    if (!trackPath)
    {
        std::cerr << prefix << ": no track file named " << trackName << std::endl;
        return nullptr;
    }

    auto track = loadTrackFile(*trackPath);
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

    std::function<PositionRead()> getPosition = [converter, lat, lon]()
    {
        return readPosition<2>(converter, {lat, lon});
    };

    if (j.contains("timeChannel"))
    {
        const Channel* time = channels.getChannel(j.at("timeChannel").get<std::string>());
        if (!time)
        {
            std::cerr << prefix << ": couldn't find time channel: " << j.at("timeChannel") << std::endl;
            return nullptr;
        }
        getPosition = [converter, lat, lon, time]()
        {
            return readPosition<3>(converter, {lat, lon, time});
        };
    }

    return std::make_unique<LapTimer>(
        std::move(getPosition),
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
