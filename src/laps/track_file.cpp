#include "track_file.h"

#include <fstream>
#include <iostream>
#include <sstream>

namespace lap_timer
{

std::optional<TrackFile> loadTrackFile(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file.is_open())
    {
        std::cerr << "Couldn't open track file: " << path << std::endl;
        return std::nullopt;
    }

    std::vector<std::pair<double, double>> latLonPoints;
    std::string line;
    while (std::getline(file, line))
    {
        if (line.empty())
        {
            continue;
        }

        std::istringstream iss(line);
        double latVal, lonVal;
        char comma;

        if (iss >> latVal >> comma >> lonVal)
        {
            latLonPoints.emplace_back(latVal, lonVal);
        }
    }

    if (latLonPoints.empty())
    {
        std::cerr << "No track points found in: " << path << std::endl;
        return std::nullopt;
    }

    // Use first point as reference for coordinate conversion
    CoordinateConverter converter(latLonPoints[0].first, latLonPoints[0].second);

    std::vector<Vector2> points;
    points.reserve(latLonPoints.size());

    for (const auto& [latVal, lonVal] : latLonPoints)
    {
        points.push_back(converter.convert(latVal, lonVal));
    }

    return TrackFile{converter, std::move(points)};
}

} // namespace lap_timer
