# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

`raydash` is a C++20 dashboard application for Raspberry Pi CM5 that displays automotive telemetry data. It reads data from CAN bus interfaces and system sensors (lm-sensors), displays them using raylib graphics, and logs all channels to timestamped CSV files.

## Build Commands

### Initial Configuration (Raspberry Pi)
```bash
cd build
bash ../configure_rpi.sh
```

This configures CMake with `-DPLATFORM=DRM -DCMAKE_BUILD_TYPE=Debug`.

### Build
```bash
cd build
make
```

The executable is `build/src/raydash`.

### Run
```bash
cd build/src
./raydash ../../config.json
```

Or from the build directory:
```bash
./src/raydash ../config.json
```

## Architecture

### Data Flow: Provider → Channel → Display/Logger

1. **ChannelProvider** - Sources of telemetry data that create and manage Channel objects
   - `CanChannelProvider`: Spawns background thread reading CAN bus, decodes messages, updates TimeoutChannel objects
   - `LmSensorsProvider`: Reads system sensors via libsensors
   - `BuiltinChannels`: Provides system uptime and time channels (updated each frame)

2. **ChannelManager** - Composite pattern that aggregates multiple providers and looks up channels by name

3. **Channel** - Interface for reading telemetry values
   - `Channel::get()` returns `std::optional<double>` (nullopt if no data/timeout)
   - `TimeoutChannel`: Thread-safe channel that expires if not updated within timeout duration

4. **UI (Pager/Page/Gauges)** - Display system
   - `Pager` manages multiple pages, each page contains multiple gauge drawables
   - `DigitalGauge`: Displays numeric value with label and units
   - `Bargraph`: Horizontal bar graph with min/max range
   - Gauges hold raw pointers to Channels (safe because ChannelManager lifetime exceeds gauge lifetime)

5. **Logger** - Background thread that samples all channels at 10Hz and writes to CSV with date-based filename

### Configuration (config.json)

The application is entirely configured via JSON:
- **providers**: Array of CAN interfaces and lm-sensors specifications
  - CAN messages specify ID, bit positions, data types (unsigned/signed/float), scaling factors, offsets
  - Channels can have custom `timeoutMs` (defaults to 500ms)
- **pages**: UI layout with gauge positions (normalized 0-1 coordinates), sizes, channel references

The config file is hot-reloadable - changes are detected and applied without restarting.

### Critical Implementation Details

- **Thread Safety**: CAN provider runs in background thread; TimeoutChannel uses mutex for thread-safe read/write
- **No RTTI**: Project compiles with `-fno-rtti`, avoid dynamic_cast
- **Address Sanitizer Enabled**: Built with `-fsanitize=address,undefined` for debug builds
- **Display Rotation**: `ROTATE_DISPLAY` define in main.cpp rotates 720x1280 logical space to fit 720x1280 physical portrait screen
- **Strict Compiler Flags**: `-Werror -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor`

### Key Ownership Patterns

- ChannelManager owns ChannelProviders (unique_ptr)
- ChannelProviders own Channels (unique_ptr)
- UI gauges hold raw pointers to Channels (non-owning, safe due to lifetime guarantees)
- Channels are non-copyable and non-movable to maintain pointer stability

## Dependencies

- **raylib**: Graphics library (git submodule)
- **nlohmann/json**: JSON parsing (git submodule)
- **libsensors-cpp**: C++ wrapper for lm-sensors (git submodule)

## File Structure

```
src/
├── main.cpp                  - Entry point, config loading, main loop
├── data/
│   ├── channel.h            - Channel interface and TimeoutChannel
│   ├── channel_manager.h    - ChannelProvider composite pattern
│   └── builtin_channels.*   - System time/uptime channels
├── io/
│   ├── can_channel_provider.* - CAN bus reading and message decoding
│   ├── can.h                 - CAN frame structures
│   └── lm_sensors_provider.* - System sensor reading
├── log/
│   └── logger.*             - CSV data logging
└── ui/
    ├── pager.*              - Page management
    ├── page.*               - Single page of gauges
    ├── drawable.h           - Base interface for renderable objects
    └── gauges/
        ├── digital_gauge.*  - Numeric display
        ├── bargraph.*       - Bar graph display
        └── formatter.h      - Number formatting (decimal vs time)
```

## Adding New Features

**New Gauge Type**: Inherit from `Drawable`, add factory logic to `Page` constructor to parse JSON and instantiate.

**New Channel Source**: Inherit from `ChannelProviderBase`, add factory logic in `reload()` function in main.cpp.

**New Channel Property**: Add to Channel constructor and config JSON parsing; gauges access via Channel interface.
