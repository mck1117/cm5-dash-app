#pragma once

#include "data/channel_manager.h"
#include "coordinate_converter.h"
#include "track.h"
#include "utils/ema_filter.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lap_timer
{

struct LapSample
{
    double elapsed;    // seconds since lap start
    double crossTrack; // meters, signed lateral offset from centerline
    double speed;      // m/s along track centerline
};

using LapProfile = std::vector<LapSample>;

// One position fix, as the timer consumes it.
struct PositionSample
{
    Vector2 position; // track-local metres

    // The position channels' sample time. Identifies the fix -- the timer only processes a fix
    // whose sample time is newer than the last one it processed -- and is the sample time of
    // every channel the timer publishes from it.
    data::Clock::time_point sampleTime;

    // The timer's own time base, which every crossing, lap time and elapsed time is measured in:
    // the fix's GPS time when a "timeChannel" is configured, otherwise sampleTime. Only
    // differences are ever taken, so it doesn't matter that GPS time and the steady clock have
    // different epochs.
    data::Clock::time_point time;
};

// What one read of the position source found.
struct PositionRead
{
    std::optional<PositionSample> sample;

    // Every position channel had a value, but not from the same measurement (their sample times
    // differed). Persisting, it means channels that can never match -- latitude and longitude
    // from different CAN messages, say -- and the timer reports it (problem()).
    bool mismatch{false};
};

class LapTimer : public data::ChannelProviderBase
{
public:
    // trackPoints are the control points the findPosition spline was built from, in
    // track-local metres. The timer itself doesn't need them -- they're kept so the UI
    // can draw the track without loading and converting the track file a second time.
    //
    // prefix names every channel this timer publishes ("lap" gives "lap.bestTime")
    explicit LapTimer(std::function<PositionRead()> getPosition,
                      std::function<std::optional<FindPositionResult>(Vector2)> findPosition,
                      double distanceIntervalM,
                      double filterTimeConstant,
                      data::Channel* resetChannel = nullptr,
                      std::vector<Vector2> trackPoints = {},
                      std::string prefix = "lap");
    // Call every frame (or replay row). Processes the position source's fix if it's new -- every
    // crossing and profile sample is interpolated between consecutive fixes, never frames -- and
    // republishes currentTime, counting up from the last fix between fixes. now is data::now()
    // for the no-argument form; it only drives that count-up and the mismatch report.
    void update();
    void update(data::Clock::time_point now);

    // Set while the position channels have persistently failed to read as one measurement, for
    // the on-screen banner. nullopt otherwise.
    const std::optional<std::string>& problem() const { return problem_; }

    // How long reads must keep mismatching before problem() reports it
    static constexpr std::chrono::seconds kMismatchReportAfter{2};

    // Empty when the timer was built without geometry (as the unit tests do).
    const std::vector<Vector2>& trackPoints() const { return trackPoints_; }

    const std::string& prefix() const { return prefix_; }

private:
    void processSample(const PositionSample& sample, data::Clock::time_point now);
    void publishCurrentTime(data::Clock::time_point now);
    void trackMismatch(bool mismatch, data::Clock::time_point now);
    void resetBests();

    // The time base went backwards (a GPS receiver reset, say): the lap in progress can't be
    // timed, so drop it and wait for the next crossing. Bests are kept.
    void abandonLap();

    // Set a published channel from the fix being processed: its sample time, arriving now.
    void publish(data::TimeoutChannel& channel, double value);

    // Sample elapsed time, cross-track, and speed at distance intervals during the current lap
    void sampleDistanceIntervals(double currentDistance,
                                 double currentCrossTrack,
                                 double currentSpeed,
                                 data::Clock::time_point currentTime);

    // Update the predicted lap time and cross-track delta channels based on current position
    void updatePredictedTime(double currentDistance,
                             double currentElapsed,
                             double currentCrossTrack,
                             double currentSpeed,
                             data::Clock::time_point currentTime);

    // Interpolate a LapSample at a given distance from a profile
    static std::optional<LapSample> interpolateAtDistance(const LapProfile& profile, double distance, double intervalM);

    const std::function<PositionRead()> getPosition_;
    std::function<std::optional<FindPositionResult>(Vector2)> findPosition_;

    // Configuration
    const std::string prefix_;
    const double distanceIntervalM_;
    const std::vector<Vector2> trackPoints_;
    data::Channel* resetChannel_;
    bool lastResetActive_{false};

    // EMA filters for predicted time, delta, and track speed
    EmaFilter predictedFilter_;
    EmaFilter deltaFilter_;
    EmaFilter speedFilter_;

    size_t lapCount_{0};

    // The sample time of the last fix processed, on track or not: anything not newer is held
    std::optional<data::Clock::time_point> lastProcessedSampleTime_;

    // The sample time of the fix being processed, for publish()
    data::Clock::time_point publishSampleTime_{};

    // At the last on-track fix, what fraction of the lap was complete?
    double lastLapFraction_{0};
    // And when was that, in the timer's time base
    data::Clock::time_point lastSampleTime_{};
    // When update() processed it (its now), for counting currentTime up between fixes
    data::Clock::time_point lastSampleProcessedAt_{};
    // Whether the last fix processed was on track; currentTime is only published while it was
    bool lastSampleOnTrack_{false};

    std::optional<data::Clock::time_point> mismatchSince_;
    std::optional<std::string> problem_;

    // Last distance from start (for interpolating distance crossings)
    double lastDistanceFromStart_{0};
    double lastCrossTrack_{0};
    double lastSpeed_{0};
    bool hasLastPosition_{false};

    // When did the current lap start?
    std::optional<data::Clock::time_point> lapStartTime_{};

    // Lap time tracking
    double lastLapTime_{0};
    double bestLapTime_{0};

    // Current lap's samples at each distance interval
    LapProfile currentLapProfile_;

    // Reference lap (best lap) profile
    LapProfile referenceLapProfile_;
    double referenceLapTotalTime_{0};

    // Track position channels
    data::TimeoutChannel& trackFractionChannel_;
    data::TimeoutChannel& distanceFromStartChannel_;
    data::TimeoutChannel& crossTrackChannel_;
    data::TimeoutChannel& positionXChannel_;
    data::TimeoutChannel& positionYChannel_;

    // Lap timing channels
    data::TimeoutChannel& lapNumberChannel_;
    data::TimeoutChannel& currentTimeChannel_;
    data::TimeoutChannel& lastTimeChannel_;
    data::TimeoutChannel& bestTimeChannel_;
    data::TimeoutChannel& predictedTimeChannel_;
    data::TimeoutChannel& deltaFromBestChannel_;
    data::TimeoutChannel& crossTrackDeltaChannel_;

    // Speed channels
    data::TimeoutChannel& trackSpeedChannel_;
    data::TimeoutChannel& dDeltaDtChannel_;
};

std::unique_ptr<LapTimer> makeLapTimer(const nlohmann::json& j, const data::ChannelProvider& channels);

// Builds every timer in a "lap_timer" config section, which is either a single object or an
// array of them -- one per position source, each with its own "prefix". Timers that fail to
// build are skipped (makeLapTimer logs why), so the result can be shorter than the input.
std::vector<std::unique_ptr<LapTimer>> makeLapTimers(const nlohmann::json& j, const data::ChannelProvider& channels);

// Picks the timer a UI element should read: the one publishing channels under `prefix`, or
// the first configured timer when `prefix` is empty. Null if there's no such timer.
const LapTimer* findTimer(const std::vector<LapTimer*>& timers, std::string_view prefix);

} // namespace lap_timer
