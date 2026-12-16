#pragma once

#include <atomic>
#include <chrono>

namespace data
{

// Every time inside the process is on the steady clock (CLOCK_MONOTONIC), never the system
// clock: the system clock steps when NTP corrects it, by minutes at boot on a Pi without an RTC
// battery. See docs/channel_sample_times.md.
using Clock = std::chrono::steady_clock;

namespace detail
{
inline std::atomic<bool> replayClockActive{false};
inline std::atomic<Clock::rep> replayClockNow{0};
} // namespace detail

// "Now" for channel timing: when a value set without explicit times arrives, and when a
// channel's value expires. The steady clock, except while a ReplayClock exists, when it's
// whatever that was last set to.
inline Clock::time_point now()
{
    if (detail::replayClockActive.load(std::memory_order_acquire))
    {
        return Clock::time_point(Clock::duration(detail::replayClockNow.load(std::memory_order_relaxed)));
    }
    return Clock::now();
}

// Replaces data::now() with a clock the owner advances by hand, for as long as it exists.
//
// rayreplay reprocesses a log as if it had run on the car, as fast as it can. Run on the real
// clock, a channel that stops being updated would expire after 500 ms of *wall* time -- many
// seconds of log time, and a different row on every run. On a replay clock set to each row's
// time it expires exactly when it would have in the car, and the output is the same however
// fast the replay runs. Tests use it to step time without sleeping.
//
// At most one at a time, and only where nothing else in the process needs real time from
// data::now(): raydash never creates one.
class ReplayClock
{
public:
    explicit ReplayClock(Clock::time_point start)
    {
        set(start);
        detail::replayClockActive.store(true, std::memory_order_release);
    }

    ~ReplayClock() { detail::replayClockActive.store(false, std::memory_order_release); }

    ReplayClock(const ReplayClock&) = delete;
    ReplayClock& operator=(const ReplayClock&) = delete;
    ReplayClock(ReplayClock&&) = delete;
    ReplayClock& operator=(ReplayClock&&) = delete;

    void set(Clock::time_point t)
    {
        detail::replayClockNow.store(t.time_since_epoch().count(), std::memory_order_relaxed);
    }

    void advance(Clock::duration d) { set(now() + d); }
};

} // namespace data
