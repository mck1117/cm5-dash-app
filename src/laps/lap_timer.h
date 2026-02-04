#pragma once

#include "data/channel_manager.h"
#include "coordinate_converter.h"
#include "track.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <memory>
#include <optional>
#include <vector>

namespace lap_timer
{

// Vector of elapsed times at fixed distance intervals
// profile[i] = elapsed time at distance (i * distanceIntervalM)
// profile[0] = 0.0 (start of lap)
using DistanceTimeProfile = std::vector<double>;

class LapTimer : public data::ChannelProviderBase
{
public:
    explicit LapTimer(std::function<std::optional<Vector2>()> getPosition, TrackPositionFinder tpf,
                      double distanceIntervalM = 10.0);
    void update();

private:
    std::optional<FindPositionResult> updatePosition();

    // Sample elapsed time at distance intervals during the current lap
    void sampleDistanceIntervals(double currentDistance,
                                 std::chrono::steady_clock::time_point currentTime);

    // Update the predicted lap time channel based on current position
    void updatePredictedTime(double currentDistance, double currentElapsed);

    // Interpolate time at a given distance from a profile
    static std::optional<double> interpolateTimeAtDistance(
        const DistanceTimeProfile& profile, double distance, double intervalM);

    const std::function<std::optional<Vector2>()> getPosition_;
    TrackPositionFinder tpf_;

    // Configuration
    double distanceIntervalM_{10.0};

    size_t lapCount_{0};

    // At the last decoded point, what fraction of the lap was complete?
    double lastLapFraction_{0};
    // And when was that
    std::chrono::steady_clock::time_point lastSampleTime_{};

    // Last distance from start (for interpolating distance crossings)
    double lastDistanceFromStart_{0};

    // When did the current lap start?
    std::optional<std::chrono::steady_clock::time_point> lapStartTime_{};

    // Lap time tracking
    double lastLapTime_{0};
    double bestLapTime_{0};

    // Current lap's elapsed times at each distance interval
    DistanceTimeProfile currentLapProfile_;

    // Reference lap (best lap) profile
    DistanceTimeProfile referenceLapProfile_;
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
};

std::unique_ptr<LapTimer> makeLapTimer(const nlohmann::json& j, const data::ChannelProvider& channels);

} // namespace lap_timer
