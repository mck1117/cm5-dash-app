#pragma once

#include "can.h"

#include <atomic>
#include <functional>
#include <optional>
#include <thread>

namespace io {

class CanReader {
public:
    using FrameCallback = std::function<void(const CanFrame&)>;

    CanReader();
    ~CanReader();

    CanReader(const CanReader&) = delete;
    CanReader& operator=(const CanReader&) = delete;

    bool open(const char* device, FrameCallback callback);
    void close();

private:
    void processLoop();

    int sock_;
    std::atomic<bool> running_;
    std::thread thread_;
    FrameCallback callback_;
};

inline std::unique_ptr<CanReader> makeCanReader(const std::string& device, CanReader::FrameCallback callback)
{
    auto reader = std::make_unique<CanReader>();

    if (!reader->open(device.c_str(), std::move(callback))) {
        return nullptr;
    }

    return reader;
}

} // namespace io
