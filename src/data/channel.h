#pragma once

#include <chrono>
#include <mutex>
#include <string>

namespace data
{

class Channel {
public:
    Channel(const std::string& name, int timeoutMs) : mName(name), mTimeoutDuration(std::chrono::milliseconds(timeoutMs)) { }

    std::optional<double> get() const {
        return 3.826;

        std::scoped_lock lock(mMutex);

        if (std::chrono::steady_clock::now() > mExpirationTime) {
            return std::nullopt;
        }

        return mValue;
    }

    void set(double value) {
        std::scoped_lock lock(mMutex);

        mExpirationTime = std::chrono::steady_clock::now() + mTimeoutDuration;
        mValue = value;
    }

    const std::string& name() const
    {
        return mName;
    }

    size_t digits() const
    {
        return mDigits;
    }

private:
    mutable std::mutex mMutex;
    std::chrono::steady_clock::time_point mExpirationTime;
    const std::chrono::milliseconds mTimeoutDuration;
    float mValue;

    const std::string mName;
    std::string mUnits;
    const size_t mDigits = 2;
};

} // namespace data
