#include "layout.h"

#include <algorithm>
#include <numeric>
#include <optional>
#include <string>
#include <utility>

namespace ui::layout
{

namespace
{

// Containers nest, and the config is a hand-edited file that reloads at runtime. Nothing
// legitimate goes anywhere near this deep; the cap just stops a pathological file from
// running the stack out.
constexpr int kMaxDepth = 16;

// "Could not be placed" -- a negative width, which no resolved rect ever has.
constexpr Rectangle kUnplaced = {0.0f, 0.0f, -1.0f, -1.0f};

bool placed(const Rectangle& rect)
{
    return rect.width >= 0.0f;
}

// contains()/at() rather than find(), throughout: gcc's -Wnull-dereference can't see through
// nlohmann's iterator operator->() and rejects the find() form outright. The double lookup is
// irrelevant here -- all of this runs once, at config load.

// Reads a numeric key without throwing on a missing or wrongly-typed value, so a bad config
// degrades to a default instead of taking a hot reload down with it.
float number(const nlohmann::json& j, const char* key, float fallback)
{
    if (!j.contains(key) || !j.at(key).is_number())
    {
        return fallback;
    }

    return j.at(key).get<float>();
}

// Same, for the 1-based integer placement keys. Zero and negatives are treated as absent --
// they're meaningless as a row/col/span, and validate() has already complained about them.
std::optional<size_t> index(const nlohmann::json& j, const char* key)
{
    if (!j.contains(key) || !j.at(key).is_number_integer())
    {
        return std::nullopt;
    }

    long value = j.at(key).get<long>();
    return value >= 1 ? std::make_optional(static_cast<size_t>(value)) : std::nullopt;
}

// The gauge default matters for children (an untyped child is a digital gauge, as it has
// always been). A container that somehow reaches here untyped just falls to the absolute
// branch, which is the more forgiving of the two.
std::string typeOf(const nlohmann::json& j)
{
    if (!j.contains("type") || !j.at("type").is_string())
    {
        return "digital_gauge";
    }

    return j.at("type").get<std::string>();
}

// Track sizes for one grid axis. An integer means that many equal tracks; an array is explicit
// relative weights. Weights are proportional, so [1, 8, 1] and [0.1, 0.8, 0.1] lay out
// identically -- which is why there's no separate fixed-size track syntax.
std::vector<float> trackWeights(const nlohmann::json& container, const char* key)
{
    if (container.contains(key))
    {
        const nlohmann::json& tracks = container.at(key);

        if (tracks.is_number())
        {
            long count = tracks.get<long>();
            if (count > 0)
            {
                return std::vector<float>(static_cast<size_t>(count), 1.0f);
            }
        }
        else if (tracks.is_array() && !tracks.empty())
        {
            std::vector<float> weights;
            weights.reserve(tracks.size());
            for (const auto& entry : tracks)
            {
                weights.push_back(std::max(entry.is_number() ? entry.get<float>() : 0.0f, 0.0f));
            }

            // All-zero weights would divide by zero below. Keep the track count, drop the
            // weighting.
            if (std::any_of(weights.begin(), weights.end(), [](float w) { return w > 0.0f; }))
            {
                return weights;
            }

            return std::vector<float>(weights.size(), 1.0f);
        }
    }

    return {1.0f}; // no rows/cols key: one track spanning the whole axis
}

// Leading edges and lengths of every track on one axis, relative to the start of the content
// box. Gaps live between tracks, so they're baked into the offsets rather than the lengths.
struct Tracks
{
    std::vector<float> offset;
    std::vector<float> length;

    size_t count() const { return length.size(); }
};

Tracks layoutTracks(const std::vector<float>& weights, float extent, float gap)
{
    const size_t count = weights.size();

    // N tracks have N-1 interior gaps. If the gaps alone overflow the container there's
    // nothing left to share out -- clamp, rather than handing back negative lengths.
    const float available = std::max(extent - gap * static_cast<float>(count - 1), 0.0f);
    const float totalWeight = std::accumulate(weights.begin(), weights.end(), 0.0f);

    Tracks tracks;
    tracks.offset.reserve(count);
    tracks.length.reserve(count);

    float cursor = 0.0f;
    for (size_t i = 0; i < count; ++i)
    {
        const float length = totalWeight > 0.0f ? available * weights[i] / totalWeight : 0.0f;

        tracks.offset.push_back(cursor);
        tracks.length.push_back(length);

        cursor += length + gap;
    }

    return tracks;
}

// Distance from the leading edge of `start` to the trailing edge of the last track it spans.
// Reading it off the offsets means interior gaps are included automatically: a gauge spanning
// two columns covers both cells *and* the gap that would have separated them.
float spanLength(const Tracks& tracks, size_t start, size_t span)
{
    const size_t last = start + span - 1;
    return tracks.offset[last] + tracks.length[last] - tracks.offset[start];
}

class Occupancy
{
public:
    Occupancy(size_t rows, size_t cols)
        : rows_(rows)
        , cols_(cols)
        , used_(rows * cols, false)
    {
    }

    size_t rows() const { return rows_; }
    size_t cols() const { return cols_; }

    bool inRange(size_t row, size_t col, size_t rowSpan, size_t colSpan) const
    {
        return row + rowSpan <= rows_ && col + colSpan <= cols_;
    }

    bool fits(size_t row, size_t col, size_t rowSpan, size_t colSpan) const
    {
        if (!inRange(row, col, rowSpan, colSpan))
        {
            return false;
        }

        for (size_t r = row; r < row + rowSpan; ++r)
        {
            for (size_t c = col; c < col + colSpan; ++c)
            {
                if (used_[r * cols_ + c])
                {
                    return false;
                }
            }
        }

        return true;
    }

    // Clamped, and indifferent to whether the cells were free: an explicitly placed child
    // keeps its cell even where it overlaps a neighbour (validate() warns about that rather
    // than silently moving it), and auto-flow has already checked fits() before claiming.
    void claim(size_t row, size_t col, size_t rowSpan, size_t colSpan)
    {
        for (size_t r = row; r < std::min(row + rowSpan, rows_); ++r)
        {
            for (size_t c = col; c < std::min(col + colSpan, cols_); ++c)
            {
                used_[r * cols_ + c] = true;
            }
        }
    }

private:
    size_t rows_;
    size_t cols_;
    std::vector<bool> used_;
};

// First free cell that fits the span, scanning column-major: all the way down a column before
// moving on to the next one.
//
// A set `row` or `col` pins that axis and searches only the other one, so the scan order is
// irrelevant to those: `{"row": 2, "colSpan": 3}` means "the first three free columns of row 2"
// and `{"col": 2, "rowSpan": 2}` means "the first two free rows of column 2", whichever
// direction auto-flow happens to run.
std::optional<std::pair<size_t, size_t>> findFree(const Occupancy& occupancy,
                                                  std::optional<size_t> row,
                                                  std::optional<size_t> col,
                                                  size_t rowSpan,
                                                  size_t colSpan)
{
    const size_t firstRow = row.value_or(0);
    const size_t lastRow = row ? *row : (occupancy.rows() == 0 ? 0 : occupancy.rows() - 1);
    const size_t firstCol = col.value_or(0);
    const size_t lastCol = col ? *col : (occupancy.cols() == 0 ? 0 : occupancy.cols() - 1);

    for (size_t c = firstCol; c < occupancy.cols() && c <= lastCol; ++c)
    {
        for (size_t r = firstRow; r < occupancy.rows() && r <= lastRow; ++r)
        {
            if (occupancy.fits(r, c, rowSpan, colSpan))
            {
                return std::make_pair(r, c);
            }
        }
    }

    return std::nullopt;
}

// `diagnosis` is optional and only filled for validate()'s benefit; the drawing path passes
// nullptr and just gets the rects.
std::vector<Rectangle> resolveGrid(const nlohmann::json& container,
                                   Rectangle bounds,
                                   const nlohmann::json& children,
                                   Diagnosis* diagnosis = nullptr)
{
    const float padding = std::max(number(container, "padding", 0.0f), 0.0f);
    const float gap = std::max(number(container, "gap", 0.0f), 0.0f);

    const Rectangle content = {bounds.x + padding,
                               bounds.y + padding,
                               std::max(bounds.width - 2.0f * padding, 0.0f),
                               std::max(bounds.height - 2.0f * padding, 0.0f)};

    const Tracks rows = layoutTracks(trackWeights(container, "rows"), content.height, gap);
    const Tracks cols = layoutTracks(trackWeights(container, "cols"), content.width, gap);

    Occupancy occupancy(rows.count(), cols.count());

    struct Placement
    {
        std::optional<size_t> row;
        std::optional<size_t> col;
        size_t rowSpan = 1;
        size_t colSpan = 1;
        bool resolved = false;
    };

    std::vector<Placement> placements(children.size());

    for (size_t i = 0; i < children.size(); ++i)
    {
        if (!children[i].is_object())
        {
            continue;
        }

        // Config is 1-based; everything below this line is 0-based.
        auto& placement = placements[i];
        if (auto row = index(children[i], "row"))
        {
            placement.row = *row - 1;
        }
        if (auto col = index(children[i], "col"))
        {
            placement.col = *col - 1;
        }
        placement.rowSpan = index(children[i], "rowSpan").value_or(1);
        placement.colSpan = index(children[i], "colSpan").value_or(1);
    }

    // Pass 1: children naming both a row and a column claim those cells outright, before
    // auto-flow gets to look for free ones. Otherwise an auto-placed child earlier in the
    // document could take a cell that a later child had explicitly asked for.
    for (size_t i = 0; i < placements.size(); ++i)
    {
        auto& placement = placements[i];
        if (!placement.row || !placement.col)
        {
            continue;
        }

        if (!occupancy.inRange(*placement.row, *placement.col, placement.rowSpan, placement.colSpan))
        {
            continue; // left unresolved, and reported as unplaced below
        }

        if (diagnosis && !occupancy.fits(*placement.row, *placement.col, placement.rowSpan, placement.colSpan))
        {
            diagnosis->overlapping.push_back(i);
        }

        occupancy.claim(*placement.row, *placement.col, placement.rowSpan, placement.colSpan);
        placement.resolved = true;
    }

    // Pass 2: everything else flows into the first cell that still fits, in document order,
    // filling down each column before starting the next.
    for (size_t i = 0; i < placements.size(); ++i)
    {
        auto& placement = placements[i];
        if (placement.resolved || (placement.row && placement.col) || !children[i].is_object())
        {
            continue;
        }

        if (auto cell = findFree(occupancy, placement.row, placement.col, placement.rowSpan, placement.colSpan))
        {
            placement.row = cell->first;
            placement.col = cell->second;
            occupancy.claim(*placement.row, *placement.col, placement.rowSpan, placement.colSpan);
            placement.resolved = true;
        }
    }

    std::vector<Rectangle> rects(children.size(), kUnplaced);

    for (size_t i = 0; i < placements.size(); ++i)
    {
        const auto& placement = placements[i];
        if (!placement.resolved)
        {
            if (diagnosis && children[i].is_object())
            {
                diagnosis->unplaced.push_back(i);
            }
            continue;
        }

        // Both passes only resolve a placement they've checked is in range, so the spans are
        // safe to index with directly.
        rects[i] = {content.x + cols.offset[*placement.col],
                    content.y + rows.offset[*placement.row],
                    spanLength(cols, *placement.col, placement.colSpan),
                    spanLength(rows, *placement.row, placement.rowSpan)};
    }

    return rects;
}

std::vector<Rectangle> resolveAbsolute(Rectangle bounds, const nlohmann::json& children)
{
    std::vector<Rectangle> rects;
    rects.reserve(children.size());

    for (const auto& child : children)
    {
        if (!child.is_object())
        {
            rects.push_back(kUnplaced);
            continue;
        }

        const float width = number(child, "width", 0.0f) * bounds.width;
        const float height = number(child, "height", 0.0f) * bounds.height;

        const float centerX = bounds.x + number(child, "center_x", 0.5f) * bounds.width;

        // center_y is measured from the *bottom* of the container -- the opposite of grid
        // rows, where row 1 is the top. Kept as-is because every existing config was authored
        // against it; see the note in CLAUDE.md.
        const float centerY = bounds.y + bounds.height - number(child, "center_y", 0.5f) * bounds.height;

        rects.push_back({centerX - width / 2.0f, centerY - height / 2.0f, width, height});
    }

    return rects;
}

void walk(const nlohmann::json& container, Rectangle bounds, int depth, std::vector<Item>& out)
{
    if (depth > kMaxDepth || !container.is_object())
    {
        return;
    }

    if (!container.contains("children") || !container.at("children").is_array())
    {
        return;
    }

    const nlohmann::json& children = container.at("children");
    const std::vector<Rectangle> rects = typeOf(container) == "grid" ? resolveGrid(container, bounds, children)
                                                                    : resolveAbsolute(bounds, children);

    // Document order, regardless of the order placement resolved in.
    for (size_t i = 0; i < children.size(); ++i)
    {
        if (!placed(rects[i]) || !children[i].is_object())
        {
            continue;
        }

        if (isContainer(typeOf(children[i])))
        {
            walk(children[i], rects[i], depth + 1, out);
        }
        else
        {
            out.push_back({rects[i], &children[i]});
        }
    }
}

} // namespace

bool isContainer(std::string_view type)
{
    return type == "grid" || type == "absolute";
}

Diagnosis diagnoseGrid(const nlohmann::json& container)
{
    Diagnosis diagnosis;

    if (!container.is_object() || typeOf(container) != "grid" || !container.contains("children") ||
        !container.at("children").is_array())
    {
        return diagnosis;
    }

    // Placement is independent of the bounds -- only the rects that come out of it aren't --
    // so any non-degenerate box gives the same answer.
    resolveGrid(container, Rectangle{0.0f, 0.0f, 1.0f, 1.0f}, container.at("children"), &diagnosis);

    return diagnosis;
}

std::vector<Item> resolve(const nlohmann::json& container, Rectangle bounds)
{
    std::vector<Item> items;
    walk(container, bounds, 0, items);
    return items;
}

} // namespace ui::layout
