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
    // No background: only the label, pointer, tape zones and outline are drawn, so
    // whatever is behind the gauge shows through the gaps.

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

    const auto& name = label_.value_or(channel_.name());
    float labelFont = labelHeight * 0.9f;
    float labelY = position_.y + (labelHeight - labelFont) / 2;

    if (showValue_)
    {
        // Label left-justified, value right-justified, on the line above the tape.
        ui::text::draw(name.c_str(), {position_.x, labelY}, labelFont, WHITE);

        if (auto str = formatter_(channel_))
        {
            float valueWidth = ui::text::measure(str->c_str(), labelFont);
            ui::text::draw(str->c_str(), {position_.x + size_.x - valueWidth, labelY}, labelFont, WHITE);
        }
    }
    else
    {
        // Label centered above the tape.
        float nameWidth = ui::text::measure(name.c_str(), labelFont);
        ui::text::draw(name.c_str(), {position_.x + (size_.x - nameWidth) / 2, labelY}, labelFont, WHITE);
    }

    // Colored zones. Each warning/critical threshold is independent, so either side
    // can show a warning band, a critical band, both, or nothing. The green normal
    // band spans from normalMin (or the innermost low threshold, or min) to normalMax
    // (or the innermost high threshold, or max); an explicit normalMin/normalMax lets
    // the green band start away from the edge, leaving bare tape beyond it.
    float greenLo = normalMin_.value_or(lowWarning_.value_or(lowCritical_.value_or(min_)));
    float greenHi = normalMax_.value_or(highWarning_.value_or(highCritical_.value_or(max_)));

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

    // White "U" outline: down the left and right ends and along the bottom, open at
    // the top where the pointer sits. The verticals are 1.5x the tape height, sticking
    // up 0.5x above the scale.
    const float outline = 2.0f;
    const float sideTop = tape.y - tape.height * 0.5f;
    const Vector2 bottomLeft = {tape.x, tape.y + tape.height};
    const Vector2 bottomRight = {tape.x + tape.width, tape.y + tape.height};
    DrawLineEx({tape.x, sideTop}, bottomLeft, outline, WHITE);
    DrawLineEx({tape.x + tape.width, sideTop}, bottomRight, outline, WHITE);
    DrawLineEx(bottomLeft, bottomRight, outline, WHITE);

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
        // red X of doom, across the whole gauge
        DrawLineEx(position_, {position_.x + size_.x, position_.y + size_.y}, 5, RED);
        DrawLineEx({position_.x, position_.y + size_.y}, {position_.x + size_.x, position_.y}, 5, RED);
    }
}

} // namespace ui
