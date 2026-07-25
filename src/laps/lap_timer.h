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

class LapTimer : public data::ChannelProviderBase
{
public:
    // trackPoints are the control points the findPosition spline was built from, in
    // track-local metres. The timer itself doesn't need them -- they're kept so the UI
    // can draw the track without loading and converting the track file a second time.
    explicit LapTimer(std::function<std::optional<Vector2>()> getPosition,
                      std::function<std::optional<FindPositionResult>(Vector2)> findPosition,
                      double distanceIntervalM,
                      double filterTimeConstant,
                      data::Channel* resetChannel = nullptr,
                      std::vector<Vector2> trackPoints = {});
    void update();
    void update(std::chrono::steady_clock::time_point now);

    // Empty when the timer was built without geometry (as the unit tests do).
    const std::vector<Vector2>& trackPoints() const { return trackPoints_; }

private:
    std::optional<FindPositionResult> updatePosition();
    void resetBests();

    // Sample elapsed time, cross-track, and speed at distance intervals during the current lap
    void sampleDistanceIntervals(double currentDistance,
                                 double currentCrossTrack,
                                 double currentSpeed,
                                 std::chrono::steady_clock::time_point currentTime);

    // Update the predicted lap time and cross-track delta channels based on current position
    void updatePredictedTime(double currentDistance,
                             double currentElapsed,
                             double currentCrossTrack,
                             double currentSpeed,
                             std::chrono::steady_clock::time_point currentTime);

    // Interpolate a LapSample at a given distance from a profile
    static std::optional<LapSample> interpolateAtDistance(const LapProfile& profile, double distance, double intervalM);

    const std::function<std::optional<Vector2>()> getPosition_;
    std::function<std::optional<FindPositionResult>(Vector2)> findPosition_;

    // Configuration
    const double distanceIntervalM_;
    const std::vector<Vector2> trackPoints_;
    data::Channel* resetChannel_;
    bool lastResetActive_{false};

    // EMA filters for predicted time, delta, and track speed
    EmaFilter predictedFilter_;
    EmaFilter deltaFilter_;
    EmaFilter speedFilter_;

    size_t lapCount_{0};

    // At the last decoded point, what fraction of the lap was complete?
    double lastLapFraction_{0};
    // And when was that
    std::chrono::steady_clock::time_point lastSampleTime_{};

    // Last distance from start (for interpolating distance crossings)
    double lastDistanceFromStart_{0};
    double lastCrossTrack_{0};
    double lastSpeed_{0};
    bool hasLastPosition_{false};

    // When did the current lap start?
    std::optional<std::chrono::steady_clock::time_point> lapStartTime_{};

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

} // namespace lap_timer
