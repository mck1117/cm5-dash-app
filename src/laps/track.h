#pragma once

#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace lap_timer
{

struct Vector2
{
    double x;
    double y;

    constexpr double magnitude() const { return std::sqrt(x * x + y * y); }

    constexpr Vector2 normalize() const
    {
        auto mag = magnitude();
        return {x / mag, y / mag};
    }

    static constexpr double cross(Vector2 a, Vector2 b) { return a.x * b.y - a.y * b.x; }

    static constexpr double dot(Vector2 a, Vector2 b) { return a.x * b.x + a.y * b.y; }
};

static constexpr Vector2 operator+(const Vector2& l, const Vector2& r)
{
    return {l.x + r.x, l.y + r.y};
}

static constexpr Vector2 operator-(const Vector2& l, const Vector2& r)
{
    return {l.x - r.x, l.y - r.y};
}

static constexpr Vector2 operator-(const Vector2& u)
{
    return {-u.x, -u.y};
}

static constexpr Vector2 operator*(double s, const Vector2& v)
{
    return {s * v.x, s * v.y};
}

static constexpr Vector2 operator*(const Vector2& v, double s)
{
    return {s * v.x, s * v.y};
}

struct ClosestPointResult
{
    double t;        // Parameter value [0, 1] on the spline
    double distance; // Distance from point to closest point on spline
};

// Catmull-Rom spline segment with centripetal parameterization
// Passes through P1 and P2, using P0 and P3 to determine tangents
// Centripetal parameterization provides better behavior with uneven point spacing
struct SplineSegment
{
    SplineSegment(size_t id, Vector2 p0, Vector2 p1, Vector2 p2, Vector2 p3);

    const size_t ID;

    // Control points: spline passes through P1 to P2
    const Vector2 P0, P1, P2, P3;

    // Cached tangent vectors at segment endpoints (for blending at boundaries)
    Vector2 tangentStart; // derivative(0), normalized
    Vector2 tangentEnd;   // derivative(1), normalized

    // Cumulative arc length to start of this segment
    double startDistance = 0;

    // Arc length of this spline segment
    double arcLength = 0;

    // Distance along this segment from its start to parameter u. Not u * arcLength: the
    // parameter doesn't advance at a constant rate along the curve, and on a long segment
    // between short neighbours the difference reaches tens of metres mid-segment.
    double distanceAt(double u) const;

    // Evaluate spline position at t ∈ [0, 1]
    Vector2 evaluate(double t) const;

    // First derivative (tangent) at t
    Vector2 derivative(double t) const;

    // Find closest point on spline to given point
    // Returns t value and distance
    ClosestPointResult closestPoint(Vector2 point) const;

private:
    // Fills arcTable_ and arcLength
    void computeArcLength();
    // Combined computation of position, first derivative, and second derivative
    // at parameter u. More efficient than calling each separately.
    void evaluateAll(double u, Vector2& C, Vector2& dC, Vector2& d2C) const;

    // Centripetal knot values (t0, t1, t2, t3)
    double t0_, t1_, t2_, t3_;

    // Precomputed reciprocals of knot differences (avoid repeated divisions)
    double inv_t10_, inv_t21_, inv_t32_; // 1/(t1-t0), 1/(t2-t1), 1/(t3-t2)
    double inv_t20_, inv_t31_;           // 1/(t2-t0), 1/(t3-t1)

    // Cumulative arc length at u = i / kArcTableIntervals, for distanceAt()
    static constexpr size_t kArcTableIntervals = 32;
    std::array<double, kArcTableIntervals + 1> arcTable_{};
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

// Sample the spline through trackPoints into a polyline. The result is an open loop --
// the last point does not repeat the first -- so callers that draw it need to close it
// themselves.
//
// The sampling density is fixed and deliberately generous: it only has to represent the
// curve faithfully in track metres. Consumers that draw the path are expected to reduce
// it for their own output resolution (TrackMap simplifies in screen space), so there is
// nothing here for a caller to tune.
std::vector<Vector2> sampleSplinePath(const std::vector<Vector2>& trackPoints);

// Debug: output spline path as JSON array of [x, y] points
// pointsPerSegment controls resolution (e.g., 20 points per segment)
void dumpSplinePath(const std::vector<Vector2>& trackPoints, int pointsPerSegment = 20);

} // namespace lap_timer
