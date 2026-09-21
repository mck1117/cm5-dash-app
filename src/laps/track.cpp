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

SplineSegment::SplineSegment(size_t id, Vector2 p0, Vector2 p1, Vector2 p2, Vector2 p3)
    : ID(id)
    , P0(p0)
    , P1(p1)
    , P2(p2)
    , P3(p3)
    , t0_(0)
    , t1_(computeKnot(0, p0, p1))
    , t2_(computeKnot(t1_, p1, p2))
    , t3_(computeKnot(t2_, p2, p3))
{
    // Precompute reciprocals of knot differences (avoids repeated divisions)
    inv_t10_ = 1.0 / (t1_ - t0_);
    inv_t21_ = 1.0 / (t2_ - t1_);
    inv_t32_ = 1.0 / (t3_ - t2_);
    inv_t20_ = 1.0 / (t2_ - t0_);
    inv_t31_ = 1.0 / (t3_ - t1_);

    // Cache normalized tangents at endpoints for boundary blending
    tangentStart = derivative(0.0).normalize();
    tangentEnd = derivative(1.0).normalize();

    computeArcLength();
}

// Centripetal Catmull-Rom spline evaluation using Barry-Goldman algorithm
// Parameter u is in [0, 1], mapped to knot interval [t1, t2]
Vector2 SplineSegment::evaluate(double u) const
{
    // Map u from [0,1] to knot interval [t1, t2]
    double t = t1_ + u * (t2_ - t1_);

    // Precompute weight factors (using cached reciprocals)
    double w1a = (t1_ - t) * inv_t10_, w1b = (t - t0_) * inv_t10_;
    double w2a = (t2_ - t) * inv_t21_, w2b = (t - t1_) * inv_t21_;
    double w3a = (t3_ - t) * inv_t32_, w3b = (t - t2_) * inv_t32_;

    // Barry-Goldman pyramid algorithm - First level
    Vector2 A1 = w1a * P0 + w1b * P1;
    Vector2 A2 = w2a * P1 + w2b * P2;
    Vector2 A3 = w3a * P2 + w3b * P3;

    // Second level
    double wB1a = (t2_ - t) * inv_t20_, wB1b = (t - t0_) * inv_t20_;
    double wB2a = (t3_ - t) * inv_t31_, wB2b = (t - t1_) * inv_t31_;

    Vector2 B1 = wB1a * A1 + wB1b * A2;
    Vector2 B2 = wB2a * A2 + wB2b * A3;

    // Final level (reuse w2a, w2b for t2-t1 weights)
    return w2a * B1 + w2b * B2;
}

// Analytical first derivative of centripetal Catmull-Rom spline
Vector2 SplineSegment::derivative(double u) const
{
    // Map u from [0,1] to knot interval [t1, t2]
    double t = t1_ + u * (t2_ - t1_);

    // Precompute weight factors
    double w1a = (t1_ - t) * inv_t10_, w1b = (t - t0_) * inv_t10_;
    double w2a = (t2_ - t) * inv_t21_, w2b = (t - t1_) * inv_t21_;
    double w3a = (t3_ - t) * inv_t32_, w3b = (t - t2_) * inv_t32_;

    // First level values
    Vector2 A1 = w1a * P0 + w1b * P1;
    Vector2 A2 = w2a * P1 + w2b * P2;
    Vector2 A3 = w3a * P2 + w3b * P3;

    // First level derivatives (constant, using cached reciprocals)
    Vector2 dA1 = inv_t10_ * (P1 - P0);
    Vector2 dA2 = inv_t21_ * (P2 - P1);
    Vector2 dA3 = inv_t32_ * (P3 - P2);

    // Second level weights
    double wB1a = (t2_ - t) * inv_t20_, wB1b = (t - t0_) * inv_t20_;
    double wB2a = (t3_ - t) * inv_t31_, wB2b = (t - t1_) * inv_t31_;

    // Second level values
    Vector2 B1 = wB1a * A1 + wB1b * A2;
    Vector2 B2 = wB2a * A2 + wB2b * A3;

    // Second level derivatives (product rule)
    Vector2 dB1 = inv_t20_ * (A2 - A1) + wB1a * dA1 + wB1b * dA2;
    Vector2 dB2 = inv_t31_ * (A3 - A2) + wB2a * dA2 + wB2b * dA3;

    // Final derivative (product rule)
    Vector2 dC = inv_t21_ * (B2 - B1) + w2a * dB1 + w2b * dB2;

    // Chain rule: dC/du = dC/dt * dt/du = dC/dt * (t2_ - t1_)
    return (t2_ - t1_) * dC;
}

// Combined computation of C, dC, d2C - shares intermediate values
void SplineSegment::evaluateAll(double u, Vector2& C, Vector2& dC, Vector2& d2C) const
{
    // Map u from [0,1] to knot interval [t1, t2]
    double t = t1_ + u * (t2_ - t1_);

    // Precompute weight factors
    double w1a = (t1_ - t) * inv_t10_, w1b = (t - t0_) * inv_t10_;
    double w2a = (t2_ - t) * inv_t21_, w2b = (t - t1_) * inv_t21_;
    double w3a = (t3_ - t) * inv_t32_, w3b = (t - t2_) * inv_t32_;

    // First level values
    Vector2 A1 = w1a * P0 + w1b * P1;
    Vector2 A2 = w2a * P1 + w2b * P2;
    Vector2 A3 = w3a * P2 + w3b * P3;

    // First level derivatives (constant)
    Vector2 dA1 = inv_t10_ * (P1 - P0);
    Vector2 dA2 = inv_t21_ * (P2 - P1);
    Vector2 dA3 = inv_t32_ * (P3 - P2);

    // Second level weights
    double wB1a = (t2_ - t) * inv_t20_, wB1b = (t - t0_) * inv_t20_;
    double wB2a = (t3_ - t) * inv_t31_, wB2b = (t - t1_) * inv_t31_;

    // Second level values
    Vector2 B1 = wB1a * A1 + wB1b * A2;
    Vector2 B2 = wB2a * A2 + wB2b * A3;

    // Second level first derivatives
    Vector2 dB1 = inv_t20_ * (A2 - A1) + wB1a * dA1 + wB1b * dA2;
    Vector2 dB2 = inv_t31_ * (A3 - A2) + wB2a * dA2 + wB2b * dA3;

    // Second level second derivatives
    Vector2 d2B1 = (2.0 * inv_t20_) * (dA2 - dA1);
    Vector2 d2B2 = (2.0 * inv_t31_) * (dA3 - dA2);

    // Final values
    C = w2a * B1 + w2b * B2;

    // Final first derivative with chain rule
    Vector2 dC_dt = inv_t21_ * (B2 - B1) + w2a * dB1 + w2b * dB2;
    dC = (t2_ - t1_) * dC_dt;

    // Final second derivative with chain rule
    Vector2 d2C_dt2 = (2.0 * inv_t21_) * (dB2 - dB1) + w2a * d2B1 + w2b * d2B2;
    d2C = (t2_ - t1_) * (t2_ - t1_) * d2C_dt2;
}

// Tabulate cumulative arc length at evenly spaced u, integrating |C'(u)| over each interval
// with Simpson's rule
void SplineSegment::computeArcLength()
{
    constexpr double h = 1.0 / kArcTableIntervals;

    arcTable_[0] = 0;
    double speedStart = derivative(0).magnitude();
    for (size_t i = 0; i < kArcTableIntervals; i++)
    {
        double u = i * h;
        double speedMid = derivative(u + h / 2).magnitude();
        double speedEnd = derivative(u + h).magnitude();
        arcTable_[i + 1] = arcTable_[i] + (h / 6.0) * (speedStart + 4.0 * speedMid + speedEnd);
        speedStart = speedEnd;
    }

    arcLength = arcTable_.back();
}

double SplineSegment::distanceAt(double u) const
{
    // Start from the nearest tabulated point at or below u, then integrate the rest of the way
    // with one more Simpson step rather than interpolating linearly across the table interval
    constexpr double h = 1.0 / kArcTableIntervals;

    u = std::clamp(u, 0.0, 1.0);
    size_t i = std::min(static_cast<size_t>(u * kArcTableIntervals), kArcTableIntervals - 1);
    double u0 = i * h;

    double speedStart = derivative(u0).magnitude();
    double speedMid = derivative((u0 + u) / 2).magnitude();
    double speedEnd = derivative(u).magnitude();
    return arcTable_[i] + ((u - u0) / 6.0) * (speedStart + 4.0 * speedMid + speedEnd);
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
    Vector2 C, Cd, Cdd;
    for (int iter = 0; iter < 5; iter++)
    {
        evaluateAll(t, C, Cd, Cdd);
        Vector2 diff = C - point;

        double num = Vector2::dot(diff, Cd);
        double den = Vector2::dot(Cd, Cd) + Vector2::dot(diff, Cdd);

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

    // Final evaluation (C already has last iteration's value, but t may have changed)
    double distance = (point - C).magnitude();
    return {t, distance};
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
        Vector2 P0 = points[wrapIndex(i + n - 1, n)]; // Previous point
        Vector2 P1 = points[i];                       // Segment start
        Vector2 P2 = points[wrapIndex(i + 1, n)];     // Segment end
        Vector2 P3 = points[wrapIndex(i + 2, n)];     // Next point after end

        segments.emplace_back(i, P0, P1, P2, P3);
    }

    // Compute arc lengths and cumulative distances
    double totalLength = 0;
    for (auto& segment : segments)
    {
        segment.startDistance = totalLength;
        totalLength += segment.arcLength;
    }

    return {std::move(segments), totalLength};
}

TrackPositionFinder::TrackPositionFinder(std::vector<SplineSegment> segments, double totalLength)
    : segments_(std::move(segments))
    , totalLength_(totalLength)
{
}

SplineSegment* TrackPositionFinder::next(SplineSegment* current)
{
    return &segments_[wrapIndex(current->ID + 1, segments_.size())];
}

SplineSegment* TrackPositionFinder::prev(SplineSegment* current)
{
    return &segments_[wrapIndex(current->ID + segments_.size() - 1, segments_.size())];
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
    double distanceAlongTrack = bestSegment->startDistance + bestSegment->distanceAt(bestT);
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
        // Blend with previous segment's cached tangent at t=1
        double blend = bestT / blendZone;
        Vector2 currTangent = bestSegment->derivative(bestT).normalize();
        tangent = (blend * currTangent + (1.0 - blend) * prev(bestSegment)->tangentEnd).normalize();
    }
    else if (bestT > 1.0 - blendZone)
    {
        // Blend with next segment's cached tangent at t=0
        double blend = (1.0 - bestT) / blendZone;
        Vector2 currTangent = bestSegment->derivative(bestT).normalize();
        tangent = (blend * currTangent + (1.0 - blend) * next(bestSegment)->tangentStart).normalize();
    }
    else
    {
        tangent = bestSegment->derivative(bestT).normalize();
    }

    double crossTrack = Vector2::cross(tangent, toVehicle);

    return FindPositionResult{trackFraction, distanceAlongTrack, crossTrack};
}

TrackPositionFinder makeTrackPositionFinder(const std::vector<Vector2>& trackPoints)
{
    auto [segments, totalLength] = makeSplineSegments(trackPoints);
    return TrackPositionFinder(std::move(segments), totalLength);
}

std::vector<Vector2> sampleSplinePath(const std::vector<Vector2>& trackPoints)
{
    if (trackPoints.size() < 2)
    {
        // Range construction rather than a copy: with the size narrowed to 0 or 1, GCC 14
        // mis-analyses the copy constructor's memmove and trips -Warray-bounds.
        return {trackPoints.begin(), trackPoints.end()};
    }

    // Enough to keep even a tight corner smooth in track metres; consumers reduce from
    // here for their own resolution.
    constexpr int pointsPerSegment = 12;

    auto [segments, totalLength] = makeSplineSegments(trackPoints);

    std::vector<Vector2> path;
    path.reserve(segments.size() * pointsPerSegment);

    for (const auto& segment : segments)
    {
        for (int i = 0; i < pointsPerSegment; i++)
        {
            path.push_back(segment.evaluate(static_cast<double>(i) / pointsPerSegment));
        }
    }

    return path;
}

void dumpSplinePath(const std::vector<Vector2>& trackPoints, int pointsPerSegment)
{
    auto [segments, totalLength] = makeSplineSegments(trackPoints);

    std::cout << "{\n";
    std::cout << "  \"controlPoints\": [\n";
    for (size_t i = 0; i < trackPoints.size(); i++)
    {
        std::cout << "    [" << trackPoints[i].x << ", " << trackPoints[i].y << "]";
        if (i < trackPoints.size() - 1)
        {
            std::cout << ",";
        }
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
            if (!first)
            {
                std::cout << ",\n";
            }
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
        std::cout << "      \"id\": " << seg.ID << ",\n";
        std::cout << "      \"P0\": [" << seg.P0.x << ", " << seg.P0.y << "],\n";
        std::cout << "      \"P1\": [" << seg.P1.x << ", " << seg.P1.y << "],\n";
        std::cout << "      \"P2\": [" << seg.P2.x << ", " << seg.P2.y << "],\n";
        std::cout << "      \"P3\": [" << seg.P3.x << ", " << seg.P3.y << "],\n";
        std::cout << "      \"arcLength\": " << seg.arcLength << ",\n";
        std::cout << "      \"startDistance\": " << seg.startDistance << "\n";
        std::cout << "    }";
        if (i < segments.size() - 1)
        {
            std::cout << ",";
        }
        std::cout << "\n";
    }
    std::cout << "  ],\n";

    std::cout << "  \"totalLength\": " << totalLength << "\n";
    std::cout << "}\n";
}

} // namespace lap_timer
