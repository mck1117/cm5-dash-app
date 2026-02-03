#pragma once

#include "track.h"

namespace lap_timer
{
class CoordinateConverter
{
public:
    static constexpr double EarthCircumferenceMetersPerDegree = 40075017.0 / 360;

    CoordinateConverter(double referenceLat, double referenceLon)
        : localMetersPerLongitude_(EarthCircumferenceMetersPerDegree * std::cos(referenceLat * std::numbers::pi / 180))
        , offsetLat_(referenceLat)
        , offsetLon_(referenceLon)
    {
    }

    Vector2 convert(double lat, double lon) const
    {
        auto lonDelta = lon - offsetLon_;
        auto x = localMetersPerLongitude_ * lonDelta;

        auto latDelta = lat - offsetLat_;
        auto y = EarthCircumferenceMetersPerDegree * latDelta;

        return {x, y};
    }

private:
    const double localMetersPerLongitude_;
    const double offsetLat_;
    const double offsetLon_;
};

} // namespace lap_timer
