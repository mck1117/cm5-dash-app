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

The executables are `build/src/raydash` and `build/src/rayreplay`.

### Tests

Tests use Google Test framework. The test executable is built alongside the main application.

Build and run tests:
```bash
cd build
make
./test/raydash_test
```

Tests link against `libraydash` (the shared library extracted from src/) and have access to all implementation code. Test files are in `test/` directory.

### Run
```bash
cd build/src
./raydash ../../config.json
```

Or from the build directory:
```bash
./src/raydash ../config.json
```

### Headless Replay
```bash
./src/rayreplay ../config.json
```

`rayreplay` replays a CSV file through the processing pipeline (e.g. lap timing) and writes the results to a log file, all without opening a window. It requires a `providers.csv` entry in the config. It uses the `log.rate` from config to determine output sample rate, but runs as fast as possible (no real-time pacing). The CSV provider's `step()` method advances one row at a time and the logger's stepped mode writes on demand, making the entire replay deterministic.

## Architecture

### Data Flow: Provider → Channel → Display/Logger

1. **ChannelProvider** - Sources of telemetry data that create and manage Channel objects
   - `CanChannelProvider`: Spawns background thread reading CAN bus, decodes messages, updates TimeoutChannel objects
   - `LmSensorsProvider`: Reads system sensors via libsensors
   - `BuiltinChannels`: Provides system uptime and time channels (updated each frame)
   - `CsvChannelProvider`: Plays back recorded CSV data for testing/development (supports variable rate, skip, field filtering)
   - `LapTimer`: Calculates lap timing from GPS position using spline-based track model

2. **ChannelManager** - Composite pattern that aggregates multiple providers and looks up channels by name

3. **Channel** - Interface for reading telemetry values
   - `Channel::get()` returns `std::optional<double>` (nullopt if no data/timeout)
   - `TimeoutChannel`: Thread-safe channel that expires if not updated within timeout duration

4. **UI (Pager/Page/Gauges)** - Display system
   - `Pager` manages multiple pages, each page contains multiple gauge drawables
   - `DigitalGauge`: Displays numeric value with label and units
   - `Bargraph`: Horizontal bar graph with min/max range
   - `TapeGauge`: Horizontal tape with optional warning/critical colour bands and a pointer
   - `ShiftLights`: Row of rectangular blocks that fill left to right as a channel (normally
     RPM) climbs from `min` to `max`; the whole strip flashes at and above `flash` (default
     `max`). Block colours default to green/yellow/red thirds and can be named individually
     via `colors`, which also sets the block count. Unlit blocks are drawn as dim outlines.
   - `ChannelTable`: Debug view of every channel in a grid, filling the whole page
   - `TrackMap`: Plan view of the track with the car's position from
     `lap.positionX`/`lap.positionY`. Rotatable (`rotation`, degrees clockwise) for tracks
     whose canonical orientation isn't north up; scaled uniformly to fit the gauge rect.
     Track geometry comes from `LapTimer::trackPoints()` — the track file is loaded once,
     by the lap timer, and the `Pager`/`Page`/`SecondaryViewport` constructors pass the
     `LapTimer*` down to the gauge factory the same way they pass the `Annunciator*`.
     The spline is sampled densely in track metres, then simplified (Douglas-Peucker,
     sub-pixel tolerance) once in the constructor, after projection to screen space. That
     ties the vertex count to the size the gauge is actually drawn at — a thumbnail keeps
     ~70 points where the raw sampling has ~1900 — which matters because every thick line
     segment costs six vertices in raylib's batch.
   - Gauges hold raw pointers to Channels (safe because ChannelManager lifetime exceeds gauge lifetime)
   - `Pager` always appends one extra page after the configured ones: a full-page `ChannelTable`
     debug view. It is not configurable, so page indices in `pages` are unaffected, but the page
     count (and therefore selector clamping and next/prev wrap) includes it.

5. **Logger** - Writes all channels to CSV with date-based filename. Supports two modes:
   - **Threaded**: Background thread samples at configurable rate (default 10Hz), used by `raydash`
   - **Stepped**: No thread, caller drives via `step()`, used by `rayreplay` and unit tests

### Configuration (config.json)

The application is entirely configured via JSON:
- **providers**: Object containing data source configurations
  - `can`: Array of CAN interfaces with message definitions (ID, bit positions, data types, scaling)
  - `lm-sensors`: Array of system sensor mappings (chip, feature, name)
  - `csv`: CSV playback config (`file`, `skip`, `rate`, `skipFields`)
  - Channels can have custom `timeoutMs` (defaults to 500ms) and `digits` for display precision
- **lap_timer**: Track definition with GPS channel names and track coordinates (top-level, not under providers)
- **pages**: UI layout with gauge positions (normalized 0-1 coordinates), sizes, channel references
  - Gauge types: `digital_gauge` (default), `bargraph`, `tape_gauge`, `annunciator`, `track_map`,
    `shift_lights`
  - `track_map` takes no `channel`: it draws the track geometry the `lap_timer` section already
    loaded, plus optional `x_channel`/`y_channel` (default `lap.positionX`/`lap.positionY`)
    and `rotation`. Sampling resolution isn't configurable: the path is simplified in screen
    space to suit the size the gauge is actually drawn at.
  - Formatters support `type` ("decimal" or "time") and `digits`
- **log**: Logger configuration (`dir`, `rate` in Hz)

The config file is hot-reloadable - changes are detected and applied without restarting.

### Lap Timing System

The lap timing system uses GPS position to calculate track position and lap times:

1. **Track Model**: Uses Catmull-Rom splines with centripetal parameterization for smooth interpolation between track points. Track is defined as an array of [lat, lon] coordinates in config.
2. **Position Finding**: Converts GPS to local coordinates, then finds closest point on spline to determine track fraction, distance from start, and cross-track error.
3. **Predictive Timing**: Records elapsed time at fixed distance intervals during each lap. Compares current lap profile against best lap to predict finish time and show delta.

Channels provided by LapTimer:
- `lap.fraction`, `lap.distance`, `lap.crossTrack` - Track position
- `lap.number`, `lap.current`, `lap.last`, `lap.best` - Lap counts and times
- `lap.predicted`, `lap.delta` - Predictive timing vs best lap

### CSV Playback

`CsvChannelProvider` enables testing and development without live CAN data:
- Plays back any CSV file with a time column (auto-detects delimiter and time format)
- Supports playback rate control and skipping to a specific time
- Can filter out specific fields via `skipFields` configuration
- Each CSV column becomes a channel with the header name

### Critical Implementation Details

- **Thread Safety**: CAN provider runs in background thread; TimeoutChannel uses mutex for thread-safe read/write
- **No RTTI**: Project compiles with `-fno-rtti`, avoid dynamic_cast
- **Address Sanitizer Enabled**: Built with `-fsanitize=address,undefined` for debug builds
- **Display Rotation**: At startup, native resolution is detected via `GetScreenWidth()`/`GetScreenHeight()` after `InitWindow(0, 0, ...)`. If the screen is taller than wide, a 90° Camera2D rotation is applied so the logical space is always landscape (width × height).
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
├── main.cpp                  - Entry point, config loading, main loop (raydash)
├── replay.cpp                - Headless CSV replay entry point (rayreplay)
├── data/
│   ├── channel.h            - Channel interface and TimeoutChannel
│   ├── channel_manager.h    - ChannelProvider composite pattern
│   └── builtin_channels.*   - System time/uptime channels
├── io/
│   ├── can_channel_provider.* - CAN bus reading and message decoding
│   ├── can.h                 - CAN frame structures
│   ├── csv_channel_provider.* - CSV playback for testing
│   └── lm_sensors_provider.* - System sensor reading
├── laps/
│   ├── lap_timer.*          - Lap timing with predictive delta calculation
│   ├── track.*              - Spline-based track model (Catmull-Rom)
│   ├── track_file.*         - Loads a lat/lon track CSV into local-metre points
│   └── coordinate_converter.h - GPS to local coordinate conversion
├── log/
│   └── logger.*             - CSV data logging
└── ui/
    ├── pager.*              - Page management
    ├── page.*               - Single page of gauges
    ├── drawable.h           - Base interface for renderable objects
    ├── colors.*             - Raylib colour lookup by name, for colours set in config
    └── gauges/
        ├── digital_gauge.*  - Numeric display
        ├── bargraph.*       - Bar graph display
        ├── track_map.*      - Track plan view with car position
        ├── shift_lights.*   - Sequential RPM shift light strip
        └── formatter.h      - Number formatting (decimal vs time)
```

## Code Formatting

The project uses clang-format for consistent code style. The `.clang-format` file in the repo root defines the rules (Allman braces, 4-space indent, 120 column limit).

- **CI**: The `format-check` job in `.github/workflows/ci.yml` runs `clang-format --dry-run --Werror` on all `src/` and `test/` files. PRs with formatting violations will fail.
- **VSCode**: Format-on-save is enabled in `.vscode/settings.json` using the C/C++ extension's built-in clang-format support. It reads the `.clang-format` file automatically.
- **Manual**: Run `find src/ test/ -name '*.cpp' -o -name '*.h' | xargs clang-format -i` to format all files.

All new code in `src/` and `test/` must pass the format check.

## Adding New Features

**New Gauge Type**: Inherit from `Drawable`, add factory logic to `Page` constructor to parse JSON and instantiate.

**New Channel Source**: Inherit from `ChannelProviderBase`, add factory logic in `reload()` function in main.cpp.

**New Channel Property**: Add to Channel constructor and config JSON parsing; gauges access via Channel interface.
