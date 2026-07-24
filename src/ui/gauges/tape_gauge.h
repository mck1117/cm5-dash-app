#pragma once

#include "ui/drawable.h"
#include "ui/gauges/formatter.h"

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
// value. By default only the label sits above the tape, centered. With showValue
// enabled the label is left-justified and the formatted value is right-justified on
// the same line above the tape.
//
// The tape can show up to five colored zones, all optional:
//   [min ............ low_critical)   low critical  (red)
//   [low_critical ... low_warning )   low warning   (yellow)
//   [low_warning .... high_warning)   normal        (green)
//   [high_warning ... high_critical)  high warning  (yellow)
//   [high_critical .. max]            high critical (red)
//
// The warning and critical thresholds on each side are independent, so a side can
// show a warning band, a critical band, both, or nothing:
//   - low_warning only           -> yellow from the edge up to the green band
//   - low_critical only          -> red from the edge up to the green band
//   - low_warning + low_critical -> red at the extreme, yellow between it and green
//   - neither                    -> green runs to the edge
//
// The green band spans from normal_min (else the innermost low threshold, else min)
// to normal_max (else the innermost high threshold, else max). Setting normal_min or
// normal_max moves the green band away from the edge without drawing a warning/
// critical zone -- so a side with no thresholds and an explicit normal bound leaves
// bare, unpainted tape beyond the green band.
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
              std::optional<float> highCritical,
              std::optional<float> normalMin,
              std::optional<float> normalMax,
              bool showValue,
              Formatter formatter)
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
        , normalMin_(normalMin)
        , normalMax_(normalMax)
        , showValue_(showValue)
        , formatter_(formatter)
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

    // Explicit green-band edges. When set they override the edge derived from the
    // warning/critical thresholds, letting the green band start away from min/max.
    const std::optional<float> normalMin_;
    const std::optional<float> normalMax_;

    // When true, draw the label left-justified and the formatted value right-justified
    // above the tape; otherwise just the centered label.
    const bool showValue_;
    const Formatter formatter_;
};

} // namespace ui
