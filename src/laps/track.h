#pragma once

#include <cmath>
#include <optional>
#include <vector>

namespace lap_timer
{

struct Vector2
{
    double x;
    double y;

    constexpr double magnitude() const
    {
        return std::sqrt(x * x + y * y);
    }

    constexpr Vector2 normalize() const
    {
        auto mag = magnitude();
        return {
            x / mag,
            y / mag
        };
    }

    static constexpr double cross(Vector2 a, Vector2 b)
    {
        return a.x * b.y - a.y * b.x;
    }

    static constexpr double dot(Vector2 a, Vector2 b)
    {
        return a.x * b.x + a.y * b.y;
    }
};

static constexpr Vector2 operator+(const Vector2& l, const Vector2& r)
{
    return { l.x + r.x, l.y + r.y };
}

static constexpr Vector2 operator-(const Vector2& l, const Vector2& r)
{
    return { l.x - r.x, l.y - r.y };
}

static constexpr Vector2 operator-(const Vector2& u)
{
    return { -u.x, -u.y };
}

struct CrossTrackResult
{
    double distanceAlong;
    double fractionAlong;

    // Positive cross track means vehicle is left of centerline
    double crossTrack;
};

struct TrackSegment
{
    TrackSegment(size_t id, Vector2 first, Vector2 second, double startDistance);
    void precompute(const std::vector<TrackSegment>& segments);

    const size_t id;

    // Start and end points of this segment
    const Vector2 first;
    const Vector2 second;

    // second - first
    const Vector2 relative;
    // Normalized version of relative
    const Vector2 direction;

    const double length;

    const double startDistance;


    // Helper data for position calculation
    Vector2 B1;
    Vector2 B2;
    Vector2 InstantCenter;
    Vector2 CA;
    Vector2 CB;
    bool looksLikeStraight;
    bool isLeftTurnSegment;

    // Arc geometry for corners (only valid when !looksLikeStraight)
    double cornerRadius;      // Distance from InstantCenter to segment endpoints
    double angleA;            // Angle of CA vector (atan2)
    double angleB;            // Angle of CB vector (atan2)
    double cornerArcLength;   // Arc length for this corner segment

    CrossTrackResult crossTrack(Vector2 point) const;
    CrossTrackResult crossTrackArc(Vector2 point) const;
};

struct FindPositionResult
{
    double trackFraction;
    double distanceFromStart;
    double crossTrackPosition;
};

class TrackPositionFinder
{
public:
    explicit TrackPositionFinder(const std::vector<TrackSegment>& segments, double totalLength);

    std::optional<FindPositionResult> findPosition(Vector2 point);

private:
    std::vector<TrackSegment> segments_;
    const double totalLength_;

    TrackSegment* lastPosition_ = nullptr;

    struct FindPositionResultInternal
    {
        TrackSegment& segment;
        CrossTrackResult positionWithinSegment;
    };

    std::optional<FindPositionResultInternal> findPositionImpl(Vector2 point);

    // Given a track segment, find the next one after it.
    TrackSegment* next(TrackSegment* current);
};

TrackPositionFinder makeTrackPositionFinder(const std::vector<Vector2>& trackPoints);

} // namespace lap_timer
