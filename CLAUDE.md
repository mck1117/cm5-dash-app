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

That's for building on a Pi (the `-dash-dev` image). To build for the Pi from an x86 machine, see
`deploy.sh` below.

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
./src/raydash volvo                  # from build/: a config name, see Resources below
./src/raydash ../my_config.json      # or a config file
```

### Resources

Fonts, tracks and configs live in `assets/{fonts,tracks,configs}/` and are found **by name**,
not by path (`src/resources/resources.h`): `resources::find(kind, name)` returns the first
`<root>/<kind>/<name>` of these roots:

1. `$RAYDASH_OVERRIDE_DIR`, when set (`/data/raydash` on the car, from `/etc/default/raydash`):
   local additions and replacements, which shadow the packaged files without rebuilding
2. `<exe dir>/../share/raydash`: what the package installs, `/usr/share/raydash`
3. the source tree's `assets/`, so a dev build works without installing

So config `font` is `"B612-Regular"` (fonts/B612-Regular.ttf), `trackPath` is
`"ridge_new/ridge.csv"`, and `raydash volvo` runs configs/volvo.json, the same installed or from
`build/`. A value that is absolute or starts with `./` or `../` is a path instead, used as is; on
the command line an existing file also wins over a name. New resources go in `assets/` and are
packaged with the binary. A track that doesn't resolve is a `validate()` warning.

### Installing on the Car: the raydash .deb

The dash ships as a Debian package (`cmake/packaging.cmake`, CPack): `/usr/bin/raydash`, the
resources under `/usr/share/raydash`, the web interface (see Web Interface below) with
`raydash-web.service`, `dash.service` (both enabled on install, restarted on upgrade),
a tmpfiles entry creating `/data/raydash` and, if it doesn't exist, `/home/pi/dash_config.json`
(a copy of `assets/configs/default.json`, a stub that shows the status page), and the conffile
`/etc/default/raydash`, which picks the config (`RAYDASH_CONFIG=/home/pi/dash_config.json`) and the
override directory. The same package goes into an
image during its build (the maintainer scripts don't start anything in a chroot) or onto a
running Pi. The version is `0.<commit count>+g<hash>`, from git when `cpack` runs. The binary
is stripped and there's no debug package: to symbolise a crash from a packaged build, rebuild the
same commit with the same toolchain (CI's packages are GCC in `debian:trixie`; `deploy.sh`'s are
clang) and use its unstripped binary.

```bash
./deploy.sh pi@<host>       # cross-compile here, package, scp, dpkg -i on the Pi
./deploy.sh --package-only  # just build build-aarch64/raydash_*.deb
./install.sh                # on a -dash-dev Pi: the same package, built natively in build-release/
```

`deploy.sh` cross-compiles with clang + lld (`cmake/aarch64-rpi.cmake`) against the
`stage3-dash-dev` rootfs of a `cm5-dash-os` build, next to this repo by default or wherever
`RPI_SYSROOT` points, so the binary links against exactly the image's libraries. The package's
`Depends` is a hand-kept list matching the binary's `DT_NEEDED`; a new library needs adding
there, as well as to the OS image. Packaging installs without building every target
(`CMAKE_SKIP_INSTALL_ALL_DEPENDENCY`), so build `raydash` first; the scripts do. libsensors-cpp
is built here as a static library from its sources, rather than through its own CMakeLists.

On the car's read-only root, a `dpkg -i` on the running Pi lasts until reboot unless dev mode is
on (`dash-dev`, in `cm5-dash-os`).

That's all this repo installs. **Everything the dash relies on from the hardware platform comes
from the OS image**, built by the separate `cm5-dash-os` repo (pi-gen; see its `PLATFORM.md`):
gpsd and the receiver configuration (`configure_gps.sh`, now there), chrony, the CAN interfaces
(`can0`, and `slcan0` via `slcan.service`), and the boot config. The contract the dash assumes:
gpsd on `localhost:2947` with fixes including time, `can0`/`slcan0` up, the system clock synced,
the DSI display via DRM, and the `pi` user. Platform changes are made there, and can be tried on
a running Pi with `sudo ./apply-on-pi.sh <stage>/<step>` from a clone of that repo.

### Web Interface

`web/` is the dash's web page, served on port 80 by `raydash-web.service` (`http://10.42.0.1` on
the dash's Wi-Fi access point, or `http://<hostname>.local`): a React + TypeScript page built by
Vite, and a Node server in TypeScript using only Node's built-ins, bundled by esbuild into one
`server.js`. Nothing is installed from npm on the Pi: the package installs `server.js`
(`/usr/lib/raydash/web/`) and the built page (`/usr/share/raydash/web/`), and depends on Debian's
`nodejs` (20, trixie's; `build.mjs` targets it). The MVP: status (the same as the dash's status
page, plus `dash.service`'s state), config download, upload and reset to default (`/api/config`), the uploaded tracks in
`/data/raydash/tracks` (`/api/tracks`: list, download, upload, delete; uploading one the config
uses touches the config, since that's what makes raydash reload), and log downloads and deletes. A log downloads as a `.zip`
(`?zip`), compressed as it's sent (`web/server/src/zip.ts`: one entry, a data descriptor since
the sizes aren't known up front, Zip64 past 4 GB; deflate level 1, which the Pi does at ~70 MB/s,
so the network rather than the CPU stays the limit), or raw, which resumes (Range) on flaky Wi-Fi.
`build.mjs` leaves a `.gz` of each of the page's text files, sent when the browser takes gzip.
The service runs at `Nice=10`, below the dash. The log being recorded (written to in the last 10 s, by the server's clock) can't be
deleted: the logger would keep writing into the unlinked file. DELETE (a log, a track, or the config to reset it) and PUT (a track, or the config)
are the only requests that change anything, and they're CSRF-safe because the server never answers CORS preflights.

- `web/shared/api.ts` is the contract between page and server.
- The server finds the config and its `log.dir` the way raydash does (`web/server/src/dashConfig.ts`
  mirrors `resources::findConfig()`), from the same `/etc/default/raydash`, which both services read.
- CMake: `web/CMakeLists.txt` adds a `raydash-web` target running `npm ci` and `npm run build`
  into the build directory. It isn't in ALL, so a C++ build never needs npm. `RAYDASH_WEB` is
  `AUTO` (built when npm is found), `ON` (required: `deploy.sh`, `install.sh` and CI's package
  job set it) or `OFF`. Like `raydash`, build it before packaging.
- Development, in `web/`: `npm test` (the server's tests, `node:test`), `npm run typecheck`,
  `npm run dev:server` (the server on this machine; set `RAYDASH_WEB_PORT=8080`,
  `RAYDASH_SHARE_DIR`, `RAYDASH_CONFIG`, and `RAYDASH_WEB_LOG_DIR` to point it at real logs),
  `npm run dev` (the page with hot reload, `/api` proxied to `localhost:8080`, or to a dash with
  `RAYDASH_WEB_API=http://<dash>`).

### Headless Replay
```bash
./src/rayreplay ../config.json
```

`rayreplay` replays a CSV file through the processing pipeline (e.g. lap timing) and writes the results to a log file, all without opening a window. It requires a `providers.csv` entry in the config. It uses the `log.rate` from config to determine output sample rate, but runs as fast as possible (no real-time pacing). The CSV provider's `step()` method advances one row at a time and the logger's stepped mode writes on demand, and a `data::ReplayClock` set to each row's time makes channel timeouts happen in log time rather than wall time -- so the replay behaves as if it had run on the car, and the same log gives byte-identical output however fast it runs.

## Architecture

### Data Flow: Provider → Channel → Display/Logger

1. **ChannelProvider** - Sources of telemetry data that create and manage Channel objects
   - `CanChannelProvider`: Spawns background thread reading CAN bus, decodes messages, updates TimeoutChannel objects.
     Every channel decoded from one frame gets the same sample time: the kernel's receive timestamp
     (`SO_TIMESTAMPNS`) converted to the steady clock, or the time `recvmsg()` returned without one
   - `LmSensorsProvider`: Reads system sensors via libsensors
   - `BuiltinChannels`: Provides system uptime and time channels (updated each frame)
   - `CsvChannelProvider`: Plays back recorded CSV data for testing/development (supports variable rate, skip, field filtering)
   - `LapTimer`: Calculates lap timing from GPS position using spline-based track model
   - `RolloverAccumulator`: Unwraps a wrapping counter channel from any other provider into a
     monotonically increasing total channel (see Rollover Accumulators below)
   - `net::NetworkChannelProvider`: Receives channels broadcast by another raydash instance over
     the local network (see Network Channels below)

2. **ChannelManager** - Composite pattern that aggregates multiple providers and looks up channels by name

3. **Channel** - Interface for reading telemetry values
   - `Channel::sample()` returns `std::optional<Sample>` -- the value and its **sample time**
     (when it was measured), read together; nullopt if no data/timeout. It's the only virtual.
   - `Channel::get()` is built on it and returns just the value, for consumers that don't care
     when it was measured (gauges, annunciators, the logger)
   - `TimeoutChannel`: Thread-safe channel that expires if not updated within timeout duration.
     Keeps a separate **arrival time** used only for expiry, which can differ from the sample
     time (kernel CAN timestamps; raydash CSV playback). `set(value)` stamps both as
     `data::now()`; `set(value, sampleTime, arrivalTime)` sets them explicitly.
   - **Provider contract:** every value from one measurement (CAN frame, gpsd report, CSV row)
     gets the identical sample time, and different measurements never share one.
     `data::readConsistent()` relies on that to read several channels as one measurement
     without tearing.
   - All times are `data::Clock` (`steady_clock`), never the system clock, which steps at boot.
     Channel timing (arrival stamps, expiry) reads `data::now()` (`data/clock.h`): the steady
     clock, except while a `data::ReplayClock` exists. `rayreplay` runs one on the log's
     timeline; raydash never does. `docs/channel_sample_times.md` is the design.

4. **UI (Pager/Page/Gauges)** - Display system
   - `Pager` manages multiple pages, each page contains multiple gauge drawables
   - `DigitalGauge`: Displays numeric value with label and units
   - `Bargraph`: Horizontal bar graph with min/max range
   - `TapeGauge`: Horizontal tape with optional warning/critical colour bands and a pointer
   - `ShiftLights`: Row of rectangular blocks that fill left to right as a channel (normally
     RPM) climbs from `min` to `max`; the whole strip flashes at and above `flash` (default
     `max`). Block colours default to green/yellow/red thirds and can be named individually
     via `colors`, which also sets the block count. Unlit blocks are drawn as dim outlines.
   - `HistoryGraph`: Scrolling strip chart of one or more channels over a fixed time window,
     iRacing pedal-trace style — newest data at the right edge. Takes a `channels` array
     instead of a single `channel`, each entry with its own `channel`/`min`/`max`/`color`
     (plus optional `label`), so traces in unrelated units overlay on one plot with no
     shared y-axis. `seconds` sets the window width. History is kept as one column per
     horizontal pixel rather than one entry per frame, which bounds both memory and the
     vertex count whatever the frame rate does; frames faster than the column rate
     overwrite the open column, slower ones fill every column the gap spanned. Sampling
     happens inside `draw()` (the buffer is `mutable`), so a page that isn't on screen
     isn't accumulating — coming back after longer than the window clears the history
     rather than bridging the gap with a straight line.
   - `ChannelTable`: Debug view of every channel in a grid, filling the whole page
   - `TrackMap`: Plan view of the track with the car's position from
     `lap.positionX`/`lap.positionY`. Rotatable (`rotation`, degrees clockwise) for tracks
     whose canonical orientation isn't north up; scaled uniformly to fit the gauge rect.
     Track geometry comes from `LapTimer::trackPoints()` — the track file is loaded once,
     by the lap timer, and the `Pager`/`Page`/`SecondaryViewport` constructors pass the
     `vector<LapTimer*>` down to the gauge factory the same way they pass the `Annunciator*`.
     With more than one timer configured, `prefix` picks which one's geometry is drawn
     (`lap_timer::findTimer()`); no prefix takes the first.
     The spline is sampled densely in track metres, then simplified (Douglas-Peucker,
     sub-pixel tolerance) once in the constructor, after projection to screen space. That
     ties the vertex count to the size the gauge is actually drawn at — a thumbnail keeps
     ~70 points where the raw sampling has ~1900 — which matters because every thick line
     segment costs six vertices in raylib's batch.
   - Gauges hold raw pointers to Channels (safe because ChannelManager lifetime exceeds gauge lifetime)
   - `StatusPanel`: How to reach the box and how full its log disk is -- the Wi-Fi access point's
     SSID and password, hostname (and `<hostname>.local`), every IPv4 address (no IPv6: nobody
     types one in), free space on the filesystem `log.dir` is on, and the log's write rate with how
     long until that disk is full. The rate is the `Logger`'s estimate (mean row size so far × the
     configured `log.rate`), so `buildDashState()` builds the logger before the pager. The rest is
     read from the OS, not channels (`sysinfo::capture()`), once a second while drawn. The access point comes from
     `/data/wifi-ap.conf` (`ssid=`/`psk=` lines), written at boot by `cm5-dash-os`'s `dash-wifi-ap`.
     Down the right-hand side, QR codes (`statusQrCodes()`, drawn by `ui/qr.h` over the vendored
     `third_party/qrcodegen`): one to join the access point (`WIFI:T:WPA;S:...;P:...;;`), and,
     when the package has the web interface (`RAYDASH_WEB_INTERFACE`, defined from
     `RAYDASH_WEB_ENABLED`), one to open its page, at wlan0's address (the network the first code
     joins) or else the first address. The page's address is also a text line.
   - `Pager` always appends two extra pages after the configured ones: a full-page `StatusPanel`,
     then a full-page `ChannelTable` debug view. They are not configurable, so page indices in
     `pages` are unaffected, but the page count (and therefore selector clamping and next/prev
     wrap) includes them.

5. **net::ChannelPublisher** - The transmit half of the above: broadcasts every channel of a
   `ChannelProvider` as UDP datagrams. Not a provider itself; like `Logger` it consumes one.

6. **Logger** - Writes all channels to CSV with date-based filename. Supports two modes:
   - **Threaded**: Background thread samples at configurable rate (default 10Hz), used by `raydash`
   - **Stepped**: No thread, caller drives via `step()`, used by `rayreplay` and unit tests

7. **Annunciator** - Warning-light system, independent of the channel pipeline
   - `annunciator::Provider`: plug-in source polled once per frame, appends whatever is currently active
   - `ChannelAnnunciatorProvider`: config-driven threshold conditions on channels
   - `annunciator::Annunciator`: owns the providers, merges and orders the active list
   - `ui::AnnunciatorPanel`: gauge (`"type": "annunciator"`) that renders the list as a grid of lights

### Configuration (config.json)

The application is entirely configured via JSON:
- **providers**: Object containing data source configurations
  - `can`: Array of CAN interfaces with message definitions (ID, bit positions, data types, scaling)
  - `lm-sensors`: Array of system sensor mappings (chip, feature, name)
  - `csv`: CSV playback config (`file`, `skip`, `rate`, `skipFields`, `sampleGroups`)
  - `net`: Channels received from another raydash instance's `broadcast` section
  - Channels can have custom `timeoutMs` (defaults to 500ms) and `digits` for display precision
- **lap_timer**: Track definition with GPS channel names (plus optional `timeChannel`) and track
  coordinates (top-level, not under providers). Either one object, or an array of them to run several timers at once — one per
  position source (gpsd vs CAN, say), each with its own `prefix` (default `lap`) naming its
  channels, so the log carries both and they can be compared afterwards. Prefixes must be unique.
- **pages**: UI layout — either a `gauges` array (hand-placed) or a `layout` tree (see below)
  - Gauge types: `digital_gauge` (default), `bargraph`, `tape_gauge`, `annunciator`, `track_map`,
    `shift_lights`, `history_graph`
  - `track_map` takes no `channel`: it draws the track geometry the `lap_timer` section already
    loaded, plus optional `prefix` (which timer, when several are configured),
    `x_channel`/`y_channel` (default `<prefix>.positionX`/`<prefix>.positionY`) and `rotation`.
    Sampling resolution isn't configurable: the path is simplified in screen space to suit the
    size the gauge is actually drawn at.
  - `history_graph` takes no `channel` either: `seconds` is the window width and `channels`
    is the list of traces, each `{ "channel", "min", "max", "color" }` with an optional
    `label` for the legend. `line_width` and `show_labels` are optional.
  - Formatters support `type` ("decimal" or "time") and `digits`
- **broadcast**: Publishes every channel to the local network for another raydash instance to
  receive (see Network Channels below). Top-level, not under providers -- it consumes channels
  rather than producing them.
- **accumulators**: Unwraps a rolling counter channel into a monotonically increasing total (see
  Rollover Accumulators below). Either one object, or an array of them.
- **annunciator**: Warning conditions (top-level). `channels` is an array of threshold entries.
- **log**: Logger configuration (`dir`, `rate` in Hz)

The config file is hot-reloadable - changes are detected and applied without restarting.

### Page Layout

A page is a tree of **nodes**, each with a `type`. Containers position children; gauges fill the
rect their container gives them. The key rule: **placement properties are interpreted by the
parent, not the node** — so a subtree neither knows nor cares what laid out its parent, which is
what makes containers nest freely.

Two container types:
- `absolute` — children carry `center_x`, `center_y`, `width`, `height` as fractions of the
  container. This is the original hand-placed model.
- `grid` — `rows`/`cols` (an integer for equal tracks, or an array of relative weights), `gap`
  and `padding` **in pixels**, and children carrying 1-based `row`/`col` with optional
  `rowSpan`/`colSpan`. A child with no `row`/`col` auto-flows into the next free cell,
  **column-major** — down each column before starting the next. Setting `row` alone pins the row
  and flows across its free columns; setting `col` alone pins the column and flows down its free
  rows. Explicitly placed children claim their cells before auto-flow runs, so document order
  doesn't affect them.

**Watch the y-axis convention**: grid `row` 1 is the **top**, but absolute `center_y` is measured
from the **bottom** (`center_y: 0` is the bottom edge). The two disagree deliberately — every
existing config was authored against the bottom-up `center_y`, so it can't change.

Weights are proportional, so there are no fixed-pixel *tracks*: `[1, 8, 1]` and `[0.1, 0.8, 0.1]`
lay out identically. Only `gap`/`padding` are pixels.

A page's legacy `gauges` array is exactly an `absolute` container's children, and `Page` rewrites
it into one rather than keeping a second code path. `layout` wins if both are present. `overlay`
takes the same keys — `SecondaryViewport` builds a `Page` from its own config object.

```json
"layout": {
  "type": "grid", "rows": [1, 8, 1], "cols": 1, "gap": 8, "padding": 12,
  "children": [
    { "type": "shift_lights", "channel": "RPM" },
    { "type": "grid", "rows": 2, "cols": 3, "gap": 4, "children": [
        { "row": 1, "col": 1, "channel": "OilPress" },
        { "row": 1, "col": 2, "colSpan": 2, "type": "tape_gauge", "channel": "CoolantTemp" },
        { "row": 2, "colSpan": 3, "type": "track_map" } ] },
    { "type": "annunciator" }
  ]
}
```

Layout is resolved **once, at config load** (`ui::layout::resolve()`), not per frame: gauges
receive a fixed top-left and size in their constructors, exactly as before. `resolve()` is a pure
function of (json, bounds) and never throws — malformed nodes are skipped, and `app::validate()`
reports them into the on-screen config banner. `layout::Item::node` points into the json passed
in, so the root has to outlive the returned vector; the rvalue overload of `resolve()` is deleted
to make that a compile error rather than a dangling read.

### Lap Timing System

`docs/lap_timer.md` is the full explanation (localization maths, line-crossing rules, prediction
formulas, known edge cases). In brief, the lap timing system uses GPS position to calculate track
position and lap times:

1. **Track Model**: Uses Catmull-Rom splines with centripetal parameterization for smooth interpolation between track points. The track is a CSV of `lat,lon` points (`trackPath`), in driving order; the first point is the start/finish line and the loop is always closed.
2. **Position Finding**: Converts GPS to local coordinates, then finds closest point on spline to determine track fraction, distance from start, and cross-track error. The segment search starts from the car's last segment; more than 20 m from the centreline counts as off track.
3. **Predictive Timing**: Records elapsed time, cross-track and speed at fixed distance intervals during each lap. Compares current lap profile against best lap to predict finish time and show delta.
4. **Fixes, not frames**: lat/lon (and an optional `timeChannel`, e.g. GPS time) are read with
   `data::readConsistent()`, and a fix is processed only if its sample time is newer than the last
   one, so crossings and profile samples interpolate between fixes rather than frames. The time
   base is the `timeChannel` when set, else the fix's sample time. Position channels that never
   read as one fix (different CAN messages, CAN vs gpsd) give no position: `app::validate()` warns,
   and the timer's `problem()` puts it in the on-screen banner at runtime. Replaying a fixed-rate
   log needs CSV `sampleGroups` for each GPS source, or every row looks like a new fix.

Channels provided by LapTimer (`lap` here is the timer's `prefix`; every channel it publishes is
named from it, so two timers never collide):
- `lap.positionX`, `lap.positionY` - Car position in track-local metres (valid even off track)
- `lap.trackFraction`, `lap.distanceFromStart`, `lap.crossTrack` - Track position
- `lap.number`, `lap.currentTime`, `lap.lastTime`, `lap.bestTime` - Lap counts and times
- `lap.trackSpeed` - Speed along the centreline
- `lap.predictedTime`, `lap.deltaFromBest`, `lap.crossTrackDelta`, `lap.dDeltaDt` - Predictive timing vs best lap

Each timer is an independent `ChannelProvider` with its own lap state, so several can run at once
against the same track from different position sources. `makeLapTimers()` builds them all from the
`lap_timer` section (object or array); `main.cpp`/`replay.cpp` drive every one per frame or row.

### Rollover Accumulators

Some CAN signals are rolling counters: they count up over a fixed range (e.g. litres of fuel
injected since the counter last wrapped) and then reset back to their minimum rather than
continuing to grow, because the field is too narrow to hold a whole trip's worth of value.
Summing raw deltas from such a channel misreads every wrap as a huge negative (or positive) jump.

`RolloverAccumulator` fixes this generically, independent of where the source channel comes from
(CAN, CSV, another accumulator, ...): each `update()` diffs the source's current value against its
previous sample, and treats a decrease as exactly one wrap, correcting it by adding the counter's
period (`max - min`) before adding it to a running total, which it publishes as a new channel. A
decrease still present after that correction is treated as noise (source jumped backward by more
than a full period) and ignored, so the total never goes backward. An optional `resetChannel`
zeroes the total on a rising edge, the same convention `lap_timer`'s `resetChannel` uses.

The source going stale (engine off, CAN dropout) is deliberately *not* treated as a wrap: we have
no idea what the counter did while it was unreachable, and a real ECU power cycle often resets it
near zero, which would otherwise look exactly like a wrap and add a bogus ~period to the total. So
any gap rebaselines instead -- the sample right after a gap sets the new baseline but contributes
no delta -- while the published total itself keeps reading its last known value across the gap,
however long it lasts, rather than timing out just because the source did. Turn the engine off
mid-drive and the total holds; restart and it resumes from there, not from a spurious jump.

```json
"accumulators": [
  {
    "name": "FuelUsed",
    "source": "FuelInjectedRollingCount",
    "max": 2.0,
    "resetChannel": "FuelResetButton"
  }
]
```

`unit`/`digits` default to the source channel's own; `min` defaults to 0; `timeoutMs` (default
500) is the published total channel's own `TimeoutChannel` timeout, which in practice only matters
if `update()` itself stops being called (the process wedged) -- every normal tick republishes the
total regardless of the source's state, so it doesn't expire just because the source did.
`makeAccumulators()` builds them all from the `accumulators` section (object or array, same
convention as `lap_timer`); `main.cpp`/`replay.cpp` drive every one's `update()` per frame or row,
after lap timers so an accumulator can source from lap-timer-published channels too.

### Network Channels

Two raydash instances can share channels over the local network: one publishes every channel it
has, the other receives them as an ordinary `ChannelProvider`. The case this exists for is a
second computer in the car -- the dash has CAN and the display, a streamer box composites the
live-stream overlay and has neither.

`docs/network_channels.md` is the full spec (wire format, framing, failure modes). The parts that
matter when working on the rest of the codebase:

- Transport is **UDP broadcast** on one configured interface, MessagePack-encoded, one datagram
  per frame. Metadata frames (channel names/units/digits) go out at `metadataRate`, data frames
  (every channel's current value) at `rate`. Nothing is connection-oriented: the publisher sends
  whether or not anyone is listening, and a lost datagram costs one sample.
- `interface` is required whenever the machine has more than one up, broadcast-capable interface;
  auto-selection throws from the constructor rather than guessing, and `applyConfig()` falls back.
  A *named* interface, though, need not exist yet: `dash.service` starts `After=basic.target`, so
  raydash routinely boots before `eth0` does. The publisher resolves a named interface on its own
  thread and retries every two seconds, so the constructor never fails for a network that hasn't
  come up -- and the same loop follows the interface down, back up, and to a new DHCP address.
- Data frames identify channels **positionally**, bound to an **epoch** -- a hash of the whole
  channel list. `NetworkChannelProvider`'s channel list is fixed at construction because gauges
  hold raw `Channel*` and `Logger` snapshots the list for its CSV header. A metadata set with a
  different epoch therefore sets `epochChanged()`, and `main.cpp` rebuilds the whole `DashState`
  from the current config -- the same path a config file change takes, rate-limited to one rebuild
  per five seconds. The same mechanism covers a publisher appearing after the receiver did.
- A value the publisher doesn't have is sent as an explicit null, so the receiver clears that
  channel within a frame instead of waiting out its own timeout.
- `src/net/protocol.{h,cpp}` is pure -- no sockets, no threads -- in the same spirit as
  `ui::layout::resolve()`, so the whole wire format is testable without a network.

```json
"broadcast": { "interface": "eth0", "port": 7373, "rate": 30 },
"providers": { "net": { "port": 7373 } }
```

### Annunciator Panel

Shows warning text like "OIL P LOW" or "ENG HOT" as a grid of coloured lights.

1. **Providers**: Anything implementing `annunciator::Provider` can contribute. `poll()` takes the current time so timing is testable, and is non-const because providers keep debounce/hold/latch state. New sources register in `reload()` in main.cpp.
2. **Ordering**: Most severe level first (`critical` > `warn` > `info`), then ascending `priority` within a level, then alphabetically so the panel does not jitter between frames.
3. **Update**: `Annunciator::update()` runs once per frame from the main loop, so timing keeps running even while the panel's page is not visible. The panel only reads the cached list.

The built-in `ChannelAnnunciatorProvider` is configured under the top-level `annunciator` key:

```json
"annunciator": {
    "channels": [
        {"channel": "OilPress", "text": "OIL P LOW", "below": 20, "level": "critical", "priority": 0, "delayMs": 1000},
        {"channel": "CoolantTemp", "text": "ENG HOT", "above": 110, "level": "critical", "priority": 10},
        {"channel": "EpasFault", "text": "EPAS FAIL", "equals": 1, "level": "warn", "latch": true},
        {"channel": "EngineSpeed", "text": "NO ECU", "invalid": true, "level": "info"}
    ]
}
```

Conditions (`above`, `below`, `equals`, `invalid`) are combined with AND, so `above` + `below` forms a window. `delayMs` debounces the condition on, `holdMs` keeps the light up after it clears, `latch` keeps it up until reload.

The panel is placed like any other gauge, but takes no `channel`:

```json
{"type": "annunciator", "center_x": 0.5, "center_y": 0.9, "width": 0.9, "height": 0.15, "rows": 1, "columns": 3}
```

### CSV Playback

`CsvChannelProvider` enables testing and development without live CAN data:
- Plays back any CSV file with a time column (auto-detects delimiter and time format)
- Supports playback rate control and skipping to a specific time
- Can filter out specific fields via `skipFields` configuration
- Each CSV column becomes a channel with the header name
- Each row is one measurement: every channel set from it gets the sample time
  `sampleTimeOf(rowTime)`, a fixed epoch plus the row's time, whatever the playback rate.
  Arrival (expiry) is `data::now()`. `rayreplay` sets its replay clock to each row's sample time
  before playing it and drives its lap timers on the same mapping, so everything shares the
  log's timeline. The time column is a channel too, so a replayed log keeps the original times
- `sampleGroups` lists columns measured together (a GPS fix's fields). A fixed-rate log repeats
  each value until the next measurement; a group's sample time only advances on rows where one of
  its columns changed, so repeats replay as held values rather than new samples. Needed to replay
  GPS through the lap timer faithfully, since it processes only new samples

### Critical Implementation Details

- **Thread Safety**: CAN provider runs in background thread; TimeoutChannel uses mutex for thread-safe read/write
- **No RTTI**: Project compiles with `-fno-rtti`, avoid dynamic_cast
- **Address Sanitizer Enabled**: Built with `-fsanitize=address,undefined` for debug builds
- **LTO and `--gc-sections`** for Release and RelWithDebInfo (the package), set in the top-level
  CMakeLists.txt; Debug has neither
- **Display Rotation**: At startup, native resolution is detected via `GetScreenWidth()`/`GetScreenHeight()` after `InitWindow(0, 0, ...)`. If the screen is taller than wide, a 90° Camera2D rotation is applied so the logical space is always landscape (width × height).
- **Strict Compiler Flags**: `-Werror -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor`

### Key Ownership Patterns

- ChannelManager owns ChannelProviders (unique_ptr)
- ChannelProviders own Channels (unique_ptr)
- UI gauges hold raw pointers to Channels (non-owning, safe due to lifetime guarantees)
- Channels are non-copyable and non-movable to maintain pointer stability

## Further Documentation

Detailed design docs live in `docs/`; read the relevant one before changing that subsystem:

- `docs/lap_timer.md` - Lap timer: on-track localization, lap timing, and prediction
- `docs/network_channels.md` - Network channels: wire format, framing, failure modes
- `docs/channel_sample_times.md` - Channel sample/arrival times, consistent multi-channel reads, GPS-time lap timing (staged; see its status line)
- `docs/updates.md` - Proposal: A/B system updates (tryboot) and the app as a systemd-sysext image, updated independently
- `docs/gps_findings.md` - Investigation of gpsd vs RaceCapture GPS and lap-timer disagreement (evidence for the above; its logs and scripts live in the untracked `debugging/`)

## Dependencies

- **raylib**: Graphics library (git submodule)
- **nlohmann/json**: JSON parsing (git submodule)
- **libsensors-cpp**: C++ wrapper for lm-sensors (git submodule; built statically by the top-level CMakeLists.txt)
- **qrcodegen**: Project Nayuki's QR code generator (vendored in `third_party/qrcodegen/`, two files,
  unmodified; its README has the upstream commit). Built without the project's warning flags
  and used only through `src/ui/qr.h`

## File Structure

```
src/
├── main.cpp                  - Entry point, config loading, main loop (raydash)
├── replay.cpp                - Headless CSV replay entry point (rayreplay)
├── annunciator/
│   ├── annunciator.*        - Annunciation types, Provider interface, ordering
│   └── channel_annunciator_provider.* - Threshold conditions on channels
├── data/
│   ├── channel.h            - Channel interface and TimeoutChannel
│   ├── clock.h              - data::Clock, data::now(), and the ReplayClock rayreplay runs
│   ├── channel_manager.h    - ChannelProvider composite pattern
│   ├── builtin_channels.*   - System time/uptime channels
│   └── rollover_accumulator.* - Unwraps a wrapping counter channel into a running total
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
├── resources/
│   └── resources.*          - Finds fonts, tracks and configs by name across the resource roots
├── sysinfo/
│   └── system_status.*      - Hostname, addresses, access point and log disk space, for the status page
├── net/
│   ├── protocol.*           - MessagePack wire format for network channels (pure, no sockets)
│   ├── interfaces.*         - Broadcast interface enumeration and selection
│   ├── channel_publisher.*  - Transmit side: broadcasts a ChannelProvider's channels
│   └── network_channel_provider.* - Receive side: channels from another raydash instance
└── ui/
    ├── pager.*              - Page management
    ├── page.*               - Single page of gauges
    ├── layout.*             - Resolves a container tree into gauge rects (pure, no drawing)
    ├── drawable.h           - Base interface for renderable objects
    ├── colors.*             - Raylib colour lookup by name, for colours set in config
    ├── qr.*                 - QR codes: encoding (qrcodegen) and drawing
    └── gauges/
        ├── digital_gauge.*  - Numeric display
        ├── bargraph.*       - Bar graph display
        ├── track_map.*      - Track plan view with car position
        ├── shift_lights.*   - Sequential RPM shift light strip
        ├── history_graph.*  - Scrolling multi-channel strip chart
        ├── status_panel.*   - Status page: Wi-Fi AP, hostname, addresses, log disk space
        └── formatter.h      - Number formatting (decimal vs time)
assets/{configs,fonts,tracks}/ - Resources, installed to /usr/share/raydash
web/                           - The web interface: app/ (React page), server/ (Node), shared/ (API types)
third_party/qrcodegen/         - Vendored QR code generator
packaging/                     - dash.service, raydash-web.service, /etc/default/raydash, tmpfiles, maintainer scripts
cmake/                         - aarch64-rpi.cmake (cross toolchain), packaging.cmake (CPack)
```

## Code Formatting

The project uses clang-format for consistent code style. The `.clang-format` file in the repo root defines the rules (Allman braces, 4-space indent, 120 column limit).

- **CI**: The `format-check` job in `.github/workflows/ci.yml` runs `clang-format --dry-run --Werror` on all `src/` and `test/` files. PRs with formatting violations will fail.
- **VSCode**: Format-on-save is enabled in `.vscode/settings.json` using the C/C++ extension's built-in clang-format support. It reads the `.clang-format` file automatically.
- **Manual**: Run `find src/ test/ -name '*.cpp' -o -name '*.h' | xargs clang-format -i` to format all files.

All new code in `src/` and `test/` must pass the format check.

## Adding New Features

**New Gauge Type**: Inherit from `Drawable`, add factory logic to `parseGauge()` in `page.cpp` to
parse JSON and instantiate. It receives the rect the layout pass assigned, so nothing needs to
know how the gauge was positioned. Add the type name to the `knownTypes` set in
`app/config_validate.cpp` and to the schema's gauge `type` enum.

**New Container Type**: Add a `resolve*()` function in `ui/layout.cpp`, list the name in
`isContainer()`, and handle it in `checkContainer()` in `app/config_validate.cpp`.

**New Channel Source**: Inherit from `ChannelProviderBase`, add factory logic in `reload()` function in main.cpp.

**New Annunciation Source**: Inherit from `annunciator::Provider`, append to the vector in `poll()`, and register it with the `Annunciator` in `reload()` in main.cpp.

**New Channel Property**: Add to Channel constructor and config JSON parsing; gauges access via Channel interface.
