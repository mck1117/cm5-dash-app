#pragma once

#include <chrono>
#include <memory>
#include <string>
#include <vector>

namespace annunciator
{

// Severity of an annunciation. Ordered least to most severe - the numeric
// ordering is relied on when sorting the active list.
enum class Level
{
    Info = 0,
    Warn = 1,
    Critical = 2,
};

// Parses "info" / "warn" / "critical". Unknown strings fall back to Warn.
Level parseLevel(const std::string& s);

// Lowercase name of a level, the inverse of parseLevel().
const char* levelName(Level level);

struct Annunciation
{
    // Text shown on the panel, e.g. "OIL P LOW"
    std::string text;

    Level level = Level::Warn;

    // Tie-breaker within a level. Lower sorts first (closer to the top of the
    // panel), so 0 is the most prominent.
    int priority = 0;
};

// A source of annunciations. Providers are polled once per frame and append
// whatever is currently active; they are free to keep state between polls (for
// debounce, hold, latching, ...) which is why poll() is non-const.
struct Provider
{
    virtual ~Provider() = default;

    virtual void poll(std::vector<Annunciation>& out, std::chrono::steady_clock::time_point now) = 0;
};

// Composite of Providers. Owns them, polls them all and keeps the merged,
// ordered list of what is currently active.
//
// Ordering is most severe first, then by ascending priority, then
// alphabetically so the panel never jitters between frames.
class Annunciator
{
public:
    Annunciator() = default;

    Annunciator(const Annunciator&) = delete;
    Annunciator& operator=(const Annunciator&) = delete;
    Annunciator(Annunciator&&) = delete;
    Annunciator& operator=(Annunciator&&) = delete;

    void add(std::unique_ptr<Provider> provider);

    void update() { update(std::chrono::steady_clock::now()); }

    // Overload taking an explicit time so tests can drive timing deterministically.
    void update(std::chrono::steady_clock::time_point now);

    const std::vector<Annunciation>& active() const { return active_; }

private:
    std::vector<std::unique_ptr<Provider>> providers_;
    std::vector<Annunciation> active_;
};

} // namespace annunciator
