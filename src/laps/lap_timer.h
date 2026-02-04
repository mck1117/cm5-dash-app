#pragma once

#include "data/channel_manager.h"
#include "coordinate_converter.h"
#include "track.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <memory>
#include <optional>

namespace lap_timer
{

class LapTimer : public data::ChannelProviderBase
{
public:
    explicit LapTimer(std::function<std::optional<Vector2>()> getPosition, TrackPositionFinder tpf);
    void update();

private:
    std::optional<FindPositionResult> updatePosition();

    const std::function<std::optional<Vector2>()> getPosition_;
    TrackPositionFinder tpf_;

    size_t lapCount_{0};

    // At the last decoded point, what fraction of the lap was complete?
    double lastLapFraction_{0};
    // And when was that
    std::chrono::steady_clock::time_point lastSampleTime_{};

    // When did the current lap start?
    std::optional<std::chrono::steady_clock::time_point> lapStartTime_{};

    // Lap time tracking
    double lastLapTime_{0};
    double bestLapTime_{0};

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
};

std::unique_ptr<LapTimer> makeLapTimer(const nlohmann::json& j, const data::ChannelProvider& channels);

} // namespace lap_timer
