#include "tape_gauge.h"
#include "data/channel.h"
#include "ui/text.h"

#include <algorithm>

namespace ui
{

void TapeGauge::drawZone(float from, float to, Color color, Rectangle tape) const
{
    if (max_ <= min_ || to <= from)
    {
        return;
    }

    float x0 = tape.x + (std::clamp(from, min_, max_) - min_) / (max_ - min_) * tape.width;
    float x1 = tape.x + (std::clamp(to, min_, max_) - min_) / (max_ - min_) * tape.width;

    DrawRectangle(x0, tape.y, x1 - x0, tape.height, color);
}

void TapeGauge::draw() const
{
    DrawRectangle(position_.x, position_.y, size_.x, size_.y, DARKGRAY);

    // Layout, top to bottom: label, a downward pointer, then the colored tape.
    const float tapeHeight = size_.y * 0.28f;
    const float pointerHeight = size_.y * 0.22f;
    const float labelHeight = size_.y - tapeHeight - pointerHeight;

    const Rectangle tape = {
        position_.x,
        position_.y + labelHeight + pointerHeight,
        size_.x,
        tapeHeight,
    };

    // Label, centered above the tape.
    const auto& name = label_.value_or(channel_.name());
    float labelFont = labelHeight * 0.9f;
    float nameWidth = ui::text::measure(name.c_str(), labelFont);
    ui::text::draw(name.c_str(),
                   {position_.x + (size_.x - nameWidth) / 2, position_.y + (labelHeight - labelFont) / 2},
                   labelFont,
                   WHITE);

    // Colored zones. The green normal band fills whatever the warning/critical
    // thresholds leave in the middle; every threshold is optional.
    float greenLo = lowWarning_.value_or(lowCritical_.value_or(min_));
    float greenHi = highWarning_.value_or(highCritical_.value_or(max_));

    if (lowCritical_)
    {
        drawZone(min_, *lowCritical_, RED, tape);
    }
    if (lowWarning_)
    {
        drawZone(lowCritical_.value_or(min_), *lowWarning_, YELLOW, tape);
    }

    drawZone(greenLo, greenHi, GREEN, tape);

    if (highWarning_)
    {
        drawZone(*highWarning_, highCritical_.value_or(max_), YELLOW, tape);
    }
    if (highCritical_)
    {
        drawZone(*highCritical_, max_, RED, tape);
    }

    // Outline the tape so the zones read as a single strip.
    DrawRectangleLinesEx(tape, 2, BLACK);

    auto val = channel_.get();
    if (val)
    {
        float frac = std::clamp<float>((static_cast<float>(val.value()) - min_) / (max_ - min_), 0.0f, 1.0f);
        float px = tape.x + frac * tape.width;

        // Downward-pointing triangle whose tip touches the top of the tape.
        float halfW = pointerHeight * 0.6f;
        float tipY = tape.y;
        float topY = tape.y - pointerHeight;

        // Vertices are ordered so raylib renders the fill regardless of culling.
        DrawTriangle({px, tipY}, {px + halfW, topY}, {px - halfW, topY}, WHITE);
        DrawTriangleLines({px, tipY}, {px + halfW, topY}, {px - halfW, topY}, BLACK);
    }
    else
    {
        // red X of doom
        DrawLineEx({tape.x, tape.y}, {tape.x + tape.width, tape.y + tape.height}, 3, RED);
        DrawLineEx({tape.x, tape.y + tape.height}, {tape.x + tape.width, tape.y}, 3, RED);
    }
}

} // namespace ui
