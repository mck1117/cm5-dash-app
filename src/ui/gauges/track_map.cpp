#include "track_map.h"
#include "data/channel.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace ui
{

namespace
{

// Perpendicular tolerance for the screen-space simplification, in pixels. The outline is
// drawn at lineWidth_ >= 2, so a deviation of well under a pixel cannot be seen.
constexpr float kSimplifyTolerancePx = 0.75f;

// Squared distance from p to the infinite line through a and b.
float perpendicularDistanceSq(Vector2 p, Vector2 a, Vector2 b)
{
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float lengthSq = dx * dx + dy * dy;

    // Degenerate segment: measure from the coincident endpoint instead.
    if (lengthSq < 1e-12f)
    {
        const float ex = p.x - a.x;
        const float ey = p.y - a.y;
        return ex * ex + ey * ey;
    }

    const float cross = (p.x - a.x) * dy - (p.y - a.y) * dx;

    return cross * cross / lengthSq;
}

// Ramer-Douglas-Peucker. Keeps the points that carry the shape and drops the ones that
// only subdivide a straight -- the opposite of a fixed-spacing filter, which would thin
// out precisely the tight corners where the sampling is densest. Iterative so that a
// densely sampled track can't run the stack deep.
std::vector<Vector2> simplify(const std::vector<Vector2>& points, float tolerance)
{
    if (points.size() < 3)
    {
        return points;
    }

    // vector<char> rather than vector<bool>: the latter's proxy reference trips
    // -Wnull-dereference on GCC, and this is a build with -Werror.
    std::vector<char> keep(points.size(), 0);
    keep.front() = 1;
    keep.back() = 1;

    const float toleranceSq = tolerance * tolerance;
    std::vector<std::pair<size_t, size_t>> pending{{0, points.size() - 1}};

    while (!pending.empty())
    {
        const auto [first, last] = pending.back();
        pending.pop_back();

        if (last <= first + 1)
        {
            continue;
        }

        float worst = 0.0f;
        size_t worstIndex = first;

        for (size_t i = first + 1; i < last; i++)
        {
            const float distanceSq = perpendicularDistanceSq(points[i], points[first], points[last]);

            if (distanceSq > worst)
            {
                worst = distanceSq;
                worstIndex = i;
            }
        }

        if (worst > toleranceSq)
        {
            keep[worstIndex] = 1;
            pending.emplace_back(first, worstIndex);
            pending.emplace_back(worstIndex, last);
        }
    }

    std::vector<Vector2> simplified;
    simplified.reserve(points.size());

    for (size_t i = 0; i < points.size(); i++)
    {
        if (keep[i])
        {
            simplified.push_back(points[i]);
        }
    }

    return simplified;
}

} // anonymous namespace

TrackMap::TrackMap(std::vector<lap_timer::Vector2> path,
                   const data::Channel* xChannel,
                   const data::Channel* yChannel,
                   Vector2 position,
                   Vector2 size,
                   float rotationDegrees)
    : xChannel_(xChannel)
    , yChannel_(yChannel)
    , position_(position)
    , size_(size)
    // Screen y grows downward, so a positive (counter-clockwise) rotation of the points
    // reads as clockwise once drawn. Negate here to keep the config value meaning
    // "rotate the map clockwise".
    , cosR_(std::cos(-static_cast<double>(rotationDegrees) * std::numbers::pi / 180.0))
    , sinR_(std::sin(-static_cast<double>(rotationDegrees) * std::numbers::pi / 180.0))
{
    const float minDim = std::min(size_.x, size_.y);
    lineWidth_ = std::max(2.0f, minDim * 0.015f);
    carRadius_ = std::max(3.0f, minDim * 0.035f);

    origin_ = {position_.x + size_.x / 2, position_.y + size_.y / 2};

    if (path.empty())
    {
        return;
    }

    // Bounding box of the rotated track, so the fit accounts for the rotation.
    auto first = rotate(path.front());
    double minX = first.x, maxX = first.x;
    double minY = first.y, maxY = first.y;

    for (const auto& point : path)
    {
        auto r = rotate(point);
        minX = std::min(minX, r.x);
        maxX = std::max(maxX, r.x);
        minY = std::min(minY, r.y);
        maxY = std::max(maxY, r.y);
    }

    centre_ = {(minX + maxX) / 2, (minY + maxY) / 2};

    // Leave room for the car dot and the track's line width at every edge.
    const double pad = static_cast<double>(carRadius_) + static_cast<double>(lineWidth_);
    const double usableWidth = std::max(1.0, static_cast<double>(size_.x) - 2 * pad);
    const double usableHeight = std::max(1.0, static_cast<double>(size_.y) - 2 * pad);

    // One scale for both axes keeps the track's shape. A degenerate track (single point,
    // or a straight line along one axis) falls back to whichever axis has extent.
    constexpr double kMinSpan = 1e-9;
    constexpr double kNoFit = std::numeric_limits<double>::max();

    const double fitX = (maxX - minX) > kMinSpan ? usableWidth / (maxX - minX) : kNoFit;
    const double fitY = (maxY - minY) > kMinSpan ? usableHeight / (maxY - minY) : kNoFit;

    scale_ = std::min(fitX, fitY);
    if (scale_ == kNoFit)
    {
        scale_ = 1.0;
    }

    std::vector<Vector2> projected;
    projected.reserve(path.size());

    for (const auto& point : path)
    {
        projected.push_back(project(point));
    }

    // The spline is sampled densely in track metres, which heavily oversamples the map
    // once it is scaled into a gauge that may only be a couple of hundred pixels across.
    // Simplifying here ties the vertex count to the size the map is actually drawn at: a
    // thumbnail keeps a few dozen points, a full-page map keeps the detail it needs.
    // Every thick line segment costs six vertices in raylib's batch, so this is the
    // difference between ~11k vertices and a few hundred.
    screenPath_ = simplify(projected, kSimplifyTolerancePx);
}

lap_timer::Vector2 TrackMap::rotate(lap_timer::Vector2 world) const
{
    return {world.x * cosR_ - world.y * sinR_, world.x * sinR_ + world.y * cosR_};
}

Vector2 TrackMap::project(lap_timer::Vector2 world) const
{
    auto r = rotate(world);

    return {origin_.x + static_cast<float>((r.x - centre_.x) * scale_),
            origin_.y - static_cast<float>((r.y - centre_.y) * scale_)};
}

void TrackMap::drawStartFinish() const
{
    if (screenPath_.size() < 2)
    {
        return;
    }

    // A tick across the track at the first path point, which is where the lap timer's
    // distance-from-start is zero.
    const Vector2 a = screenPath_[0];
    const Vector2 b = screenPath_[1];

    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float length = std::sqrt(dx * dx + dy * dy);
    if (length < 1e-3f)
    {
        return;
    }

    const float half = lineWidth_ * 2.0f;
    const Vector2 normal = {-dy / length * half, dx / length * half};

    DrawLineEx({a.x - normal.x, a.y - normal.y}, {a.x + normal.x, a.y + normal.y}, lineWidth_, WHITE);
}

void TrackMap::draw() const
{
    if (screenPath_.size() >= 2)
    {
        // Closed loop: the sampled path doesn't repeat its first point.
        for (size_t i = 0; i < screenPath_.size(); i++)
        {
            DrawLineEx(screenPath_[i], screenPath_[(i + 1) % screenPath_.size()], lineWidth_, GRAY);
        }
    }

    drawStartFinish();

    auto x = xChannel_ ? xChannel_->get() : std::nullopt;
    auto y = yChannel_ ? yChannel_->get() : std::nullopt;

    if (x && y)
    {
        Vector2 car = project({*x, *y});

        DrawCircleV(car, carRadius_, GREEN);
        DrawCircleLines(car.x, car.y, carRadius_, BLACK);
    }
    else
    {
        // No position: the map is still worth drawing, so flag the dead channel with a
        // small red X in the corner rather than covering everything with the usual one.
        const float s = carRadius_;
        const Vector2 corner = {position_.x + s, position_.y + s};

        DrawLineEx({corner.x - s, corner.y - s}, {corner.x + s, corner.y + s}, lineWidth_, RED);
        DrawLineEx({corner.x - s, corner.y + s}, {corner.x + s, corner.y - s}, lineWidth_, RED);
    }
}

} // namespace ui
