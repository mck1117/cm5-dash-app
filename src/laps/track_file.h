#pragma once

#include "coordinate_converter.h"
#include "track.h"

#include <filesystem>
#include <optional>
#include <vector>

namespace lap_timer
{

// Track points read from a CSV holding one "lat,lon" pair per line, converted to
// local metres. The converter is anchored on the first point in the file, so everything
// that loads the same file shares one coordinate frame -- which is what lets the track
// map draw lap.positionX/lap.positionY from the LapTimer in the right place.
struct TrackFile
{
    CoordinateConverter converter;
    std::vector<Vector2> points;
};

// Returns nullopt (and logs) if the file can't be opened or holds no usable points.
std::optional<TrackFile> loadTrackFile(const std::filesystem::path& path);

} // namespace lap_timer
