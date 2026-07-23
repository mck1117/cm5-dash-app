#pragma once

#include <chrono>
#include <mutex>
#include <string>

namespace data
{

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

    virtual std::optional<double> get() const = 0;
    virtual ~Channel() = default;

    const std::string& name() const { return name_; }

    const std::string& units() const { return unit_; }

    size_t digits() const { return digits_; }

private:
    const std::string name_;
    const std::string unit_;
    const size_t digits_;
};

class TimeoutChannel : public Channel
{
public:
    TimeoutChannel(const std::string& name, const std::string& unit, int timeoutMs, size_t digits)
        : Channel(name, unit, digits)
        , timeoutDuration_(std::chrono::milliseconds(timeoutMs))
    {
    }

    std::optional<double> get() const override
    {
        std::scoped_lock lock(mutex_);

        if (std::chrono::steady_clock::now() > expirationTime_)
        {
            return std::nullopt;
        }

        return value_;
    }

    void set(double value)
    {
        std::scoped_lock lock(mutex_);

        expirationTime_ = std::chrono::steady_clock::now() + timeoutDuration_;
        value_ = value;
    }

    void clear()
    {
        std::scoped_lock lock(mutex_);
        expirationTime_ = {};
    }

private:
    const std::chrono::milliseconds timeoutDuration_;

    mutable std::mutex mutex_;
    std::chrono::steady_clock::time_point expirationTime_;
    double value_;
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

} // namespace data
