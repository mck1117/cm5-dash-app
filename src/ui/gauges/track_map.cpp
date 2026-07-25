#include "track_map.h"
#include "data/channel.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace ui
{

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

    screenPath_.reserve(path.size());
    for (const auto& point : path)
    {
        screenPath_.push_back(project(point));
    }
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
