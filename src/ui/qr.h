#pragma once

#include <raylib.h>

#include <optional>
#include <string>
#include <vector>

// QR codes, for the status page. Wraps third_party/qrcodegen so nothing else sees its types.
namespace ui::qr
{

// The code's modules, row by row, dark = true. size x size, without the quiet zone.
struct Matrix
{
    int size = 0;
    std::vector<bool> dark;

    bool at(int x, int y) const { return dark[static_cast<size_t>(y * size + x)]; }
};

// Medium error correction, raised as far as the code's size allows: a phone reading it off a
// screen in a car wants all the margin it can get. nullopt if the text is too long for any QR.
std::optional<Matrix> encode(const std::string& text);

// Modules in the quiet zone a reader needs around the code, on each side
inline constexpr int kQuietZone = 4;

// Draws the code, quiet zone included, as large as fits centred in `area`: black on white
// whatever the theme, since that's what readers expect, with whole-pixel modules so it stays
// sharp. Returns the square actually covered.
Rectangle draw(const Matrix& matrix, Rectangle area);

} // namespace ui::qr
