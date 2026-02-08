#pragma once

#include <cstdint>

struct CanFrame
{
    uint32_t id;
    uint8_t dlc;

    union
    {
        uint8_t data[8];
        uint64_t data64;
    };
};
