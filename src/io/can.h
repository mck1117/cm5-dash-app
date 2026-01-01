#pragma once

#include <cstdint>

struct CanFrame {
    uint32_t id;
    uint8_t dlc;
    uint8_t data[8];
};
