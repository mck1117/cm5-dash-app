#include "track.h"

#include <iostream>

namespace lap_timer
{

TrackSegment::TrackSegment(size_t id, Vector2 first, Vector2 second, double startDistance)
    : id(id)
    , first(first)
    , second(second)
    , relative(second - first)
    , direction(relative.normalize())
    , length(relative.magnitude())
    , startDistance(startDistance)
{
}

static std::pair<std::vector<TrackSegment>, double> makeTrackSegments(const std::vector<Vector2>& trackPoints)
{
    std::vector<TrackSegment> segments;

    segments.reserve(trackPoints.size() - 1);

    // First pass: create segments with temporary startDistance (will be recalculated)
    for (size_t i = 0; i < trackPoints.size() - 1; i++)
    {
        TrackSegment segment(i, trackPoints[i], trackPoints[i + 1], 0);
        segments.push_back(segment);
    }

    // Precompute arc geometry for all segments
    for (auto& segment : segments)
    {
        segment.precompute(segments);
    }

    // Second pass: recalculate startDistance using arc length for corners
    // We need to rebuild segments with correct startDistance values
    std::vector<TrackSegment> finalSegments;
    finalSegments.reserve(segments.size());
    double totalLength = 0;

    for (size_t i = 0; i < segments.size(); i++)
    {
        TrackSegment segment(i, segments[i].first, segments[i].second, totalLength);
        finalSegments.push_back(segment);

        // Precompute to get looksLikeStraight and cornerArcLength
        finalSegments[i].precompute(finalSegments.size() == segments.size() ? finalSegments : segments);

        // Use arc length for corners, linear length for straights
        if (finalSegments[i].looksLikeStraight)
        {
            totalLength += finalSegments[i].length;
        }
        else
        {
            totalLength += finalSegments[i].cornerArcLength;
        }
    }

    // Final precompute pass with complete segment list
    for (auto& segment : finalSegments)
    {
        segment.precompute(finalSegments);
    }

    return {finalSegments, totalLength};
}

size_t prevIndex(size_t i, size_t len)
{
    if (i == 0)
    {
        return len - 1;
    }

    return i - 1;
}

size_t nextIndex(size_t i, size_t len)
{
    if (i == len - 1)
    {
        return 0;
    }

    return i + 1;
}

void TrackSegment::precompute(const std::vector<TrackSegment>& segments)
{
    const auto& previous = segments[prevIndex(id, segments.size())];
    const auto& next = segments[nextIndex(id, segments.size())];

    auto prevSum = previous.direction + direction;
    // b1 is a vector pointed to the right, mid way between the previous segment and the current segment
    B1 = { prevSum.y, -prevSum.x };

    auto nextSum = direction + next.direction;
    // b2 is a vector pointed to the right, mid way between the current segment and the next segment
    B2 = { nextSum.y, -nextSum.x };

    // dot(A, B) = |A| |B| cos(theta)
    double angleBetween = std::acos(Vector2::dot(B1, B2) / (B1.magnitude() * B2.magnitude()));

    // 0.052 radians ~= 3 degrees
    looksLikeStraight = angleBetween < 0.052;

    // Find the intersection point between vectors b1 and b2 - this is the "instant center" of the corner
    double cross3 = Vector2::cross(B2, -relative);
    double cross4 = Vector2::cross(B2, B1 - relative);
    float t = cross3 / (cross3 - cross4);
    InstantCenter = first + Vector2{ B1.x * t, B1.y * t };

    // Vectors from the instant center to the start/end of this segment
    CA = first - InstantCenter;
    CB = second - InstantCenter;

    // Left turns need the sign flipped on the cross track offset
    isLeftTurnSegment = Vector2::cross(CB, direction) > 0;

    // Precompute arc geometry for corners
    cornerRadius = CA.magnitude();
    angleA = std::atan2(CA.y, CA.x);
    angleB = std::atan2(CB.y, CB.x);

    // Handle angle wrapping: ensure angleB - angleA has the correct sign for turn direction
    // For right turns (isLeftTurnSegment == false), angle decreases (clockwise)
    // For left turns (isLeftTurnSegment == true), angle increases (counter-clockwise)
    double deltaAngle = angleB - angleA;

    // Normalize to [-PI, PI]
    while (deltaAngle > M_PI) deltaAngle -= 2 * M_PI;
    while (deltaAngle < -M_PI) deltaAngle += 2 * M_PI;

    // Compute arc length (always positive)
    cornerArcLength = cornerRadius * std::abs(deltaAngle);
}

CrossTrackResult TrackSegment::crossTrack(Vector2 point) const
{
    auto startToPoint = point - first;

    // theta = angle between track segment and (vehicle - start) vector
    double crossProduct = Vector2::cross(relative, startToPoint);
    double theta = std::atan2(crossProduct, Vector2::dot(relative, startToPoint));

    float distanceFromStart = startToPoint.magnitude();
    float scalarLength = distanceFromStart * std::cos(theta);
    float crossTrack = distanceFromStart * std::sin(theta);

    return {
        .distanceAlong = distanceFromStart,
        .fractionAlong = scalarLength / length,
        .crossTrack = crossTrack
    };
}

CrossTrackResult TrackSegment::crossTrackArc(Vector2 point) const
{
    // Arc-based interpolation for corners
    // Uses angle from InstantCenter to determine position along the arc

    Vector2 toVehicle = point - InstantCenter;
    double angleV = std::atan2(toVehicle.y, toVehicle.x);

    // Compute delta angles, handling wrapping
    double deltaAB = angleB - angleA;
    double deltaAV = angleV - angleA;

    // Normalize both to [-PI, PI] first
    while (deltaAB > M_PI) deltaAB -= 2 * M_PI;
    while (deltaAB < -M_PI) deltaAB += 2 * M_PI;
    while (deltaAV > M_PI) deltaAV -= 2 * M_PI;
    while (deltaAV < -M_PI) deltaAV += 2 * M_PI;

    // Fraction along arc based on angle interpolation
    double fractionAlong = 0.0;
    if (std::abs(deltaAB) > 1e-6)
    {
        fractionAlong = deltaAV / deltaAB;
    }

    // Cross-track is the difference between vehicle radius and corner radius
    // Positive = outside of corner (further from InstantCenter)
    // Need to flip sign for left turns to match linear crossTrack convention
    double vehicleRadius = toVehicle.magnitude();
    double crossTrackValue = vehicleRadius - cornerRadius;
    if (isLeftTurnSegment)
    {
        crossTrackValue = -crossTrackValue;
    }

    // Distance along is fraction times arc length
    double distanceAlong = fractionAlong * cornerArcLength;

    return {
        .distanceAlong = distanceAlong,
        .fractionAlong = fractionAlong,
        .crossTrack = crossTrackValue
    };
}

TrackPositionFinder::TrackPositionFinder(const std::vector<TrackSegment>& segments, double totalLength)
    : segments_(segments)
    , totalLength_(totalLength)
{
}

std::optional<FindPositionResult> TrackPositionFinder::findPosition(Vector2 point)
{
    if (auto result = findPositionImpl(point))
    {
        auto& s = result.value().segment;

        lastPosition_ = &s;

        const auto& xtrack = result.value().positionWithinSegment;
        double distanceAlongTrack;

        if (s.looksLikeStraight)
        {
            // Use linear projection for straight segments
            distanceAlongTrack = s.startDistance + xtrack.fractionAlong * s.length;
        }
        else
        {
            // Use arc-based interpolation for distance along corners
            auto arcResult = s.crossTrackArc(point);
            distanceAlongTrack = s.startDistance + arcResult.fractionAlong * s.cornerArcLength;
        }

        double trackFraction = distanceAlongTrack / totalLength_;

        // Always use linear cross-track (perpendicular to segment) for consistency at boundaries
        return FindPositionResult{ trackFraction, distanceAlongTrack, xtrack.crossTrack };
    }
    else
    {
        lastPosition_ = nullptr;
        return std::nullopt;
    }
}

std::optional<TrackPositionFinder::FindPositionResultInternal> TrackPositionFinder::findPositionImpl(Vector2 point)
{
    // bootstrap if lost on track
    if (!lastPosition_)
    {
        lastPosition_ = &segments_[0];
    }

    TrackSegment* current = lastPosition_;

    for (size_t i = 0; i < segments_.size() + 5; i++)
    {
        // 3 conditions to be in the right spot:
        // 1. cross track error to this segment is reasonable
        // 2. ahead of previous segment
        // 3. behind next segment

        // If the cross track error or frac is huge, we're in the wrong part of the track.
        auto xtrack = current->crossTrack(point);

        if (std::abs(xtrack.crossTrack) > 20 || xtrack.fractionAlong > 2 || xtrack.fractionAlong < -1)
        {
            // this isn't it, check the next segment
            current = next(current);
            continue;
        }

        // Did you exactly hit the start of a segment?
        if (xtrack.fractionAlong == 0)
        {
            return FindPositionResultInternal{*current, xtrack};
        }

        bool afterLastSector = Vector2::cross(point - current->first, current->B1) < 0;
        bool beforeNextSector = Vector2::cross(point - current->second, current->B2) > 0;

        if (afterLastSector && beforeNextSector)
        {
            return FindPositionResultInternal{*current, xtrack};
        }

        // Search forward from the current point. Hopefully you're driving on the track forward...
        current = next(current);
    }

    return std::nullopt;
}

TrackSegment* TrackPositionFinder::next(TrackSegment* current)
{
    return &segments_[nextIndex(current->id, segments_.size())];
}

TrackPositionFinder makeTrackPositionFinder(const std::vector<Vector2>& trackPoints)
{
    auto segs = makeTrackSegments(trackPoints);

    TrackPositionFinder tpf(segs.first, segs.second);

    return tpf;
}

} // namespace lap_timer
