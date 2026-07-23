#pragma once

#include "ui/drawable.h"

#include <nlohmann/json.hpp>
#include <raylib.h>

namespace annunciator
{
class Annunciator;
}

namespace ui
{

// Grid of warning lights fed by an annunciator::Annunciator. Cells are filled
// most-severe-first, row by row. If there are more active annunciations than
// cells, the last cell becomes a "+N MORE" indicator.
class AnnunciatorPanel : public Drawable
{
public:
    AnnunciatorPanel(const annunciator::Annunciator& source, const nlohmann::json& j, Vector2 position, Vector2 size);

    void draw() const override;

private:
    void drawCell(int index, const char* text, Color background, Color foreground) const;

    const annunciator::Annunciator& source_;

    const Vector2 position_;
    const Vector2 size_;

    int rows_;
    int columns_;
    bool blinkCritical_;
    int blinkMs_;

    // Draw an outlined placeholder for cells with nothing to show, so the panel
    // keeps its shape on screen.
    bool showEmpty_;
};

} // namespace ui
