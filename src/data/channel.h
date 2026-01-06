#pragma once

#include <chrono>
#include <mutex>
#include <string>

namespace data
{

class Channel final {
public:
    Channel(const std::string& name, const std::string& unit, int timeoutMs, size_t digits)
        : name_(name)
        , unit_(unit)
        , timeoutDuration_(std::chrono::milliseconds(timeoutMs))
        , digits_(digits) { }

    // Delete copy/move as these objects are referenced by raw pointer
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;
    Channel(Channel&&) = delete;
    Channel& operator=(Channel&&) = delete;

    std::optional<double> get() const {
        std::scoped_lock lock(mutex_);

        if (std::chrono::steady_clock::now() > expirationTime_) {
            return std::nullopt;
        }

        return value_;
    }

    void set(double value) {
        std::scoped_lock lock(mutex_);

        expirationTime_ = std::chrono::steady_clock::now() + timeoutDuration_;
        value_ = value;
    }

    const std::string& name() const
    {
        return name_;
    }

    size_t digits() const
    {
        return digits_;
    }

private:
    const std::string name_;
    const std::string unit_;
    const std::chrono::milliseconds timeoutDuration_;
    const size_t digits_;

    mutable std::mutex mutex_;
    std::chrono::steady_clock::time_point expirationTime_;
    double value_;
};

} // namespace data
