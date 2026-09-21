#include <gtest/gtest.h>

#include "laps/track.h"
#include "laps/track_file.h"

#include <algorithm>
#include <cmath>

using lap_timer::SplineSegment;
using lap_timer::Vector2;

// Collinear control points make the segment a straight line along x, so the true distance
// from its start is just x -- but with a 300 m segment between 5 m neighbours, the parameter
// runs slowly near the ends and fast in the middle, so u is far from proportional to distance.
TEST(SplineSegmentTest, DistanceAtFollowsTheCurveNotTheParameter)
{
    SplineSegment segment(0, {-5, 0}, {0, 0}, {300, 0}, {305, 0});

    EXPECT_NEAR(segment.arcLength, 300.0, 0.01);

    double worstParameterError = 0;
    for (int i = 0; i <= 100; i++)
    {
        double u = i / 100.0;
        double trueDistance = segment.evaluate(u).x;

        EXPECT_NEAR(segment.distanceAt(u), trueDistance, 0.01) << "u = " << u;
        worstParameterError = std::max(worstParameterError, std::abs(u * segment.arcLength - trueDistance));
    }

    // The test would be vacuous if u happened to be nearly proportional here.
    EXPECT_GT(worstParameterError, 10.0);
}

TEST(SplineSegmentTest, DistanceAtClampsOutsideTheSegment)
{
    SplineSegment segment(0, {-5, 0}, {0, 0}, {300, 0}, {305, 0});

    EXPECT_DOUBLE_EQ(segment.distanceAt(-0.5), 0.0);
    EXPECT_DOUBLE_EQ(segment.distanceAt(0.0), 0.0);
    EXPECT_DOUBLE_EQ(segment.distanceAt(1.0), segment.arcLength);
    EXPECT_DOUBLE_EQ(segment.distanceAt(1.5), segment.arcLength);
}

// On the real track file, walk the car along the centreline and check that
// distanceFromStart advances by the length actually driven. ridge_new has straights of
// 300+ m between points ~10 m apart, where the old u * arcLength mapping was off by up
// to 22 m mid-segment.
TEST(TrackPositionFinderTest, DistanceMatchesLengthDrivenOnRealTrack)
{
    auto track = lap_timer::loadTrackFile("../test_data/tracks/ridge_new/ridge.csv");
    ASSERT_TRUE(track.has_value());

    // The file closes the loop by repeating its first point; the finder drops that too.
    std::vector<Vector2> points = track->points;
    ASSERT_NEAR((points.front() - points.back()).magnitude(), 0.0, 1e-6);
    points.pop_back();

    auto finder = lap_timer::makeTrackPositionFinder(points);
    const size_t n = points.size();

    double worstError = 0;
    for (size_t i = 0; i < n; i++)
    {
        SplineSegment segment(i, points[(i + n - 1) % n], points[i], points[(i + 1) % n], points[(i + 2) % n]);

        // Segment 0 starts on the start/finish line, which can read as either end of the lap.
        double startDistance = 0;
        if (i > 0)
        {
            auto start = finder.findPosition(segment.evaluate(0.0));
            ASSERT_TRUE(start.has_value()) << "segment " << i;
            startDistance = start->distanceFromStart;
        }

        // Ground truth: a dense polyline along this segment
        constexpr int steps = 2000;
        double driven = 0;
        Vector2 previous = segment.evaluate(0.0);
        for (int k = 1; k < steps; k++)
        {
            Vector2 p = segment.evaluate(static_cast<double>(k) / steps);
            driven += (p - previous).magnitude();
            previous = p;

            if (k % 200 != 0)
            {
                continue;
            }

            auto position = finder.findPosition(p);
            ASSERT_TRUE(position.has_value()) << "segment " << i << " step " << k;

            double error = std::abs(position->distanceFromStart - startDistance - driven);
            worstError = std::max(worstError, error);
        }
    }

    EXPECT_LT(worstError, 0.05) << "distanceFromStart strays from the length driven by up to " << worstError << " m";
}
