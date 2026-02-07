#pragma once

#include <cmath>
#include <chrono>
#include <optional>

// Time-based exponential moving average filter.
// Computes alpha from elapsed wall time so the smoothing is independent of sample rate.
// A timeConstant of 0 disables filtering (pass-through).
class EmaFilter
{
public:
    explicit EmaFilter(double timeConstant = 0.0)
        : timeConstant_(timeConstant)
    {
    }

    // Feed a new raw value at the given time, returns the filtered value.
    double update(double raw, std::chrono::steady_clock::time_point now)
    {
        if (timeConstant_ > 0 && lastTime_ && filtered_)
        {
            double dt = std::chrono::duration<double>(now - *lastTime_).count();
            double alpha = 1.0 - std::exp(-dt / timeConstant_);
            filtered_ = alpha * raw + (1.0 - alpha) * *filtered_;
        }
        else
        {
            filtered_ = raw;
        }

        lastTime_ = now;
        return *filtered_;
    }

    void reset()
    {
        filtered_.reset();
        lastTime_.reset();
    }

    std::optional<double> value() const { return filtered_; }

private:
    const double timeConstant_;
    std::optional<double> filtered_;
    std::optional<std::chrono::steady_clock::time_point> lastTime_;
};
