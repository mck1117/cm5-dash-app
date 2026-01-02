#include "digital_gauge.h"
#include "data/channel.h"

#include <format>

namespace ui
{

    const int labelSize = 30;

void DigitalGauge::draw() const
{
    // Clip any rendering to the gauge bounds
    //BeginScissorMode(mPosition.x, mPosition.y, mSize.x, mSize.y);

    DrawRectangle(mPosition.x, mPosition.y, mSize.x, mSize.y, DARKGRAY);

    int ySpace = mSize.y - labelSize;

    int fontSize = ySpace * 0.9;

    // calculate center point
    Vector2 center =
    {
        mPosition.x + mSize.x / 2,
        mPosition.y + mSize.y / 2,
    };

    // Render label at the bottom
    const auto& name = label_.value_or(mChannel.name());
    int nameWidth = MeasureText(name.c_str(), labelSize);
    DrawText(name.c_str(), center.x - nameWidth / 2, mPosition.y + mSize.y - labelSize, labelSize, WHITE);

    auto val = mChannel.get();

    if (val)
    {
        std::stringstream ss;
        ss << std::fixed << std::setprecision(mChannel.digits()) << val.value();
        std::string str = ss.str();
        
        int textWidth = MeasureText(str.c_str(), fontSize);
       //  DrawText(str.c_str(), center.x - textWidth / 2, center.y - fontSize / 2, fontSize, WHITE);
        DrawText(str.c_str(), center.x - textWidth / 2, mPosition.y + ySpace / 20, fontSize, WHITE);
    }
    else
    {
        // red X of doom
        DrawLineEx(mPosition, { mPosition.x + mSize.x, mPosition.y + mSize.y - labelSize }, 3, RED);
        DrawLineEx({ mPosition.x, mPosition.y + mSize.y - labelSize }, { mPosition.x + mSize.x, mPosition.y }, 3, RED);
    }

    //EndScissorMode();
}
}
