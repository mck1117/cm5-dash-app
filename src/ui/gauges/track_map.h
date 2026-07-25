#pragma once

#include "laps/track.h"
#include "ui/drawable.h"

#include <raylib.h>

#include <vector>

namespace data
{
class Channel;
}

namespace ui
{

// Plan view of the track with the car's current position on it.
//
// The path is a polyline in track-local metres (+x east, +y north) as produced by
// lap_timer::sampleSplinePath(); the car position comes from two channels carrying the
// same coordinate frame (lap.positionX / lap.positionY by default). The whole path is
// rotated, then scaled uniformly to fit the gauge rectangle, so the map keeps its shape
// whatever the aspect ratio of the space it's given.
class TrackMap : public Drawable
{
public:
    // rotationDegrees turns the map clockwise on screen; 0 is north up. Tracks whose
    // canonical orientation isn't north up just need the right value here.
    TrackMap(std::vector<lap_timer::Vector2> path,
             const data::Channel* xChannel,
             const data::Channel* yChannel,
             Vector2 position,
             Vector2 size,
             float rotationDegrees);

    void draw() const override;

    // Maps a point in track-local metres to a pixel inside the gauge rectangle.
    Vector2 project(lap_timer::Vector2 world) const;

    // Metres-to-pixels of the fitted map. Zero-length tracks fit at scale 1.
    double scale() const { return scale_; }

    // The path as projected at construction, in drawing order.
    const std::vector<Vector2>& screenPath() const { return screenPath_; }

private:
    // Rotate a track-local point into the map's display frame (still metres).
    lap_timer::Vector2 rotate(lap_timer::Vector2 world) const;

    void drawStartFinish() const;

    const data::Channel* const xChannel_;
    const data::Channel* const yChannel_;

    const Vector2 position_;
    const Vector2 size_;

    // Rotation, applied to every point before fitting.
    const double cosR_;
    const double sinR_;

    // Fit: screen = origin + scale * (rotated - centre), with y flipped so north is up.
    double scale_ = 1.0;
    lap_timer::Vector2 centre_{0, 0};
    Vector2 origin_{0, 0};

    float lineWidth_ = 2.0f;
    float carRadius_ = 4.0f;

    std::vector<Vector2> screenPath_;
};

} // namespace ui
