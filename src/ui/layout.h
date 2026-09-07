#pragma once

#include <nlohmann/json.hpp>

#include <raylib.h>

#include <string_view>
#include <vector>

namespace ui::layout
{

// One laid-out leaf: a gauge node from the config, and the screen-space rect it ended up with.
// `node` points into the json passed to resolve(), which must outlive the returned vector.
struct Item
{
    Rectangle rect;
    const nlohmann::json* node;
};

// True if `type` names a container (one that positions children) rather than a gauge.
bool isContainer(std::string_view type);

// Placement problems in a single grid container, as indices into its "children" array. Both
// are silent at runtime -- an unplaced child simply doesn't draw -- so app::validate() reports
// them into the on-screen config banner instead. Exposed from here so the diagnosis runs the
// real placement algorithm rather than a second copy of it that could drift.
struct Diagnosis
{
    std::vector<size_t> unplaced;    // out of range, or no free cell left to flow into
    std::vector<size_t> overlapping; // explicitly placed onto cells another child already took
};

// Runs grid placement for its diagnostics only. Returns an empty diagnosis for a container
// that isn't a grid.
Diagnosis diagnoseGrid(const nlohmann::json& container);

// Walks a container node, recursing into nested containers, and returns every gauge leaf with
// the rect it should be drawn in, in document order.
//
// Total: malformed nodes are skipped rather than thrown on. app::validate() has already run
// over the same config and reported anything wrong with it into the on-screen banner, so
// there's nothing useful to do here but lay out whatever does make sense.
std::vector<Item> resolve(const nlohmann::json& container, Rectangle bounds);

// Item::node points into `container`, so binding a temporary here would hand back dangling
// pointers. Deleted rather than documented: it's an easy mistake to make and a confusing one
// to debug, and the caller only has to name the root to fix it.
std::vector<Item> resolve(nlohmann::json&& container, Rectangle bounds) = delete;

} // namespace ui::layout
