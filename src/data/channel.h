#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <optional>
#include <string>

namespace data
{

// Every time inside the process is on the steady clock (CLOCK_MONOTONIC), never the system
// clock: the system clock steps when NTP corrects it, by minutes at boot on a Pi without an RTC
// battery. See docs/channel_sample_times.md.
using Clock = std::chrono::steady_clock;

// A value together with when it was measured.
struct Sample
{
    double value;

    // The sample time: when the value was measured, as best the provider knows. On the data
    // timeline -- the steady clock live, the CSV's own time in replay -- so it is for comparing
    // samples with each other, never with Clock::now().
    Clock::time_point time;
};

// Provider contract: all values from one measurement (one CAN frame, one gpsd report, one CSV
// row, one network data frame) are set with the identical sample time, and different
// measurements never share one. readConsistent() relies on both halves.
class Channel
{
public:
    explicit Channel(const std::string& name, const std::string& unit, size_t digits)
        : name_(name)
        , unit_(unit)
        , digits_(digits)
    {
    }

    // Delete copy/move as these objects are referenced by raw pointer
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;
    Channel(Channel&&) = delete;
    Channel& operator=(Channel&&) = delete;

    virtual ~Channel() = default;

    // The current value and its sample time, read together. nullopt if never set, cleared or
    // expired.
    virtual std::optional<Sample> sample() const = 0;

    // Just the value, for consumers that don't care when it was measured.
    std::optional<double> get() const
    {
        auto s = sample();
        if (!s)
        {
            return std::nullopt;
        }
        return s->value;
    }

    const std::string& name() const { return name_; }

    const std::string& units() const { return unit_; }

    size_t digits() const { return digits_; }

private:
    const std::string name_;
    const std::string unit_;
    const size_t digits_;
};

// A thread-safe channel whose value expires if it isn't set again within the timeout.
//
// It keeps two times per value. The sample time is when the value was measured, and is what
// sample() reports. The arrival time is when the dash received it, always on the real steady
// clock, and is used only for expiry (arrival + timeout). Live they are the same instant; in
// replay the sample time follows the CSV while expiry still has to follow the real clock.
class TimeoutChannel : public Channel
{
public:
    TimeoutChannel(const std::string& name, const std::string& unit, int timeoutMs, size_t digits)
        : Channel(name, unit, digits)
        , timeoutDuration_(std::chrono::milliseconds(timeoutMs))
    {
    }

    std::optional<Sample> sample() const override
    {
        const auto now = Clock::now();

        std::scoped_lock lock(mutex_);

        if (!sample_ || now > arrivalTime_ + timeoutDuration_)
        {
            return std::nullopt;
        }

        return sample_;
    }

    // Sample time = arrival time = now. For values that aren't one of several fields from a
    // single measurement.
    void set(double value)
    {
        const auto now = Clock::now();
        set(value, now, now);
    }

    // Both times explicit. Every value from one measurement must be given the identical
    // sampleTime, and different measurements must never share one (see the provider contract
    // above). Live, read the clock once per measurement and pass it as both.
    void set(double value, Clock::time_point sampleTime, Clock::time_point arrivalTime)
    {
        std::scoped_lock lock(mutex_);

        sample_ = Sample{value, sampleTime};
        arrivalTime_ = arrivalTime;
    }

    void clear()
    {
        std::scoped_lock lock(mutex_);
        sample_.reset();
    }

private:
    const std::chrono::milliseconds timeoutDuration_;

    mutable std::mutex mutex_;
    std::optional<Sample> sample_;
    Clock::time_point arrivalTime_;
};

// A TimeoutChannel restricted to the values 0.0/1.0, for on/off signals such
// as single-bit CAN fields.
class BinaryChannel : public TimeoutChannel
{
public:
    BinaryChannel(const std::string& name, int timeoutMs)
        : TimeoutChannel(name, "", timeoutMs, 0)
    {
    }
};

// How many times readConsistent() reads the whole set before giving up.
inline constexpr int kReadConsistentAttempts = 3;

// Read several channels as one measurement: all their samples, if every one has the identical
// sample time. Each sample() returns value and time together, and sample times are unique per
// measurement, so equal times can only mean the same update -- a provider updating the set
// mid-read shows up as a mismatch, and the set is re-read straight away (a provider's update
// takes microseconds). The sample time works as the version number of a seqlock.
//
// nullopt if any channel has no value, or the times still differ after kReadConsistentAttempts
// reads. Channels that can never match -- from different CAN messages, or different providers --
// always land in the second case.
template <size_t N> std::optional<std::array<Sample, N>> readConsistent(const std::array<const Channel*, N>& channels)
{
    static_assert(N > 0, "readConsistent needs at least one channel");

    for (int attempt = 0; attempt < kReadConsistentAttempts; ++attempt)
    {
        std::array<Sample, N> samples;
        bool consistent = true;

        for (size_t i = 0; i < N; ++i)
        {
            auto s = channels[i]->sample();
            if (!s)
            {
                return std::nullopt;
            }

            samples[i] = *s;
            consistent = consistent && samples[i].time == samples[0].time;
        }

        if (consistent)
        {
            return samples;
        }
    }

    return std::nullopt;
}

} // namespace data
