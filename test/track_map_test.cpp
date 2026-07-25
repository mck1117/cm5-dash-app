#include <gtest/gtest.h>

#include "laps/lap_timer.h"
#include "test_helpers.h"
#include "ui/gauges/track_map.h"

#include <cmath>
#include <limits>

// raylib also has a Vector2 (floats, screen space); this one is track-local metres.
using TrackPoint = lap_timer::Vector2;

namespace
{

// A 100m square, counter-clockwise from the origin corner.
const std::vector<TrackPoint> kSquare = {{0, 0}, {100, 0}, {100, 100}, {0, 100}};

// Long and thin: 400m along x, 10m along y. Which axis limits the fit depends on the
// rotation, which is the point of the tests that use it.
const std::vector<TrackPoint> kStrip = {{0, 0}, {400, 0}, {400, 10}, {0, 10}};

ui::TrackMap makeMap(std::vector<TrackPoint> path, Vector2 size, float rotation)
{
    return ui::TrackMap(std::move(path), nullptr, nullptr, {0, 0}, size, rotation);
}

} // anonymous namespace

TEST(TrackMapTest, SquareFitsCentredAndNorthUp)
{
    auto map = makeMap(kSquare, {200, 200}, 0.0f);

    // 200px box, ~10px of padding for the car dot and line width, 100m of track.
    EXPECT_NEAR(map.scale(), 1.8, 1e-3);

    auto southWest = map.project({0, 0});
    auto northEast = map.project({100, 100});

    // Centred: the corners sit symmetrically about the middle of the gauge.
    EXPECT_NEAR(southWest.x, 10.0f, 0.01);
    EXPECT_NEAR(northEast.x, 190.0f, 0.01);

    // North is up, so more northerly points have a *smaller* screen y.
    EXPECT_NEAR(southWest.y, 190.0f, 0.01);
    EXPECT_NEAR(northEast.y, 10.0f, 0.01);
}

TEST(TrackMapTest, AspectRatioPreservedInAWideGauge)
{
    auto map = makeMap(kSquare, {400, 200}, 0.0f);

    // Height is the tighter constraint, and both axes use that one scale.
    EXPECT_NEAR(map.scale(), 1.8, 1e-3);

    auto southWest = map.project({0, 0});
    auto northEast = map.project({100, 100});

    // Still square, and still centred in the wider box.
    EXPECT_NEAR(northEast.x - southWest.x, southWest.y - northEast.y, 1e-3);
    EXPECT_NEAR((southWest.x + northEast.x) / 2, 200.0f, 1e-3);
}

TEST(TrackMapTest, RotationTurnsTheMapClockwise)
{
    auto map = makeMap(kSquare, {200, 200}, 90.0f);

    auto south = map.project({50, 0});
    auto north = map.project({50, 100});

    // Rotated 90 clockwise, the northern end of the track points east on screen.
    EXPECT_GT(north.x, south.x);
    EXPECT_NEAR(north.y, south.y, 1e-3);

    // A square is the same size whichever way it's turned.
    EXPECT_NEAR(map.scale(), 1.8, 1e-3);
}

TEST(TrackMapTest, RotationOfOneEightyFlipsBothAxes)
{
    auto upright = makeMap(kSquare, {200, 200}, 0.0f);
    auto flipped = makeMap(kSquare, {200, 200}, 180.0f);

    auto a = upright.project({0, 0});
    auto b = flipped.project({0, 0});

    // Same corner, opposite side of the (centred) map.
    EXPECT_NEAR(a.x + b.x, 200.0f, 1e-3);
    EXPECT_NEAR(a.y + b.y, 200.0f, 1e-3);
}

TEST(TrackMapTest, FitFollowsTheRotatedExtent)
{
    // Unrotated the strip is limited by the gauge's width...
    auto upright = makeMap(kStrip, {400, 200}, 0.0f);
    EXPECT_NEAR(upright.scale(), 380.0 / 400.0, 1e-3);

    // ...and turned on its side, by the (much shorter) height.
    auto sideways = makeMap(kStrip, {400, 200}, 90.0f);
    EXPECT_NEAR(sideways.scale(), 180.0 / 400.0, 1e-3);
}

TEST(TrackMapTest, EveryPointStaysInsideTheGauge)
{
    const Vector2 size = {300, 180};

    for (float rotation : {0.0f, 37.0f, 90.0f, 180.0f, -125.0f})
    {
        auto map = makeMap(kStrip, size, rotation);

        for (const auto& p : map.screenPath())
        {
            EXPECT_GE(p.x, 0.0f) << "rotation: " << rotation;
            EXPECT_LE(p.x, size.x) << "rotation: " << rotation;
            EXPECT_GE(p.y, 0.0f) << "rotation: " << rotation;
            EXPECT_LE(p.y, size.y) << "rotation: " << rotation;
        }
    }
}

TEST(TrackMapTest, CarPositionUsesTheSameProjectionAsTheTrack)
{
    ControllableChannelProvider provider;
    auto* x = provider.addChannel("lap.positionX");
    auto* y = provider.addChannel("lap.positionY");
    x->set(100);
    y->set(0);

    ui::TrackMap map(kSquare, x, y, {0, 0}, {200, 200}, 45.0f);

    ASSERT_EQ(map.screenPath().size(), kSquare.size());

    auto car = map.project({100, 0});
    EXPECT_FLOAT_EQ(car.x, map.screenPath()[1].x);
    EXPECT_FLOAT_EQ(car.y, map.screenPath()[1].y);
}

// The map draws the LapTimer's track points while the car dot comes from
// lap.positionX/lap.positionY, which the same LapTimer publishes. If those two ever drift
// apart the car floats off the map, so drive real coordinates through the real wiring.
TEST(TrackMapTest, RealTrackPutsTheCarOnTheDrawnPath)
{
    data::ChannelManager channels;

    auto gps = std::make_unique<ControllableChannelProvider>();
    auto* latitude = gps->addChannel("latitude");
    auto* longitude = gps->addChannel("longitude");
    channels.add(std::move(gps));

    nlohmann::json config = {{"trackPath", "../test_data/tracks/ridge_new/ridge.csv"}};
    auto timer = lap_timer::makeLapTimer(config, channels);
    ASSERT_NE(timer, nullptr);

    auto* lapTimer = timer.get();
    channels.add(std::move(timer));

    // The gauge's geometry: the points the timer loaded, no second trip to the file.
    auto path = lap_timer::sampleSplinePath(lapTimer->trackPoints(), 12);
    ASSERT_GT(path.size(), lapTimer->trackPoints().size());

    ui::TrackMap map(
        path, channels.getChannel("lap.positionX"), channels.getChannel("lap.positionY"), {0, 0}, {480, 320}, 25.0f);

    // Park the car on a track point (line 78 of the file) and let the timer convert it.
    latitude->set(47.256937);
    longitude->set(-123.1862509);
    lapTimer->update();

    auto x = channels.getChannel("lap.positionX")->get();
    auto y = channels.getChannel("lap.positionY")->get();
    ASSERT_TRUE(x.has_value());
    ASSERT_TRUE(y.has_value());

    const auto car = map.project({*x, *y});

    float nearest = std::numeric_limits<float>::max();
    for (const auto& p : map.screenPath())
    {
        nearest = std::min(nearest, std::hypot(p.x - car.x, p.y - car.y));
    }

    // Ridge is ~2.5km across a 480px gauge, so a pixel is several metres: the dot lands
    // on the line, not somewhere else on the page.
    EXPECT_LT(nearest, 3.0f) << "car dot is " << nearest << "px off the drawn track";
}

TEST(TrackMapTest, EmptyTrackIsHarmless)
{
    auto map = makeMap({}, {200, 200}, 30.0f);

    EXPECT_TRUE(map.screenPath().empty());
    EXPECT_NEAR(map.scale(), 1.0, 1e-9);

    // Still projects onto the centre of the gauge rather than off into nowhere.
    auto p = map.project({0, 0});
    EXPECT_FLOAT_EQ(p.x, 100.0f);
    EXPECT_FLOAT_EQ(p.y, 100.0f);
}
