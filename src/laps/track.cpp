#include "track.h"

#include <algorithm>
#include <iostream>
#include <limits>

namespace lap_timer
{

// Compute knot value for centripetal parameterization
// Uses alpha=0.5 (centripetal), which provides best behavior for varying point spacing
static double computeKnot(double tPrev, Vector2 pPrev, Vector2 pCurr)
{
    double dx = pCurr.x - pPrev.x;
    double dy = pCurr.y - pPrev.y;
    double dist = std::sqrt(dx * dx + dy * dy);
    // Centripetal: use sqrt of distance (alpha = 0.5)
    // Use minimum value to avoid zero-length segments
    return tPrev + std::max(std::sqrt(dist), 0.001);
}

SplineSegment::SplineSegment(size_t id, Vector2 P0, Vector2 P1, Vector2 P2, Vector2 P3)
    : id(id)
    , P0(P0)
    , P1(P1)
    , P2(P2)
    , P3(P3)
    , t0(0)
    , t1(computeKnot(0, P0, P1))
    , t2(computeKnot(t1, P1, P2))
    , t3(computeKnot(t2, P2, P3))
{
}

// Centripetal Catmull-Rom spline evaluation using Barry-Goldman algorithm
// Parameter u is in [0, 1], mapped to knot interval [t1, t2]
Vector2 SplineSegment::evaluate(double u) const
{
    // Map u from [0,1] to knot interval [t1, t2]
    double t = t1 + u * (t2 - t1);

    // Barry-Goldman pyramid algorithm
    // First level
    Vector2 A1 = ((t1 - t) / (t1 - t0)) * P0 + ((t - t0) / (t1 - t0)) * P1;
    Vector2 A2 = ((t2 - t) / (t2 - t1)) * P1 + ((t - t1) / (t2 - t1)) * P2;
    Vector2 A3 = ((t3 - t) / (t3 - t2)) * P2 + ((t - t2) / (t3 - t2)) * P3;

    // Second level
    Vector2 B1 = ((t2 - t) / (t2 - t0)) * A1 + ((t - t0) / (t2 - t0)) * A2;
    Vector2 B2 = ((t3 - t) / (t3 - t1)) * A2 + ((t - t1) / (t3 - t1)) * A3;

    // Final level
    Vector2 C = ((t2 - t) / (t2 - t1)) * B1 + ((t - t1) / (t2 - t1)) * B2;

    return C;
}

// First derivative of centripetal Catmull-Rom spline (numerical, for robustness)
Vector2 SplineSegment::derivative(double u) const
{
    constexpr double h = 1e-5;

    if (u < h)
    {
        // Forward difference at start
        Vector2 p0 = evaluate(u);
        Vector2 p1 = evaluate(u + h);
        return (1.0 / h) * (p1 - p0);
    }
    else if (u > 1.0 - h)
    {
        // Backward difference at end
        Vector2 p0 = evaluate(u - h);
        Vector2 p1 = evaluate(u);
        return (1.0 / h) * (p1 - p0);
    }
    else
    {
        // Central difference
        Vector2 p0 = evaluate(u - h);
        Vector2 p1 = evaluate(u + h);
        return (0.5 / h) * (p1 - p0);
    }
}

// Second derivative of centripetal Catmull-Rom spline (numerical)
Vector2 SplineSegment::secondDerivative(double u) const
{
    constexpr double h = 1e-5;

    if (u < h)
    {
        Vector2 d0 = derivative(u);
        Vector2 d1 = derivative(u + h);
        return (1.0 / h) * (d1 - d0);
    }
    else if (u > 1.0 - h)
    {
        Vector2 d0 = derivative(u - h);
        Vector2 d1 = derivative(u);
        return (1.0 / h) * (d1 - d0);
    }
    else
    {
        Vector2 d0 = derivative(u - h);
        Vector2 d1 = derivative(u + h);
        return (0.5 / h) * (d1 - d0);
    }
}

// Compute arc length using Simpson's rule with adaptive subdivision
double SplineSegment::computeArcLength() const
{
    // Use 16 intervals for Simpson's rule integration
    constexpr int n = 16;
    double h = 1.0 / n;
    double sum = derivative(0).magnitude() + derivative(1).magnitude();

    for (int i = 1; i < n; i++)
    {
        double t = i * h;
        double weight = (i % 2 == 0) ? 2.0 : 4.0;
        sum += weight * derivative(t).magnitude();
    }

    return (h / 3.0) * sum;
}

// Newton-Raphson iteration to find closest point on spline
ClosestPointResult SplineSegment::closestPoint(Vector2 point) const
{
    // Initial guess: linear projection onto segment P1-P2
    Vector2 P1toP2 = P2 - P1;
    Vector2 P1toPoint = point - P1;
    double linearT = Vector2::dot(P1toPoint, P1toP2) / Vector2::dot(P1toP2, P1toP2);
    double t = std::clamp(linearT, 0.0, 1.0);

    // Newton-Raphson refinement
    // We minimize f(t) = |C(t) - point|^2
    // f'(t) = 2 * dot(C(t) - point, C'(t))
    // f''(t) = 2 * (dot(C'(t), C'(t)) + dot(C(t) - point, C''(t)))
    // Newton step: t_new = t - f'(t) / f''(t)
    for (int iter = 0; iter < 5; iter++)
    {
        Vector2 C = evaluate(t) - point;
        Vector2 Cd = derivative(t);
        Vector2 Cdd = secondDerivative(t);

        double num = Vector2::dot(C, Cd);
        double den = Vector2::dot(Cd, Cd) + Vector2::dot(C, Cdd);

        if (std::abs(den) < 1e-10)
        {
            break;
        }

        double tNew = t - num / den;
        tNew = std::clamp(tNew, 0.0, 1.0);

        if (std::abs(tNew - t) < 1e-6)
        {
            break;
        }
        t = tNew;
    }

    Vector2 closest = evaluate(t);
    double distance = (point - closest).magnitude();
    return { t, distance };
}

static size_t wrapIndex(size_t i, size_t len)
{
    return i % len;
}

static bool pointsEqual(Vector2 a, Vector2 b)
{
    return std::abs(a.x - b.x) < 1e-6 && std::abs(a.y - b.y) < 1e-6;
}

static std::pair<std::vector<SplineSegment>, double> makeSplineSegments(const std::vector<Vector2>& trackPoints)
{
    // Check if track is already closed (first == last point)
    // If so, remove the duplicate last point
    std::vector<Vector2> points = trackPoints;
    if (points.size() > 1 && pointsEqual(points.front(), points.back()))
    {
        points.pop_back();
    }

    // For a closed track with N points, we create N segments
    // Each segment i uses control points: P[i-1], P[i], P[i+1], P[i+2]
    // with index wrapping for closed track

    size_t n = points.size();
    std::vector<SplineSegment> segments;
    segments.reserve(n);

    for (size_t i = 0; i < n; i++)
    {
        Vector2 P0 = points[wrapIndex(i + n - 1, n)];  // Previous point
        Vector2 P1 = points[i];                         // Segment start
        Vector2 P2 = points[wrapIndex(i + 1, n)];       // Segment end
        Vector2 P3 = points[wrapIndex(i + 2, n)];       // Next point after end

        segments.emplace_back(i, P0, P1, P2, P3);
    }

    // Compute arc lengths and cumulative distances
    double totalLength = 0;
    for (auto& segment : segments)
    {
        segment.startDistance = totalLength;
        segment.arcLength = segment.computeArcLength();
        totalLength += segment.arcLength;
    }

    return { std::move(segments), totalLength };
}

TrackPositionFinder::TrackPositionFinder(std::vector<SplineSegment> segments, double totalLength)
    : segments_(std::move(segments))
    , totalLength_(totalLength)
{
}

SplineSegment* TrackPositionFinder::next(SplineSegment* current)
{
    return &segments_[wrapIndex(current->id + 1, segments_.size())];
}

SplineSegment* TrackPositionFinder::prev(SplineSegment* current)
{
    return &segments_[wrapIndex(current->id + segments_.size() - 1, segments_.size())];
}

std::optional<FindPositionResult> TrackPositionFinder::findPosition(Vector2 point)
{
    // Bootstrap if no last position
    if (!lastSegment_)
    {
        lastSegment_ = &segments_[0];
    }

    SplineSegment* bestSegment = nullptr;
    double bestT = 0;
    double bestDistance = std::numeric_limits<double>::max();

    // Search starting from last known segment
    SplineSegment* current = lastSegment_;

    for (size_t i = 0; i < segments_.size() + 5; i++)
    {
        auto result = current->closestPoint(point);

        // Quick reject: if we're far from this segment, skip ahead
        if (result.distance > 30)
        {
            current = next(current);
            continue;
        }

        // Track the best match
        if (result.distance < bestDistance)
        {
            bestDistance = result.distance;
            bestSegment = current;
            bestT = result.t;
        }

        // If t is in the interior [0.1, 0.9], this is likely our segment
        if (result.t > 0.1 && result.t < 0.9 && result.distance < 20)
        {
            break;
        }

        // If t is near 1.0, check the next segment too
        if (result.t > 0.9)
        {
            auto nextResult = next(current)->closestPoint(point);
            if (nextResult.distance < bestDistance)
            {
                bestDistance = nextResult.distance;
                bestSegment = next(current);
                bestT = nextResult.t;
            }
            break;
        }

        // If t is near 0.0, check the previous segment
        if (result.t < 0.1)
        {
            auto prevResult = prev(current)->closestPoint(point);
            if (prevResult.distance < bestDistance)
            {
                bestDistance = prevResult.distance;
                bestSegment = prev(current);
                bestT = prevResult.t;
            }
            break;
        }

        current = next(current);
    }

    // No valid segment found
    if (!bestSegment || bestDistance > 20)
    {
        lastSegment_ = nullptr;
        return std::nullopt;
    }

    lastSegment_ = bestSegment;

    // Compute distance along track
    // For simplicity, use linear t -> arc length mapping (t ≈ arc fraction)
    double distanceAlongTrack = bestSegment->startDistance + bestT * bestSegment->arcLength;
    double trackFraction = distanceAlongTrack / totalLength_;

    // Compute signed cross-track distance
    // Positive = left of centerline (perpendicular to tangent direction)
    Vector2 closestPoint = bestSegment->evaluate(bestT);
    Vector2 toVehicle = point - closestPoint;

    // Get tangent, blending at segment boundaries to avoid sign flips
    Vector2 tangent;
    constexpr double blendZone = 0.15;

    if (bestT < blendZone)
    {
        // Blend with previous segment's tangent at t=1
        double blend = bestT / blendZone;
        Vector2 currTangent = bestSegment->derivative(bestT);
        Vector2 prevTangent = prev(bestSegment)->derivative(1.0);
        tangent = (blend * currTangent + (1.0 - blend) * prevTangent).normalize();
    }
    else if (bestT > 1.0 - blendZone)
    {
        // Blend with next segment's tangent at t=0
        double blend = (1.0 - bestT) / blendZone;
        Vector2 currTangent = bestSegment->derivative(bestT);
        Vector2 nextTangent = next(bestSegment)->derivative(0.0);
        tangent = (blend * currTangent + (1.0 - blend) * nextTangent).normalize();
    }
    else
    {
        tangent = bestSegment->derivative(bestT).normalize();
    }

    double crossTrack = Vector2::cross(tangent, toVehicle);

    return FindPositionResult{ trackFraction, distanceAlongTrack, crossTrack };
}

TrackPositionFinder makeTrackPositionFinder(const std::vector<Vector2>& trackPoints)
{
    auto [segments, totalLength] = makeSplineSegments(trackPoints);
    return TrackPositionFinder(std::move(segments), totalLength);
}

void dumpSplinePath(const std::vector<Vector2>& trackPoints, int pointsPerSegment)
{
    auto [segments, totalLength] = makeSplineSegments(trackPoints);

    std::cout << "{\n";
    std::cout << "  \"controlPoints\": [\n";
    for (size_t i = 0; i < trackPoints.size(); i++)
    {
        std::cout << "    [" << trackPoints[i].x << ", " << trackPoints[i].y << "]";
        if (i < trackPoints.size() - 1) std::cout << ",";
        std::cout << "\n";
    }
    std::cout << "  ],\n";

    std::cout << "  \"splinePath\": [\n";
    bool first = true;
    for (const auto& segment : segments)
    {
        for (int i = 0; i < pointsPerSegment; i++)
        {
            double t = static_cast<double>(i) / pointsPerSegment;
            Vector2 p = segment.evaluate(t);
            if (!first) std::cout << ",\n";
            first = false;
            std::cout << "    [" << p.x << ", " << p.y << "]";
        }
    }
    std::cout << "\n  ],\n";

    std::cout << "  \"segments\": [\n";
    for (size_t i = 0; i < segments.size(); i++)
    {
        const auto& seg = segments[i];
        std::cout << "    {\n";
        std::cout << "      \"id\": " << seg.id << ",\n";
        std::cout << "      \"P0\": [" << seg.P0.x << ", " << seg.P0.y << "],\n";
        std::cout << "      \"P1\": [" << seg.P1.x << ", " << seg.P1.y << "],\n";
        std::cout << "      \"P2\": [" << seg.P2.x << ", " << seg.P2.y << "],\n";
        std::cout << "      \"P3\": [" << seg.P3.x << ", " << seg.P3.y << "],\n";
        std::cout << "      \"arcLength\": " << seg.arcLength << ",\n";
        std::cout << "      \"startDistance\": " << seg.startDistance << "\n";
        std::cout << "    }";
        if (i < segments.size() - 1) std::cout << ",";
        std::cout << "\n";
    }
    std::cout << "  ],\n";

    std::cout << "  \"totalLength\": " << totalLength << "\n";
    std::cout << "}\n";
}

} // namespace lap_timer
