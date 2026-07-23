#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace data
{
class Channel;
}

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
    Annunciation() = default;

    // Convenience constructor for the common case (used pervasively by tests);
    // a plain aggregate would force every call site to also list acknowledged/
    // onAcknowledge to satisfy -Wmissing-field-initializers.
    Annunciation(std::string annunciationText, Level annunciationLevel = Level::Warn, int annunciationPriority = 0)
        : text(std::move(annunciationText))
        , level(annunciationLevel)
        , priority(annunciationPriority)
    {
    }

    // Text shown on the panel, e.g. "OIL P LOW"
    std::string text;

    Level level = Level::Warn;

    // Tie-breaker within a level. Lower sorts first (closer to the top of the
    // panel), so 0 is the most prominent.
    int priority = 0;

    // True once this occurrence has been acknowledged via the ack channel.
    // Still shown while the underlying condition remains active, but no
    // longer eligible for another ACK press.
    bool acknowledged = false;

    // Bound by the owning provider to the specific entry behind this
    // annunciation; invoked by Annunciator::ack(). Left null for
    // annunciations that cannot be acknowledged.
    std::function<void()> onAcknowledge;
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

    // Channel polled for rising edges; each press acknowledges the top
    // shown, not-yet-acknowledged annunciation. Optional; leave unset (the
    // default, nullptr) to disable.
    void setAckChannel(const data::Channel* channel) { ackChannel_ = channel; }

    void update() { update(std::chrono::steady_clock::now()); }

    // Overload taking an explicit time so tests can drive timing deterministically.
    void update(std::chrono::steady_clock::time_point now);

    // Acknowledges the top shown, not-yet-acknowledged annunciation, if any.
    // Called automatically on a rising edge of the ack channel; exposed
    // directly so tests don't need to wire one up.
    void ack();

    const std::vector<Annunciation>& active() const { return active_; }

private:
    std::vector<std::unique_ptr<Provider>> providers_;
    std::vector<Annunciation> active_;

    const data::Channel* ackChannel_ = nullptr;
    bool ackChannelWasActive_ = false;
};

} // namespace annunciator
