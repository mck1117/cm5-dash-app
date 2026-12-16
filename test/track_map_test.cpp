#include <gtest/gtest.h>

#include "laps/lap_timer.h"
#include "test_helpers.h"
#include "ui/gauges/track_map.h"
#include "ui/page.h"

#include <algorithm>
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
    auto path = lap_timer::sampleSplinePath(lapTimer->trackPoints());
    ASSERT_GT(path.size(), lapTimer->trackPoints().size());

    ui::TrackMap map(
        path, channels.getChannel("lap.positionX"), channels.getChannel("lap.positionY"), {0, 0}, {480, 320}, 25.0f);

    // Park the car on a track point (line 78 of the file) and let the timer convert it. One fix,
    // so both coordinates share its sample time: the timer only takes a position whose
    // latitude and longitude read as one measurement.
    const auto fixTime = data::Clock::now();
    latitude->set(47.256937, fixTime);
    longitude->set(-123.1862509, fixTime);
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

// With more than one lap timer configured, a track map says which one's geometry it draws
// with "prefix"; leaving it out takes the first. Page only exposes how many gauges survived
// construction, which is what distinguishes "found a timer" from "didn't".
TEST(TrackMapTest, PrefixPicksWhichTimerTheMapDraws)
{
    data::ChannelManager channels;

    auto gps = std::make_unique<ControllableChannelProvider>();
    gps->addChannel("latitude");
    gps->addChannel("longitude");
    channels.add(std::move(gps));

    const nlohmann::json trackPath = {{"trackPath", "../test_data/tracks/ridge_new/ridge.csv"}};

    nlohmann::json canConfig = trackPath;
    canConfig["prefix"] = "can";

    auto first = lap_timer::makeLapTimer(trackPath, channels);
    auto second = lap_timer::makeLapTimer(canConfig, channels);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);

    std::vector<lap_timer::LapTimer*> timers{first.get(), second.get()};
    channels.add(std::move(first));
    channels.add(std::move(second));

    auto pageWith = [&](const nlohmann::json& map)
    {
        return ui::Page(nlohmann::json{{"gauges", nlohmann::json::array({map})}}, channels, nullptr, timers);
    };

    const nlohmann::json placement = {
        {"type", "track_map"}, {"center_x", 0.5}, {"center_y", 0.5}, {"width", 0.5}, {"height", 0.5}};

    nlohmann::json canMap = placement;
    canMap["prefix"] = "can";

    nlohmann::json missingMap = placement;
    missingMap["prefix"] = "nope";

    EXPECT_EQ(pageWith(placement).gaugeCount(), 1u); // no prefix -> first timer
    EXPECT_EQ(pageWith(canMap).gaugeCount(), 1u);
    EXPECT_EQ(pageWith(missingMap).gaugeCount(), 0u);

    // With no timers at all there's no geometry to draw, prefix or not.
    EXPECT_EQ(ui::Page(nlohmann::json{{"gauges", nlohmann::json::array({placement})}}, channels).gaugeCount(), 0u);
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

// The spline is sampled in track metres with no idea how many pixels the gauge will get,
// so TrackMap simplifies the projected path. These cover the two things that has to get
// right: it must actually shed points, and it must not move the drawn line off the track.
namespace
{

std::vector<TrackPoint> ridgePath()
{
    data::ChannelManager channels;

    // makeLapTimer resolves its GPS channels up front, so they have to exist first.
    auto gps = std::make_unique<ControllableChannelProvider>();
    gps->addChannel("latitude");
    gps->addChannel("longitude");
    channels.add(std::move(gps));

    nlohmann::json config = {{"trackPath", "../test_data/tracks/ridge_new/ridge.csv"}};
    auto timer = lap_timer::makeLapTimer(config, channels);

    if (!timer)
    {
        return {};
    }

    return lap_timer::sampleSplinePath(timer->trackPoints());
}

// Distance from p to the segment ab, which is what "did the outline move" means for a
// polyline -- perpendicular distance to the infinite line isn't enough near the ends.
float distanceToSegment(Vector2 p, Vector2 a, Vector2 b)
{
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float lengthSq = dx * dx + dy * dy;

    float t = 0.0f;
    if (lengthSq > 1e-12f)
    {
        t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / lengthSq, 0.0f, 1.0f);
    }

    const float ex = p.x - (a.x + t * dx);
    const float ey = p.y - (a.y + t * dy);

    return std::sqrt(ex * ex + ey * ey);
}

} // anonymous namespace

TEST(TrackMapTest, SimplificationFollowsTheDrawnSize)
{
    const auto path = ridgePath();
    ASSERT_FALSE(path.empty());

    ui::TrackMap thumbnail(path, nullptr, nullptr, {0, 0}, {320, 144}, 0.0f);
    ui::TrackMap fullPage(path, nullptr, nullptr, {0, 0}, {1280, 720}, 0.0f);

    // A thumbnail can't show detail a full-page map can, so it must keep fewer points...
    EXPECT_LT(thumbnail.screenPath().size(), fullPage.screenPath().size());

    // ...and both must be a real reduction on the ~1860 sampled points, or the whole
    // exercise bought nothing.
    EXPECT_LT(thumbnail.screenPath().size(), path.size() / 4);
    EXPECT_LT(fullPage.screenPath().size(), path.size());

    // A closed loop still needs enough points to be a loop.
    EXPECT_GE(thumbnail.screenPath().size(), 8u);
}

TEST(TrackMapTest, SimplifiedOutlineStaysOnTheTrack)
{
    const auto path = ridgePath();
    ASSERT_FALSE(path.empty());

    ui::TrackMap map(path, nullptr, nullptr, {0, 0}, {320, 144}, 25.0f);
    const auto& simplified = map.screenPath();
    ASSERT_GE(simplified.size(), 2u);

    // Every point of the full-detail path must still lie under the simplified outline.
    // The line is drawn at least 2px wide, so a sub-pixel deviation is invisible.
    for (const auto& worldPoint : path)
    {
        const Vector2 original = map.project(worldPoint);

        float nearest = std::numeric_limits<float>::max();
        for (size_t i = 0; i < simplified.size(); i++)
        {
            nearest =
                std::min(nearest, distanceToSegment(original, simplified[i], simplified[(i + 1) % simplified.size()]));
        }

        EXPECT_LT(nearest, 1.0f) << "track point drifted off the simplified outline";
    }
}
