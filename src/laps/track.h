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

static constexpr Vector2 operator*(double s, const Vector2& v)
{
    return { s * v.x, s * v.y };
}

static constexpr Vector2 operator*(const Vector2& v, double s)
{
    return { s * v.x, s * v.y };
}

struct ClosestPointResult
{
    double t;           // Parameter value [0, 1] on the spline
    double distance;    // Distance from point to closest point on spline
};

// Catmull-Rom spline segment with centripetal parameterization
// Passes through P1 and P2, using P0 and P3 to determine tangents
// Centripetal parameterization provides better behavior with uneven point spacing
struct SplineSegment
{
    SplineSegment(size_t id, Vector2 P0, Vector2 P1, Vector2 P2, Vector2 P3);

    const size_t id;

    // Control points: spline passes through P1 to P2
    const Vector2 P0, P1, P2, P3;

    // Centripetal knot values (t0, t1, t2, t3)
    double t0, t1, t2, t3;

    // Cumulative arc length to start of this segment
    double startDistance = 0;

    // Arc length of this spline segment
    double arcLength = 0;

    // Evaluate spline position at t ∈ [0, 1]
    Vector2 evaluate(double t) const;

    // First derivative (tangent) at t
    Vector2 derivative(double t) const;

    // Second derivative at t
    Vector2 secondDerivative(double t) const;

    // Find closest point on spline to given point
    // Returns t value and distance
    ClosestPointResult closestPoint(Vector2 point) const;

    // Compute arc length numerically
    double computeArcLength() const;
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
    explicit TrackPositionFinder(std::vector<SplineSegment> segments, double totalLength);

    std::optional<FindPositionResult> findPosition(Vector2 point);

private:
    std::vector<SplineSegment> segments_;
    const double totalLength_;

    SplineSegment* lastSegment_ = nullptr;

    // Given a track segment, find the next one after it.
    SplineSegment* next(SplineSegment* current);
    SplineSegment* prev(SplineSegment* current);
};

TrackPositionFinder makeTrackPositionFinder(const std::vector<Vector2>& trackPoints);

// Debug: output spline path as JSON array of [x, y] points
// pointsPerSegment controls resolution (e.g., 20 points per segment)
void dumpSplinePath(const std::vector<Vector2>& trackPoints, int pointsPerSegment = 20);

} // namespace lap_timer
