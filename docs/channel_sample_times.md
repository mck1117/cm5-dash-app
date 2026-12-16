# Channel sample times

**Status: stages 1–4 implemented, stage 5 (gpsd) next.** Work is on branch
`channel-sample-times`. This describes a change to the channel model, and the lap-timer and
provider changes built on it. The evidence comes from the GPS investigation in
`docs/gps_findings.md`. Progress, findings and changes against the original plan are in
[Progress](#progress); stage 5 is to be done on a Pi with gpsd running, see
[Stage 5 hand-off](#stage-5-hand-off).

## Problem

### 1. A channel is a value with no time

`Channel::get()` returns `std::optional<double>`, and `TimeoutChannel` keeps only an expiry time.
So a consumer can't tell:

- **A new sample from a held one.** The lap timer (`src/laps/lap_timer.cpp`) runs every frame
  against whatever position is held. It stamps samples with frame time (`steady_clock::now()`),
  so a start/finish crossing gets interpolated between the previous frame and the frame where the
  new fix happened to arrive. In effect every crossing is pinned to its fix's *arrival* time, and
  all delivery jitter goes straight into lap times and the 5 m delta samples. Reconstructing
  crossings offline from one log, interpolating between fixes instead of frames cut lap-time
  scatter between the two timers from 120 to 91 ms.
- **When a value was measured,** as opposed to when the dash happened to look at it.
- **Whether two values came from the same measurement** (next point).

### 2. Multi-field measurements tear

A GPS fix or a CAN frame is one record of several fields, but each field is an independent
channel with its own lock. `GpsdChannelProvider` sets `gps.latitude` and `gps.longitude` in
separate `set()` calls. In the race logs, ~1% of gpsd updates while moving changed only one of
the two coordinates. It also re-sets lat/lon from every gpsd report, including satellite (SKY)
reports carrying the previous fix's position, so "updated" doesn't mean "new fix".

### 3. The measurement's own time is thrown away

gpsd provides each fix's GPS time (`fix.time`), which the dash ignores. With the old receiver
configuration, fix *delivery* delay swung between ~0.3 and ~1.5 s, and the two lap timers'
disagreement tracked it one-for-one. Timing crossings by fix time would remove delivery delay
from lap times entirely, whatever the delay is.

### 4. Two timelines in replay

`rayreplay` drove the lap timer with simulated time from the CSV (`src/replay.cpp`, `simTime`),
while channel timeouts ran on the real clock because `set()` stamped `now()`. Replay runs far
faster than real time, so timeouts happened at a speed-dependent point in the log, and the output
wasn't the same twice. (Resolved by the replay clock, below.)

### 5. The wall clock can't be trusted

In every race log the system clock jumped forward once, 3–46 minutes, 9–67 s after logging
started. That was NTP correcting a Pi with no RTC battery. Many users will have no network at
all. Anything that subtracts or interpolates system-clock times across such a jump is wrong by
the whole jump, and timeouts based on it would expire everything at once (forward jump) or keep
stale values alive for minutes (backward jump).

## Goals

- Consumers can tell new samples from held ones, and when each was measured.
- Multi-field measurements can be read consistently.
- Lap timing interpolates between real samples, using the best time each source provides
  (exact GPS fix time where available).
- Nothing in the data path depends on the system clock.
- No change for consumers that only want the current value (gauges, annunciators, history graph).
- Replay is deterministic: the same log gives the same output however fast it's replayed.

Out of scope here: wheel-speed fusion and RC-side GPS timestamps. Each is noted where the design
has to leave room for it.

## Design

### Time bases

**Everything inside the process uses `std::chrono::steady_clock`** (Linux `CLOCK_MONOTONIC`).

| | Steady clock for everything | System clock for some or all |
|---|---|---|
| Jumps | Never; gradual corrections only | Yes: +3 to +46 min at every boot in the logs |
| Comparing channels | One time base, direct | Needs to know each channel's base; mixing is the worst option |
| Timeouts | Safe | Mass expiry (forward jump) or stale values (backward jump) |
| Without network | Unaffected | May be wrong all session |
| Meaning across reboots/machines | None (zero is boot) | Absolute |
| External times (GPS, kernel CAN) | Need converting, or a separate channel | Line up directly when synced |

The system clock is used only where data leaves the process: the `Utc` column and log filenames
convert when written, and a future network protocol could send sample *age* or synced system
time. GPS time is a separate channel (below), never a channel's timestamp.

Linux adjusts `CLOCK_REALTIME` and `CLOCK_MONOTONIC` together when NTP corrects gradually; only
steps separate them.

Clock reads are cheap: both clocks are read through the vDSO from the ARM generic timer, tens of
ns each, not a system call. A completely full 500 kbit/s CAN bus (~4,500 frames/s) costs well
under 0.1% of a core.

### Channel model

Each channel stores:

| Field | Meaning | Clock | Used for |
|---|---|---|---|
| `value` | The value | | Everything, as today |
| `sampleTime` | When the value was measured (best estimate) | The data timeline: steady clock live, CSV time in replay | Interpolation, new-sample detection, consistency checks |
| `arrivalTime` | When the dash received it | `data::now()`: the steady clock, except in `rayreplay` (below) | Expiry only: `arrivalTime + timeout` |

Two times, not one: sample times follow the measurement, expiry follows the dash's own clock.
They differ for kernel CAN timestamps, and for CSV playback inside raydash, where sample times
follow the log but expiry follows the real clock driving the display. Live they're normally the
same instant and are passed as one clock read. There's deliberately no GPS-time field: GPS time
is its own channel, so every `sampleTime` stays on one comparable time base.

As built: `data::Clock`, `data::now()` and `data::ReplayClock` live in `src/data/clock.h`; the
rest in `src/data/channel.h`. `ControllableChannel` (tests) and the page's "CHANNEL NOT FOUND"
stand-in are the other `Channel` implementations.

```cpp
using Clock = std::chrono::steady_clock;

struct Sample
{
    double value;
    Clock::time_point time; // sampleTime
};

class Channel
{
public:
    virtual std::optional<Sample> sample() const = 0; // nullopt if never set, cleared or expired
    std::optional<double> get() const;                 // non-virtual: sample()->value
    // name(), units(), digits() unchanged
};

class TimeoutChannel : public Channel
{
public:
    // sample time = arrival time = now
    void set(double value);
    // Both explicit. All values from one measurement get the identical sampleTime, and
    // different measurements never share one (see "Provider contract").
    void set(double value, Clock::time_point sampleTime, Clock::time_point arrivalTime);
    void clear();
};
```

- **`sample()` is the only virtual method.** `get()` is built on it, so the ~40 call sites of
  `get()` don't change and value and time can't disagree. `TimeoutChannel` is the only `Channel`
  implementation today.
- **Value and times are read together** under the existing mutex.
- **The stored `expirationTime_` goes away;** expiry is worked out when the channel is read.
- **There's no `set(value, sampleTime)`.** It would leave the arrival time ambiguous.

### Replay clock

Channel timing -- the arrival time `set(value)` stamps, and the "now" expiry is checked against
-- comes from `data::now()`, not the steady clock directly. It is the steady clock, except while
a `data::ReplayClock` exists. `rayreplay` creates one and sets it to each row's sample time
before playing the row, so in replay everything runs on the log's timeline: CSV values arrive at
their row's time, lap-timer and accumulator outputs are stamped with it, and anything that stops
being set expires when it would have in the car. That's the point of a max-rate replay:
reprocessing a log as if it had run on the car. On the real clock, a channel that stops being
set would expire after 500 ms of *wall* time -- many seconds of log time, and a different row on
every run. With the replay clock the output is byte-identical however fast the replay runs.

raydash never creates one: CSV playback there runs beside live providers and a real display, so
expiry stays on the real clock. At `rate: 1` the two agree anyway.

### Provider contract

> All values from one measurement are set with the identical `sampleTime`, and different
> measurements never share one.

A measurement is one CAN frame, one gpsd report, one CSV row (or row group, with
`sampleGroups`), one network publish cycle.
Uniqueness comes for free from the steady clock's resolution (the CM5's timer ticks every
~18.5 ns, and two measurements are never processed that close together).

### Consistent multi-channel reads

```cpp
// All samples if they come from the same measurement, i.e. identical sample times.
// nullopt if any channel has no value, or they still don't match after a few
// immediate re-reads.
template <size_t N>
std::optional<std::array<Sample, N>> data::readConsistent(const std::array<const Channel*, N>&);
```

- **Why it's sufficient:** each `sample()` returns value and time together, and timestamps are
  unique per measurement, so equal timestamps can only mean the same update. Any interleaving
  with a provider shows up as a mismatch. It's the "read, then check the version" (seqlock)
  pattern, with the sample time as the version.
- **Immediate re-reads:** a provider's update of a few channels takes microseconds, so a second
  read almost always succeeds. There's no need to wait for the next frame.
- **The real failure mode is channels that can never match,** e.g. lat and lon from different
  CAN messages, or a time channel in a separate frame. Catch it twice:
  - `app::validate()` flags a lap timer whose position (and time) channels come from different
    CAN messages or different providers.
  - At runtime, continuous mismatches are reported in the on-screen config banner rather than
    showing up as silently missing lap times.
- **Not covered:** measurements split across messages (e.g. a future RC time frame separate from
  message 100). Those need a shared counter or an explicit pairing rule.
- **As built:** `readConsistent` makes `kReadConsistentAttempts` (3) passes, and returns nullopt
  straight away if any channel has no value. It doesn't say whether a failure was "missing" or
  "mismatched"; the lap timer works that out itself (every channel has a value ⇒ mismatch).

### Per provider

| Provider | `sampleTime` | `arrivalTime` |
|---|---|---|
| CAN | The frame's kernel receive timestamp, converted to the steady clock (below); one clock read per frame right after `recvmsg()` returns if there isn't one. Shared by every channel decoded from the frame | One clock read per frame, right after `recvmsg()` returns |
| CSV (replay and raydash playback) | Row time after a fixed epoch (`sampleTimeOf()`), shared by every channel from the row. Columns in a `sampleGroups` entry keep the time of the row the group last changed on, since a fixed-rate log repeats each value until the next measurement. Playback `rate`/`skip` don't scale it, so durations between samples are log durations; `reset()` moves the epoch on so replayed rows never reuse a sample time | `data::now()` when the row is played: the same as the sample time in `rayreplay`, the real clock in raydash playback |
| gpsd | One clock read per report, shared by every channel from it. Stage 5 narrows this to *new fix* reports and adds `gps.time` | Same |
| Network | One clock read per publish cycle (one `seq`), shared by every channel from it however many datagrams the cycle was split into | `data::now()` per datagram |
| Builtin, lm-sensors, accumulators, lap-timer outputs | `set(value)`: `data::now()` | `data::now()` |

CAN kernel receive timestamps (`recvmsg` + `SO_TIMESTAMPNS`) are on `CLOCK_REALTIME`, so each is
converted immediately (`CanChannelProvider::kernelToSteady()`): `steady_now − (system_now −
kernel_ts)`, with both clocks read right after `recvmsg()` returns. The gap is microseconds, so
a clock step would have to land inside it; a negative or >100 ms gap is treated as a step and
falls back to `steady_now`, as does a socket that won't enable timestamps. The gain is small: it
removes only kernel-to-thread wakeup latency. Hardware timestamps aren't available on the
MCP2515, so the kernel's is a software timestamp, taken when the driver hands the frame up.

### GPS time

- **`gps.time` channel:** the fix's GPS/UTC time in seconds (a double has ~0.24 µs resolution at
  today's epoch values), set from the same report and with the same `sampleTime` as lat/lon.
- **Valid fix ⇒ valid time.** The receiver solves position and time together, so a 2D/3D fix
  comes with time accurate to well under a microsecond. The provider already gates position on
  mode ≥ 2; the time is set under the same condition. (UBX NAV-PVT also has explicit validity
  flags.)
- **Leap seconds:** none are expected again, and a constant GPS–UTC offset cancels in
  differences anyway.

### Lap timer

`docs/lap_timer.md` section 2.6 describes the timer as built.

- **Only process new samples:** read lat, lon and (if configured) the time channel with
  `readConsistent`, and process them only if the sample time is newer than the last one
  processed. Crossings and 5 m samples are interpolated between consecutive *samples*, never
  frames. Gaps (no position, off track) are interpolated across, as before: the last on-track
  fix stays the "last sample". See the open question on long gaps.
- **Time going backwards** (time base of a new fix earlier than the last): the lap in progress
  is abandoned and timing resumes at the next crossing, keeping bests. A new fix at the *same*
  instant is ignored.
- **Published channels** carry the fix's sample time (and arrive at `data::now()`), so they read
  consistently with each other; `currentTime` is the exception, set every frame.
- **Mismatched channels:** 2 s (`LapTimer::kMismatchReportAfter`) of reads where every channel
  had a value but they never matched sets `LapTimer::problem()`, which `main.cpp` adds to the
  on-screen banner; it clears on the next good read. `app::validate()` warns at load for
  channels in different CAN messages, or CAN vs gpsd (`gps.*` with a `gpsd` provider).
- **Choosing the time base per timer:** optional `"timeChannel"` in each `lap_timer` entry.
  - **Set:** e.g. `"gps.time"`. The timer works entirely in GPS time: crossings, lap times,
    elapsed times for delta/prediction. No system clock, no NTP, no conversion, so clock jumps
    can't affect it.
  - **Not set:** the timer uses the position channels' `sampleTime` (arrival).

  | Timer | Source | Time base |
  |---|---|---|
  | `lap` | gpsd | `gps.time`: exact fix time |
  | `lap_rc` | CAN message 100 (lat/lon only) | Frame receive time (~12 ms jitter, mostly RC-side) |

- **Comparing timers:** lap times, deltas and predictions are durations, so they're directly
  comparable across timers. *Instants* (e.g. crossing times) aren't, without a common timeline.
- **Live displays** that count up between fixes (`currentTime`) use the last fix time plus
  steady time since that fix was processed. It lags by the delivery delay, which isn't visible on
  screen.
- **`lap.number`** is now published after the crossing check, so it changes on the fix that
  crossed the line (it used to lag one update).

### Mapping GPS time to the steady clock (later, for fusion)

Only needed where GPS data meets dash-stamped data, i.e. wheel-speed fusion.

**Do not convert through the system clock** (`steady_now − (system_now − fix_time)`). Before
NTP's boot-time jump the system clock is minutes wrong, so converted times are shifted by the
clock's error and then jump with it. Every interval spanning the jump is wrong by up to 46 min:
the lap in progress, its delta samples, fusion alignment.

Instead, estimate the mapping in-process from arrivals:
- Each fix gives `arrival_steady − fix_time` = true offset + that fix's delivery delay.
- Estimate the offset from the lowest values over a sliding window (the fastest deliveries), and
  let it drift slowly to follow the clock-rate difference (tens of ppm).
- Stamp as `fix_time + offset_estimate`.

The result is independent of the system clock. Differences between mapped times equal
fix-time differences to a few ppm. The absolute alignment against CAN is off by the minimum
delivery delay, a constant that can be calibrated (it's the same quantity as the chrony GPS
`offset`) or measured exactly with PPS.

## Alternatives considered

- **System clock for timestamps, for some or all channels:** see "Time bases". It jumps, and a
  mixed scheme is worse than either pure one.
- **A single timestamp per channel:** can't satisfy raydash CSV playback (sample time on the
  log's timeline, timeouts on the real clock driving the display) or kernel CAN timestamps.
- **Expiry on the real clock in `rayreplay`:** what stage 3 first did. Output then depended on
  how fast the replay ran: on `ridge_log.csv`, when the car left the track near the end, the
  `lap.*` outputs went blank at a different row on every run, and stayed showing stale values
  for ~78 s of log time instead of 0.5 s. Replaced by the replay clock.
- **A tearing check written in each consumer:** works, but it's easy to forget or get subtly
  wrong, and channels that can never match fail silently. Replaced by `readConsistent` plus
  validation.
- **Channel groups with a shared lock:** providers update a group as one transaction and readers
  snapshot it. No retries, but providers must declare groups, a channel can only be in one, and
  derived channels need groups of their own. More machinery for the same guarantee.
- **A typed GPS-fix interface** (`PositionSource`): tear-free by construction, but a second data
  path. CAN, CSV and network positions would need adapters back to channels, which need
  `readConsistent` anyway. It could still sit on top of the primitive later, for clarity.
- **Converting GPS time to steady time through the system clock:** breaks at clock jumps (see
  above).

## Stages

Each stage is its own commit (or few), with build, tests and the clang-format check passing.

1. **Channel base:** `Sample`, `sample()` with `get()` built on it, sample vs arrival time,
   expiry from arrival, the two `set()` overloads, the documented contract, `readConsistent`.
   Tests: expiry follows arrival even when the sample time is far in the past or future (the
   replay case); `clear()`; consistent reads; torn reads detected and retried.
2. **CAN provider:** one clock read per frame, passed to every channel decoded from it, and the
   kernel receive timestamp as the sample time where there is one. Tests via the existing decode
   tests: all channels from one frame share a timestamp; the kernel-time conversion and its
   clock-step fallbacks; the `recvmsg` path on a socketpair and on `vcan0`.
3. **CSV provider:** row time as sample time, `data::now()` as arrival time, and the replay clock
   in `rayreplay`. Done before stage 4 on purpose: it makes `rayreplay` measure in log time and
   its output deterministic, so the 8 race logs become a regression bench for the lap-timer
   change.
4. **Lap timer:** new-sample processing, `readConsistent`, interpolation between samples, the
   optional `timeChannel`, config validation for channels that can never match, the config
   schema, and `docs/lap_timer.md`. Validated with `rayreplay` on the race logs (results under
   [Progress](#progress)). Needed two prerequisites, each its own commit: gpsd and network
   providers stamping one time per report / publish cycle, and CSV `sampleGroups`.
5. **gpsd provider:** set channels only on new fixes, the `gps.time` channel, and make
   `readLoop()` reconnect instead of giving up for good. Then set `"timeChannel": "gps.time"` on
   `lap` in `volvo.json`. Old logs have no `gps.time`, so this part can only be replayed on new
   logs; the logger records every channel, so new logs will have it. See
   [Stage 5 hand-off](#stage-5-hand-off).

**Later, separately:** tear-free logger rows (`readConsistent` per row group); RC GPS time over
CAN (needs RC-side work and a pairing rule, since message 100 is full); the GPS-to-steady mapping
and wheel-speed fusion.

**On the car, independent of these stages:** the receiver configuration (`configure_gps.sh`, now in the `cm5-dash-os` image build),
gpsd/chrony setup and the ML2032 backup cell (see `docs/gps_findings.md`). That's the
biggest single fix for the race-weekend problem, and logs from it are what stage 5 is validated
against.

## Progress

### Commits (branch `channel-sample-times`, not yet merged)

| Commit | Stage | What |
|---|---|---|
| `b396032` | 1 | `Sample`, `sample()`/`get()`, sample vs arrival time, `readConsistent` |
| `535d71d` | 2 | CAN: one sample time per frame, from kernel receive timestamps |
| `2dad833` | 2 | CAN: tests on a real `vcan0` socket (skip without one) |
| `7f4b609` | 3 | CSV: row time as sample time; fixes a crash in raydash CSV playback with `skipFields` |
| `53b07c7` | 3 | Replay clock: `rayreplay` expires channels in log time; CSV time column carried through |
| `3047f26` | 4 (prereq) | gpsd and network: one sample time per report / publish cycle |
| `5669edc` | 4 (prereq) | CSV `sampleGroups` |
| `28f5b8d` | 4 | Lap timer: process fixes, not frames |

### Changes against the original plan

- **Kernel CAN timestamps were brought forward** from "later" into stage 2 (`SO_TIMESTAMPNS`,
  converted as described under "Per provider"). `CanChannelProvider::receive()` owns all the
  socket details and fills a `CanFrame`. Verified on `vcan0`; **not yet on the car's MCP2515**.
- **The replay clock (`data::now()`, `data::ReplayClock`) is new.** The plan said arrival times
  were always the real clock. That made `rayreplay` output depend on how fast it ran (see
  "Alternatives considered"), which isn't what a max-rate replay is for: it should reprocess a
  log as if it had run on the car. So `rayreplay` now runs channel timing on the log's timeline,
  and two replays of the same log are byte-identical. raydash is unchanged.
- **The CSV time column is now a channel with a value** (3 digits), so a replayed log's `Time`
  column carries the original times. It used to read 0.00 on every row.
- **gpsd and network providers needed the per-measurement stamp in stage 4, not stage 5.**
  Without it, `readConsistent` never pairs their lat/lon and a timer on them gets no position at
  all. gpsd now reads the clock once per report; the network provider once per publish cycle
  (one `seq`), because a cycle can be split over several datagrams. gpsd still sets lat/lon from
  every report, including SKY reports carrying the previous fix -- narrowing that to new fixes is
  still stage 5.
- **CSV `sampleGroups` is new.** The race logs were written at 50 Hz with each GPS fix repeated
  on every row until the next, so replayed row by row every row looked like a new fix -- the
  frame-based behaviour stage 4 removes, which would have made the logs useless as a bench. A
  group's sample time only advances on rows where one of its columns changed (or came back after
  a blank). One changed column advances the whole group, which matters for the RC: float32
  quantization makes a third of its fixes move only one coordinate.
- **`CsvChannelProvider::fromConfig()`** replaced the duplicated CSV config parsing in
  `dash_state.cpp` and `replay.cpp`.
- **Gap handling:** the plan said not to interpolate across long gaps "as today", but the timer
  already did interpolate across gaps (positions invalid, off track) and still does; only
  frame-based re-processing of held values is gone. Left as an open question.

### Findings

**Replay determinism (stage 3).** With expiry on the real clock, `rayreplay` on `ridge_log.csv`
gave different output run to run: when the car left the track near the end (t = 1537.2 s), the
`lap.*` outputs went blank at a speed-dependent row, having shown stale values for ~78 s of log
time. With the replay clock they go blank 500 ms of log time later, every run. All lap times and
every other column were unchanged.

**Lap timer on the race logs (stage 4).** All 8 race logs replayed three ways, both timers each
time (684 laps per variant, every variant timing the same laps): the stage 3 binary
(frame-based); stage 4 without `sampleGroups` (every row still a new fix); and stage 4 with each
GPS source's lat/lon grouped. Spread of the two timers' disagreement (`lap_rc − lap` lap time, all
paired laps, 1.4826 × MAD):

| Log | gpsd healthy | Frame-based | Stage 4, no groups | Stage 4, groups |
|---|---|---|---|---|
| 04 Sun Matthew | 99 % | 83 ms | 83 ms | **46 ms** |
| 05 Sun Christian | 85 % | 175 ms | 175 ms | **123 ms** |
| 04 Sat Christian | 76 % | 77 ms | 77 ms | **59 ms** |
| 03 Sun Donnie | 20 % | 265 ms | 266 ms | **264 ms** |
| 03 Sat Donnie | 14 % | 277 ms | 277 ms | **249 ms** |
| 02 Sat Matthew | 8 % | 336 ms | 336 ms | **320 ms** |
| 02 Sun Matthew | 8 % | 327 ms | 327 ms | **307 ms** |
| 01 Sun Christian | 0 % | 723 ms | 723 ms | **685 ms** |

- **Every log improves; the healthy ones most** (by 22–45 %), where the frame-to-fix phase was
  a large part of what was left. In the degraded logs gpsd's swinging delivery delay dominates,
  and without a `timeChannel` the gpsd timer still measures in arrival time; that's stage 5.
- **Without groups, stage 4 matches frame-based timing exactly**, except one crossing in each of
  three logs, at an RC reboot: the RC's last fix was held for 1.1 s (the CAN timeout), the log
  went blank, then the RC sent 0,0 for ~6 s. The frame-based timer kept re-processing the held
  fix for 0.5 s of log time after the log went blank (nothing expired in a fast replay) and
  interpolated the crossing from there; stage 4 interpolates from the real last fix.
- **With groups, each lap moves by ~40 ms (std)** against frame-based timing. That's the expected
  size: frame-based timing pinned each crossing to the arrival of the first fix past the line,
  and interpolating between that fix and the previous one (100 ms earlier) moves it by 0–100 ms.
- **The wheel-odometer lap-length check doesn't resolve it:** its 6–17 m scatter is mostly
  driving-line variation, an order of magnitude above these timing changes.
- **A plain std of the disagreement**, excluding pairs > 0.5 s apart as in the findings, is too
  noisy to compare variants: which pairs fall either side of the cut-off moves it more than the
  change being measured. Use a robust spread.
- **Reproducing:** `debugging/gps_scripts/replay_bench/` (`make_configs.py` writes the configs,
  `analyze.py` the table). `debugging/` (the race logs and every analysis script) isn't tracked
  in git, so it has to be copied to another machine by hand; the findings themselves are in
  `docs/gps_findings.md`. The replayed timers use prefixes `rlap`/`rlap_rc` so they don't
  collide with the logs' own `lap.*`/`lap_rc.*` columns. 24 Debug/ASan replays take ~6 min on
  80 cores.

### Build notes

- On a machine with CMake 4, configuring needs `-DCMAKE_POLICY_VERSION_MINIMUM=3.5`: the
  `libsensors-cpp` submodule declares a minimum CMake version 4 no longer accepts. CI will hit
  this when its runner moves to CMake 4.
- Tests that read `../test_data/...` must run from `build/`.
- The `CanVcan.*` tests need a `vcan0` interface (`modprobe vcan; ip link add dev vcan0 type
  vcan; ip link set up vcan0`) and skip without one.

## Stage 5 hand-off

To be done on a Pi with gpsd running, against real reports.

**First, check what's already in place:**

- [ ] The `lap` timer gets positions from gpsd at all (needs `3047f26`): `lap.positionX` has a
      value, and there's no "position channels never arrive as one measurement" banner.
- [ ] CAN kernel timestamps on the MCP2515: raydash doesn't print "Kernel CAN timestamps
      unavailable" at startup. `candump -t a can0` showing timestamps means the driver supplies
      them (`receive()` falls back silently if a frame arrives without one).
- [ ] The full test suite passes on the Pi, including `CanVcan.*` with a `vcan0` up.

**Then find out how gpsd actually reports, before writing stage 5:**

- `gpspipe -w` shows the report classes and order per epoch. With the new receiver
  configuration (UBX NAV-PVT + NAV-EOE only) expect one TPV per epoch plus periodic SKY; with
  NMEA, several.
- Which `data->set` bits each report carries in `gps_rec.read()`: whether SKY reports really
  leave `LATLON_SET` clear (so "TPV with `LATLON_SET` and mode ≥ 2" identifies a new fix), and
  whether `TIME_SET` comes with every fix. A temporary log line in `readLoop()` printing
  `data->set` and `fix.time` per report answers both.
- `fix.time`'s type and resolution in the Pi's libgps (a `timespec_t` since gpsd 3.20): convert
  to seconds as `tv_sec + tv_nsec * 1e-9`.
- How far `fix.time` trails the report's arrival (the delivery delay) and how much it varies:
  that's exactly what `timeChannel` removes from lap times. Measure arrival with the system
  clock (`system_clock::now()` beside `fix.time`). The Pi has no chrony, so the absolute delay is
  only meaningful if `timedatectl` shows the clock NTP-synced; otherwise use just the
  *variation* in arrival − `fix.time`, which is the part that matters (a constant offset cancels
  out of lap times).
- Nothing in stage 5 needs chrony: lap timing with `timeChannel` takes only differences between
  fix times. Chrony matters for the separate wall-clock fix in `docs/gps_findings.md` (fix 9:
  log filenames and `Utc` without network). The `cm5-dash-os` image build now installs chrony and
  its GPS source (`stage2-dash-hw/04-gps`); the image hasn't been rebuilt yet.

**Stage 5 itself:**

- Set channels only on new fixes, all with the report's one sample time, including a new
  `gps.time` (seconds, under the same mode ≥ 2 gate as position). Satellites, mode and the like
  can keep their own reports.
- `readLoop()` reconnects (with a back-off) instead of returning on a read error or a failed
  connect, so a gpsd restart doesn't leave the dash without GPS until it restarts.
- Nothing to add to `app::validate()`: it already treats any `gps.*` channel as gpsd's when a
  `gpsd` provider is configured, so `gps.time` is covered.
- Set `"timeChannel": "gps.time"` on `lap` in `volvo.json`.
- Validate on new logs: replay them with and without `timeChannel` (both timers, `sampleGroups`
  for each GPS source; `gps.time` changes on every new fix, so it can go in gpsd's group) and
  compare the timers' disagreement as above. With the receiver configuration fixed and
  `gps.time` as the time base, the gpsd timer should no longer track delivery delay at all.

## Open questions

- Whether gpsd's TPV reports can be reliably told apart from reports carrying stale fix data
  (`data->set` flags), so channels are set only on genuinely new fixes. To answer on the Pi (see
  the hand-off).
- **Long gaps.** The timer interpolates a crossing across any gap in position -- an RC reboot
  makes that ~6 s. That's the best estimate at roughly constant speed, but a lap whose crossing
  fell in a long gap is less trustworthy. Options: keep interpolating (current), or drop the lap
  (no time) when the gap either side of the line exceeds a threshold.
- Whether config validation can always tell which CAN message a channel comes from (it can for
  channels defined in the `can` section; derived channels are another matter).
- Whether the logger should eventually record sample age, so held values can be told from new
  ones in logs.
