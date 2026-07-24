#pragma once

#include "ui/drawable.h"

#include <raylib.h>

#include <optional>
#include <string>

namespace data
{
class Channel;
}

namespace ui
{

// A horizontal "tape" gauge in the style of a Garmin G1000 small-mode instrument.
// A colored strip shows warning/critical zones and a pointer marks the current
// value. There is no numeric readout -- only the label above the tape.
//
// The tape is split into up to five zones, all optional:
//   [min ............ lowCritical) low critical (red)
//   [lowCritical .... lowWarning ) low warning  (yellow)
//   [lowWarning ..... highWarning) normal       (green)
//   [highWarning .... highCritical) high warning (yellow)
//   [highCritical ... max]         high critical (red)
//
// Any threshold may be omitted; the green "normal" band simply fills whatever the
// defined thresholds leave in the middle. With no thresholds the whole tape is green.
class TapeGauge : public Drawable
{
public:
    TapeGauge(const data::Channel& channel,
              std::optional<std::string> label,
              Vector2 position,
              Vector2 size,
              float min,
              float max,
              std::optional<float> lowCritical,
              std::optional<float> lowWarning,
              std::optional<float> highWarning,
              std::optional<float> highCritical)
        : channel_(channel)
        , label_(label)
        , position_(position)
        , size_(size)
        , min_(min)
        , max_(max)
        , lowCritical_(lowCritical)
        , lowWarning_(lowWarning)
        , highWarning_(highWarning)
        , highCritical_(highCritical)
    {
    }

    void draw() const override;

private:
    // Fills the section of the tape covering the value range [from, to] with color.
    void drawZone(float from, float to, Color color, Rectangle tape) const;

    const data::Channel& channel_;

    const std::optional<std::string> label_;

    const Vector2 position_;
    const Vector2 size_;

    const float min_;
    const float max_;

    const std::optional<float> lowCritical_;
    const std::optional<float> lowWarning_;
    const std::optional<float> highWarning_;
    const std::optional<float> highCritical_;
};

} // namespace ui
