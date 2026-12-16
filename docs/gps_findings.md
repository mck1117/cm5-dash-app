# GPS source comparison: gpsd vs RaceCapture

Handoff notes from an investigation into why the two GPS sources, and the two lap timers built on
them, disagree. This covers what was measured, how, how confident each result is, and the proposed
fixes. Analysis scripts are in `debugging/gps_scripts/` (see [Reproducing](#reproducing)).

The race logs (`debugging/*.log`) and the analysis scripts aren't tracked in git -- the logs are
large -- so the paths below are to a local copy of `debugging/`. The follow-up design work these
findings led to is `docs/channel_sample_times.md`.

## TL;DR

- **The gpsd path is the main problem.** Its delivery delay is neither constant nor small. Every
  stint starts healthy (~330–370 ms lag behind wheel speed, ~9.5–10 Hz). Once the receiver tracks
  more satellites (~27–31 used), it drops to 7–8.5 Hz and the lag jumps between ~450 ms and ~1.4 s.
  Five of the eight stints from the weekend spent most of their time in that degraded state.
- **The lap-timer disagreement follows gpsd's lag one-for-one** (slope −0.95, r = −0.80 over 120
  start/finish crossings). The RC timer is the steady one.
- **Two likely causes, both growing with satellite count, probably together:**
  - **The receiver was very likely run well above its rated rate.** It was set to 10 Hz but left
    on its factory constellations (GPS + Galileo + BeiDou B1I), which the datasheet rates at 3 Hz.
    The active set wasn't logged, so this isn't certain. The manual says running above the rated
    rate loses fixes as more satellites are tracked.
  - **The 115200-baud UART was near or over capacity** with full NMEA output, whose GSV/GSA
    sentences grow with satellite count.
- **The RC side is stable** (10.0 Hz, ~12 ms jitter), but its lat/lon are float32-quantized to a
  ~0.42 m × 0.58 m grid, and it reboots (a known RC firmware bug, out of scope).
- **The dash adds its own error.** Lap timers stamp crossings with the dash frame clock at the time
  a fix arrives, instead of interpolating between fixes using the fix's own GPS time.
- **Fixes:**
  1. **Receiver configuration (done, untested on hardware):** UBX NAV-PVT + NAV-EOE only, GPS +
     Galileo + SBAS at the rated 10 Hz. 20 Hz after an optional, irreversible OTP write, done by a
     separate script.
  2. **Time lap crossings by GPS fix time** (not started).
  3. **Add a timestamp to the RC CAN message** (not started).
  4. **Time sync without network, plus a backup cell** ("Proposed fixes" section 9; config
     drafted, needs calibrating and installing): RTC + NTP + GPS time through gpsd/chrony, and an ML2032 coin cell for the CM5
     RTC and the GPS module's backup supply (hot starts).

  Further work: dynamic-model A/B test, wheel-speed fusion, gpsd robustness.

## Setup

| | Dash GPS (`gps.*`, timer `lap`) | RaceCapture GPS (`gps_rc.*`, timer `lap_rc`) |
|---|---|---|
| Receiver | u-blox MAX-M10S on `/dev/ttyAMA4` | RaceCapture's own receiver and antenna |
| Link | UART 115200 → gpsd → `GpsdChannelProvider` (`src/io/gpsd_channel_provider.cpp`) | CAN message id 100, lat/lon only, int32 × 1e-7 (`volvo.json`) |
| Configured by (at the time of these logs) | The old `util/configure_gps.sh`: 115200 baud, 10 Hz, Automotive dynamic model. **It never changed the NMEA message set or the constellations.** Its comment called 10 Hz the maximum for GPS + GLO + GAL + BDS, but the datasheet rates that at 4 Hz, and the factory default set (GPS + GAL + BDS B1I) at 3 Hz. Which constellations were actually active wasn't logged. | n/a |
| Antenna | Front edge of the roof | Rear of the roof, ~1.5–2 m behind |

Both timers use the same track (`test_data/tracks/ridge_new/ridge.csv`, ~3911.7 m),
`distanceIntervalM: 5`, `filterTimeConstant: 1`. The logger runs at `rate: 50`; the `Time` column
advances in ~17 ms steps (one frame).

The PPS overlay (`dtoverlay=pps-gpio,gpiopin=26`): the OS image's `config.txt` enables it, while the
app repo's copy (`util/config.txt`) had it commented out. Which one the car runs is being
confirmed, so it's unclear whether the receiver's timepulse is wired.

At the time of these logs, nothing was fitted in the coin-cell footprint. It's wired to both the
CM5 RTC and the GPS module's backup supply (`V_BCKP`). So the receiver started from factory
defaults at every power-up, though it keeps its settings across a soft reboot of the Pi because it
stays powered. And the Pi booted with a clock minutes off until NTP corrected it.

Network: the modem has its own small battery and DC-DC converter, so it stays up across car power
cycles and the network is already up when the Pi boots. It isn't guaranteed at every track.

How GPS is started: `configure-gps.service` (oneshot) runs `configure_gps.sh` and is pulled in
before `gpsd.service` by the drop-in `gpsd.service.d/10-configure-gps.conf` (`Wants=`/`After=`).
All of the GPS and time setup is platform, built into the OS image by the `cm5-dash-os` repo,
step `stage2-dash-hw/04-gps`: the script (installed as `/usr/local/sbin/configure_gps.sh`), its
unit and drop-in, gpsd's options (`/etc/default/gpsd`), chrony's GPS source
(`/etc/chrony/conf.d/gps.conf`) and the one-time high-performance tool. It used to live in this
repo's `util/`; see `PLATFORM.md` in `cm5-dash-os` for the split. To try changes on a running Pi
without reflashing: `sudo ./apply-on-pi.sh stage2-dash-hw/04-gps` from a clone of `cm5-dash-os`.

## Data set

Eight stint logs from one race weekend, same config and hardware, in `debugging/*.log`. They are
tab-separated with a units row on line 2.

| Log | Local time (America/Los_Angeles) |
|---|---|
| 02 Saturday Matthew | Sat 10:01–11:59 |
| 03 Saturday Donnie | Sat 12:06–13:57 |
| 04 Saturday Christian | Sat 14:05–15:36 |
| 01 Sunday Christian | Sun 09:04–10:45 |
| 02 Sunday Matthew | Sun 10:53–12:03 |
| 03 Sunday Donnie | Sun 12:11–13:53 |
| 04 Sunday Matthew | Sun 14:01–15:51 (first log analysed in depth) |
| 05 Sunday Christian | Sun 16:10–17:02 |

Times come from the `Utc` column, so they are only as accurate as the Pi's clock.

RC reboots (RC fix gaps > 1 s while moving) were excluded where they mattered, typically by masking
−20 s / +40 s around each gap. Per log: 0, 11, 2, 17, 13, 9, 9, 0 (in the order of the per-log
table below).

## Methods

These definitions apply throughout.

- **Fix arrival.** A row where the source's lat or lon differs from the previous row. Its arrival
  time is that row's `Time`, which has ~17 ms resolution.
- **Moving.** Mean wheel speed > 8 m/s, unless stated otherwise.
- **Lag behind wheel speed.** Cross-correlate acceleration from the GPS speed against acceleration
  from the wheel speed (mean of the 4 wheels). Both are smoothed with a 0.3 s boxcar and
  differentiated on a 10 ms grid; the peak correlation gives the lag. This was done per 60 s window,
  keeping windows with correlation > 0.9 (the gpsd Doppler windows are typically 0.97–0.99).
  - This works well for gpsd's Doppler speed (`gps.speed`).
  - It does **not** work for speeds derived from positions: differentiating twice amplifies the
    quantization and arrival-time noise, giving correlations of ~0.13. For positions, two
    alternative methods were used (see "Absolute latency" below); both are low confidence.
  - Wheel speed has its own unknown delay (ABS module + CAN). All "lag behind wheel speed" figures
    are therefore relative, and probably understate the true GPS latency by a few tens of ms.
- **Car frame.** Both positions are interpolated onto a 50 Hz grid between arrivals. Heading comes
  from the mean of the two tracks over ±0.5 s. The RC − gpsd vector is split into longitudinal
  (+ = RC ahead) and lateral components.
- **Start/finish crossings.** Re-detected offline from `*.distanceFromStart` when it wraps from
  > 0.9 L to < 0.1 L, then interpolated between the two fix arrivals.

## Measurements

### 1. Update rate and arrival jitter

Arrival jitter is the deviation from a steady 10 Hz grid, fitted per 20 s window.

| | gpsd | RC |
|---|---|---|
| Fix rate while moving | 8.1–9.3 Hz per log (below 10 Hz: fixes are being lost) | 9.96–10.0 Hz in every log |
| Gaps > 150 ms | 3.3–9.1 % per log | 0.35–1.0 % |
| Gaps > 250 ms | 0.03–0.47 % | 0.00–0.05 % |
| Arrival jitter (std) | 19–28 ms | 12–13 ms |

### 2. RC coordinates are float32-quantized

- RC latitude moves in steps of exactly 3.81e-6° and longitude in steps of 7.63e-6°. These are the
  float32 spacing at 47° and 123°.
- That is a grid of ~0.42 m N–S × 0.58 m E–W, giving ±0.21 m / ±0.29 m of error. This was seen in
  every log.
- Because of it, 32–39 % of RC updates while moving change only lat or only lon (gpsd: ~1 %).
- The loss of precision happens upstream of CAN, inside the RC. The CAN field is an int32 at 1e-7
  and would be fine on its own. **It can't be fixed on the dash side.**

### 3. Relative lag and antenna offset (04 Sunday, in depth)

Along-track (`distanceFromStart`) difference vs speed, fitted while moving:

- **Free fit:** RC − gpsd = 0.087 s × v + 0.27 m. Residual std is 3.2 m, with heavy tails.
- **Per speed bin:** the equivalent lag is 68–88 ms.
- **In the car frame:** 0.109 s × v − 0.56 m.
- **With the antenna offset fixed at −1.75 m (RC behind):** the implied lag is 110–140 ms at 20–65
  m/s. Below 20 m/s the estimate is dominated by a drifting bias between the receivers (next bullet)
  and isn't meaningful.
- **Stationary:** the RC is 1.0–1.4 m behind (consistent with the antenna layout), but also 1.5–3 m
  to the side, which antenna placement can't explain. This is ordinary absolute-error disagreement
  between two standalone receivers.

  | Stationary period | Longitudinal | Lateral |
  |---|---|---|
  | t = 72–90 s | −0.96 m | −3.06 m |
  | t = 6826–7100 s | −1.43 m | −1.45 m |

- **Bias by track location:** after removing the lag, the along-track difference varies about
  ±1 m and cross-track about ±0.7 m by location. The overall mean cross-track difference is
  −0.13 m.
- **Over time:** the relative lag fitted per 10-minute block wandered between 62 and 130 ms.

The most robust relative number (see section 6) comes from crossings during healthy-gpsd periods:
the RC crosses 89 ms earlier on average. Correcting for the antenna offset (~30 ms at ~54 m/s
through start/finish) puts gpsd **~120 ms behind the RC when gpsd is healthy**.

Across the other logs the free along-track fit breaks down: intercepts of 4–6 m and slopes of
15–100 ms. That is because gpsd's lag varies by up to a second within a log, so a fixed-lag model
no longer fits.

### 4. Absolute latency (lag behind wheel speed)

| Signal | Lag | Confidence |
|---|---|---|
| gpsd Doppler `gps.speed`, healthy state | ~330–390 ms per minute | High (corr 0.97–0.99) |
| gpsd Doppler, degraded state | ~450 ms or ~1.3–1.5 s (bimodal) | High |
| gpsd position (04 Sunday) | 305–450 ms | Low (two methods disagree) |
| RC position (04 Sunday) | 220–320 ms | Low |
| Implied by the crossing regression (section 6) | RC ≈ 150 ms | Medium |

- **Position methods.** Method A: a speed-magnitude match, using chord length over 6 fix
  intervals. Method B: GPS along-track distance vs integrated wheel distance, with an affine fit
  per 20 s window.
- **Doppler vs position.** gpsd's Doppler and position lags are similar, so the delay is mostly
  shared by both (receiver filtering plus delivery) rather than specific to the speed measurement.
- **Even ~330 ms when healthy is large.** The suspected contributor is the Automotive dynamic
  model's filtering. Untested.
- **`analyze.py` caps the lag search at 0.8 s,** so its `dop_lag_med` and percentiles are
  understated for degraded logs. `deeper.py` searches up to 1.6 s and its per-minute numbers are
  the ones to trust.

### 5. Per-log summary

The minute columns come from `deeper.py`, using 60 s windows with correlation > 0.9. "Healthy"
means lag < 450 ms.

| Log | gpsd Hz | Median gpsd lag | Minutes healthy | Minutes > 1 s | Lap-diff std¹ | Laps differing > 0.5 s | Odometer lap scatter, gpsd / RC² |
|---|---|---|---|---|---|---|---|
| 02 Sat Matthew | 8.1 | 820 ms | 8 % | 42 % | 227 ms | 13 / 46 | 28 / 6 m |
| 03 Sat Donnie | 8.3 | 550 ms | 14 % | 4 % | 175 ms | 16 / 50 | 25 / 9 m |
| 04 Sat Christian | 9.3 | 380 ms | 76 % | 12 % | 101 ms | 4 / 45 | 18 / 5 m |
| 01 Sun Christian | 8.6 | 1120 ms | 0 % | 54 % | 239 ms | 17 / 36 | 32 / 7 m |
| 02 Sun Matthew | 8.2 | 770 ms | 8 % | 41 % | 215 ms | 9 / 31 | 29 / 6 m |
| 03 Sun Donnie | 8.7 | 950 ms | 20 % | 48 % | 227 ms | 7 / 51 | 26 / 12 m |
| 04 Sun Matthew | 9.2 | 370 ms | 99 % | 0 % | 82 ms | 1 / 56 | 6 / 6 m |
| 05 Sun Christian | 8.9 | 390 ms | 85 % | 2 % | 159 ms | 4 / 26 | (n = 2) |

1. Std of `lap_rc.lastTime − lap.lastTime` from the dash's own logged lap times, excluding pairs
   that differ by more than 0.5 s. The mean is within ±40 ms in every log.
2. Std of the wheel-odometer distance between each timer's consecutive crossings. Only laps between
   3800 and 4100 m were kept, so n is small (2–14 per log). **Supporting evidence only.**

The laps that differ by more than 0.5 s come in pairs of opposite sign (+0.6 then −0.55, and so
on). That is one late crossing making one lap long and the next short.

### 6. Crossing disagreement vs gpsd lag (all logs)

Offset = RC crossing time − gpsd crossing time, matched within 2 s and paired with gpsd's lag for
that minute.

- **Fit:** offset = −0.95 × gpsd_lag + 178 ms, r = −0.80, n = 120.
- **Healthy gpsd (lag < 420 ms):** mean −89 ms, std 75 ms, n = 45.

| gpsd lag bin | n | Mean offset | Std |
|---|---|---|---|
| ≤ 400 ms | 40 | −89 ms | 78 ms |
| 400–500 | 18 | −313 | 377 |
| 500–700 | 19 | −502 | 400 |
| 700–1000 | 15 | −604 | 367 |
| 1000–1300 | 6 | −1058 | 238 |
| 1300–1700 | 22 | −1096 | 285 |

Median speed at start/finish is ~54 m/s.

### 7. Within-stint behaviour

Per-minute series are printed by the snippet in [Reproducing](#reproducing).

- **Start of every stint:** 20–22 satellites used, 9.5–10 Hz, ~300–350 ms lag.
- **Degradation:** as the count rises to 27–31, the fix rate drops and the lag enters the bimodal
  ~450 ms / ~1.4 s regime. The two states alternate minute to minute.
- **Afternoon stints:** 14:00-onward stints mostly stayed healthy with 23–27 satellites. 04 Saturday
  still had a 1.4 s episode at 14:35–14:42 with 25 satellites, so "satellites used" isn't the whole
  story. The count that matters for GSV volume is satellites *in view*, which isn't logged.
- **Fix rate vs lag, pooled over minutes:**
  - Minutes at 9.0–10 Hz: lag median 355–370 ms, tightly clustered.
  - Minutes at 8.0–9.0 Hz: median 830–985 ms, IQR up to 1.35 s.
  - Minutes at ≤ 8 Hz: ~500–580 ms.
- **Not drivers:** CPU temperature (r = −0.15) and time of day alone (r = −0.07).

### 8. Lap-timer reconstruction (04 Sunday)

Crossings were recomputed offline from fix arrivals:

| Crossing time | Lap-diff std | Max |
|---|---|---|
| Stamped at fix arrival (≈ what the dash does) | 120 ms | 283 ms |
| Interpolated between the two fixes | 91 ms | 205 ms |

The dash's own logged lap-diff std for this log is ~82 ms, which is better than the offline
version. That is because the log only samples every ~17 ms. **Treat the improvement as directional,
not exact.**

### 9. Cold starts and mid-stint resets (all logs)

From `multi_log/resetscan.py`:
- **Cold start every stint:** the first gpsd fix arrives 25.0–25.2 s after logging starts in all
  8 logs, with only 13–19 satellites in the first minute, climbing over the next few. This fits
  a cold start each time (no backup cell fitted: no time, position or orbit data kept). It's
  also why every stint started out healthy.
- **No receiver resets mid-stint:** there were no moving 10 s windows with gpsd below 4 Hz. A
  reset would have dropped it to factory 1 Hz.

### 10. System clock (all logs)

From `multi_log/clockscan.py`, which looks for jumps in `Utc − Time` (system clock against the
logger's steady clock). In every log the system clock jumped forward exactly once, early on, and
never again:

| Log | Jump | Seconds after logging started |
|---|---|---|
| 01 Sun Christian | +2786 s (46 min) | 67 |
| 02 Sat Matthew | +2102 s (35 min) | 39 |
| 02 Sun Matthew | +195 s | 37 |
| 03 Sat Donnie | +374 s | 9 |
| 03 Sun Donnie | +176 s | 10 |
| 04 Sat Christian | +292 s | 10 |
| 04 Sun Matthew | +361 s | 11 |
| 05 Sun Christian | +336 s | 10 |

- **What's happening:** with no RTC battery, the Pi boots with a clock 3–46 minutes slow and NTP
  steps it once. Both were `systemd-timesyncd` (the image had no chrony): at boot it sets the clock
  to its saved time, the timestamp of `/var/lib/systemd/timesync/clock` (last sync or shutdown),
  then steps it when NTP answers.
- **With chrony instead** (now in the image build), that saved-time behaviour goes away. Without
  an RTC cell and without network, the clock starts at whatever the RTC reset to, possibly 1970,
  until the first GPS fix steps it. The ML2032 avoids that; for users without a cell,
  `fake-hwclock` restores a saved time at boot the way timesyncd did.
- **NTP, not GPS:** in five logs the jump came before the first GPS fix (~25 s), and the network is
  up before boot.
- **Side effects:**
  - Log filenames come from `system_clock::now()` when `Logger` starts (`src/log/logger.cpp:19`),
    before the jump, so they're minutes off.
  - The first 10–67 s of each log's `Utc` column is wrong.
- **Without network,** nothing would have corrected the clock at all.

## Interpretation

### Why the timers disagree, in order of size

1. **gpsd's variable delivery delay.** This dominates in 7 of 8 stints. A constant delay cancels out
   of lap times, but a change of Δ between two consecutive crossings shifts that lap by Δ.
2. **The dash's lap timer** (`src/laps/lap_timer.cpp`).
   - `update()` runs every frame with `steady_clock::now()` and holds the last position between
     fixes.
   - A crossing is therefore interpolated between the previous frame and the frame the new fix
     arrived in. In effect it gets the arrival time, so all arrival jitter passes straight into lap
     times.
   - The same applies to the distance-interval samples behind the delta/prediction.
3. **RC float32 quantization:** ±0.2–0.3 m.
4. **Receiver-to-receiver absolute bias:** ~1–3 m, drifting over minutes, so small between
   consecutive crossings.
5. **Antenna offset (~1.75 m):** constant, so it cancels from lap times. It shifts RC crossings
   ~30 ms later.

### Why the gpsd path degrades (likely, not proven)

**The link is over capacity.**
- 115200 baud ≈ 11.5 kB/s ≈ 1150 bytes per fix at 10 Hz.
- Rough NMEA budget per fix, using typical sentence lengths (not measured):

  | Sentences | Bytes |
  |---|---|
  | GGA + RMC + VTG + GLL | ~230 |
  | GSA, one per constellation (4 × ~65) | ~260 |
  | GSV, ~70 bytes per 4 satellites in view, per constellation | ~560 at ~25 in view; ~840 at ~40 in view |

- Total: **~1.0 kB per fix (fits) at ~25 in view, ~1.3 kB (doesn't fit) at ~40 in view.** That
  crossover lands where the logs go bad.
- The observed 15–20 % fix loss in the degraded state matches 15–20 % more data being generated
  than the link can carry.

**What doesn't fit cleanly:**
- **The size of the queue.** 1.4 s of queue at 115200 is ~16 kB buffered somewhere. That may be
  larger than the M10's transmit buffer; if so, the backlog is further down the chain (Pi serial
  driver, gpsd, or the dash's gpsd reader).
- **The two levels.** A single overfull queue should sit at one level. Instead there are two, and
  the ~450 ms state actually loses *more* fixes. Data may be discarded in different ways at
  different times (whole fixes vs individual sentences), or more than one buffer may be involved.

**Alternative cause, now strongly supported: the receiver was run far above its rated rate.**
- **The rated maximums** (MAX-M10S data sheet UBX-20035208 R08, Table 1; "minimum 98% fix rate"):

  | Constellations | Default | High performance |
  |---|---|---|
  | GPS + GAL + BDS B1I (factory default) | 3 Hz | 12 Hz |
  | GPS + GAL + GLO | 6 Hz | 16 Hz |
  | GPS + GAL + BDS B1C + GLO | 4 Hz | 10 Hz |
  | GPS + GAL | 10 Hz | 20 Hz |

- **What the weekend's setup was doing:** the old `configure_gps.sh` set 10 Hz and never touched
  the constellations, so the receiver most likely ran its factory set, GPS + GAL + BDS B1I, rated
  at 3 Hz. Satellites used reached 27–31, consistent with 3–4 constellations. That's roughly 3× its
  rated rate.
- **Caveat on the figures:** the 25 Hz information note (UBX-23006557, 2023) gives 10 Hz default
  for 3 constellations (GPS + GAL + GLO), where the newer datasheet (R08) gives 6 Hz. Neither
  source contradicts 3 Hz for the factory set with BeiDou B1I. The active constellations weren't
  logged, so "well above its rating" is likely but not certain.
- **What the manual says happens** (integration manual UBX-20053088 R05, section 2.1.7): running
  above the datasheet rate "may result in a reduced fix rate if a very large number of satellites
  is tracked". That is exactly the observed pattern: healthy at startup with few satellites, then
  lost fixes as the count rose.
- This doesn't explain the ~1.4 s delays by itself. The serial-link overload is probably still
  part of the picture, and the two may combine.
- The new configuration (GPS + Galileo at 10 Hz, or 20 Hz with high performance mode) is within
  the rated figures.

**Possible extra delay inside gpsd:** with NMEA, gpsd may hold a fix until it sees the next cycle's
first sentence, adding up to ~100 ms. This could account for part of the ~120 ms healthy-state gap
to the RC.

## Proposed fixes

### 1. Receiver configuration (biggest win)

**Status: implemented in `configure_gps.sh` (`cm5-dash-os`, `stage2-dash-hw/04-gps`), not yet
tested on hardware.**
- It finds the receiver's current baud rate (target rate first, which is what a soft reboot
  leaves, then 9600, then others) instead of trusting BBR.
- It applies the full configuration to RAM + BBR every run (BBR is insurance against a receiver
  reset without full power loss), then verifies by reading back from RAM/BBR and by watching the
  output for 2 s.
- It also enables NAV-SAT at 1 Hz so satellites in view get logged.
- Constellations are now GPS + Galileo + SBAS (WAAS/EGNOS), with GLONASS and BeiDou off. The
  constellation keys are written to RAM only when the running values differ, because changing
  them restarts the GNSS subsystem.
- It sets the datasheet maximum for GPS + Galileo: 20 Hz if high performance mode is enabled
  (checked with the integration manual's verification sequence), otherwise 10 Hz. It then
  confirms the receiver delivers that rate.
- It deliberately doesn't probe for the fastest rate that seems to work. At boot after a cold
  start few satellites are tracked, so a too-high rate can pass a short check and then degrade
  later, as the weekend's logs showed.
- High performance mode is a **one-time, irreversible OTP write** (integration manual
  UBX-20053088 R05, section 2.1.7, Table 8). The boot script never does it.
  `gps_enable_high_performance.py` (same step; installed in `/usr/local/sbin`) does:
  - By default it only checks and reports.
  - `--write` requires firmware SPG 5.10 and a typed confirmation, and does nothing if the
    setting is already present.
  - It sends the manual's Table 8 string, expects 2 ACKs, hardware-resets the receiver, and
    verifies with the manual's VALGET sequence.
  - It has been tested against a simulated receiver only.
- The baud rate stays at 115200: UBX output is ~1.3 kB/s at 10 Hz and ~2.6 kB/s at 20 Hz.
  Raising it to 460800/921600 is a one-line change worth at most ~7–8 ms per fix, and gpsd's `-s`
  option would have to match.
- `configure-gps.service` has `TimeoutStartSec=120`.

Why this configuration:
- **UBX NAV-PVT** is ~100 bytes per fix whatever the satellite count. It carries 1e-7° position,
  NED velocity, ground speed, heading, accuracy estimates, fix type, satellite count, and **iTOW**
  (the fix's exact GPS time).
- **NAV-EOE** should let gpsd emit each fix at the end of its epoch, rather than waiting for the
  next cycle as it may with NMEA (believed, not verified).
- **GPS + Galileo:** both are rated 1.5 m CEP and both are on L1. It's the only multi-constellation
  set rated for 10 Hz (20 Hz with high performance mode). It keeps roughly 16–20 satellites,
  against ~8–12 for GPS alone, which is much better geometry under obstruction.
- **SBAS (WAAS/EGNOS):** corrections for GPS. Its effect on the achievable rate isn't in the
  datasheet table. If fixes drop when the satellite count is high, try turning it off first.
- **10 Hz is the rated maximum for GPS + Galileo, not a figure with headroom.** The rating means
  at least 98% of fixes delivered, so expect up to ~2% lost.

**First run on hardware, check:**
- **Both starting states:** a cold power-up (factory 9600 baud) and a soft reboot (already at
  115200, UBX only).
- **Key names and value format:** whether `ubxtool` knows all the `CFG-SIGNAL-*` names, and
  whether `ubxtool -g` prints on/off values as `0`/`1` or `False`/`True` (the script accepts
  either).
- **gpsd channels:** whether gpsd still fills `gps.satellites` and `gps.eph` from UBX-only output.
  `GpsdChannelProvider` only updates satellites when gpsd sets `SATELLITE_SET`.
- **Fix rate over a session:** ~9.8–10 Hz all session (per-minute `hz` from `deeper.py`), with no
  drop as satellites rise.

**Optional diagnostic: which cause mattered more on the weekend?** Run one session with the *old*
constellations but UBX-only output at 10 Hz.
- **Still degrades as satellites rise:** the receiver's processor was the main problem.
- **Stays clean:** the serial link was.

Other tools for this: `ubxtool -p MON-COMMS` (TX buffer usage and overruns), `ubxtool -p MON-SYS`
(CPU load), and `gpspipe -r` byte counts. Re-run `multi_log/` on new logs, ideally in the morning,
when it was worst this weekend.

#### High performance mode (OTP)

Rated rates per the datasheet (UBX-20035208 R08) and the 25 Hz information note (UBX-23006557):

| | Default | High performance |
|---|---|---|
| Single GNSS (e.g. GPS only) | 18 Hz | 25 Hz |
| GPS + GAL | 10 Hz | 20 Hz |
| GPS + GAL + GLO | 10 Hz | 16 Hz |
| 4 GNSS | 5 Hz | 10 Hz |

These are the information note's figures. The datasheet's own table differs slightly for 3–4
constellations: 6 Hz and 4 Hz default (see "Interpretation").

- **What it is:** a higher CPU clock (192/96 MHz), set by an 18-byte write to OTP (integration
  manual UBX-20053088 R05, section 2.1.7, Table 8). "Changes made in the OTP configuration are
  permanent and cannot be reverted." It uses 18 of the 64 bytes of OTP.
- **Applicability:** documented for MAX-M10S-00B-01 on ROM SPG 5.10. Modules already shipped can
  take it; no firmware update is needed. No supply/core-voltage condition is listed for the
  MAX-M10S (the MAX-M10M datasheet lists V_CORE ≥ 1.35 V).
- **Cost:** a small increase in power. It survives power loss without a battery, because it's in
  OTP.
- **Not tried:** GPS-only at 25 Hz. It was rejected for now because ~8–12 satellites is too fragile
  under obstruction. Decide with NAV-SAT counts from Ridge.

#### gpsd setup

In the `cm5-dash-os` image build, `stage2-dash-hw/04-gps/files/gpsd`, installed as
`/etc/default/gpsd` (not yet built or tested):
- **`-p` (passive):** gpsd never reconfigures the receiver itself. Unlike `-b` (fully read-only),
  it still lets `ubxtool` send settings through gpsd, which the dynamic-model A/B test wants.
  Check that this gpsd version has `-p`; if not, use `-b`.
- **`-n`:** gpsd reads the receiver without waiting for a client, so it feeds chrony time even
  with nothing connected. This only helps if `gpsd.service` itself is enabled at boot, not just
  `gpsd.socket`.
- **No `-s` (fixed speed), reversing an earlier suggestion.** `configure-gps.service` is only
  `Wants=`, so if configuration ever fails the receiver may still be at factory 9600, and
  autobauding is what keeps GPS working then.
- Pin the gpsd version you've tested; its u-blox driver has changed between releases.

### 2. Dash: time crossings by GPS fix time

**Planned in detail in `docs/channel_sample_times.md`:** per-channel sample and arrival times, a
consistent multi-channel read for lat/lon/time, a `gps.time` channel, and a per-timer
`timeChannel`. Staged as channel base → CAN → CSV replay → lap timer → gpsd. The notes below are
the original summary.

- `GpsdChannelProvider` ignores `fix.time`. Publish it, e.g. as a `gps.time` channel or a
  side-channel to the timer. Note that lat and lon are also set non-atomically (separate `set()`
  calls); ~1 % of moving updates change only one of them. Minor, but worth fixing in the same
  change.
- `LapTimer` should act only on *new* fixes and interpolate crossings and distance-interval samples
  between consecutive fixes **using fix times**. Lap times then become pure differences in GPS time,
  so delivery delay and jitter drop out entirely, including the 1.4 s episodes.
- No clock sync is needed for lap times, since they only use differences between fix times. PPS
  plus chrony only matters for lining up GPS-timed samples with CAN channels in the log.
- Live displays (delta, predicted time) still show data that is as stale as the delivery path.

### 3. RC: add a timestamp

- CAN message 100 carries lat/lon only. Add GPS time, or at least a fix counter, so `lap_rc` can do
  the same as fix 2.
- The float32 quantization has to be fixed RC-side, if at all.

### 4. Optional: read UBX directly in the dash

**Decision so far: stay on gpsd.**
- **No hard blocker, and no meaningful inherent delay.** With UBX + NAV-EOE, gpsd's own share
  (serial read, decode, JSON, local socket, libgps) should be a few ms. Wire time is ~9 ms per
  NAV-PVT at 115200. The receiver's processing and filtering dominate, and bypassing gpsd doesn't
  change them.
- **gpsd gives you:** the fix timestamp (`fix.time`) that fix 2 needs, GPS time/PPS to chrony
  (needed to map fix times onto the Pi's clock for fusion), and sharing with `ubxtool`, `gpspipe`
  and `gpsmon`.
- **Costs of gpsd:** configuration is a separate pre-start step (or raw messages through gpsd);
  reset recovery means restarting gpsd; and NAV-PVT details gpsd doesn't map (e.g. speed accuracy,
  heading of vehicle vs heading of motion) are lost.
- **How to confirm gpsd's share:** once `fix.time` is logged and the clock is PPS-disciplined,
  arrival minus fix time is the whole delivery path.

**Going direct** would mean the dash owns the receiver: it reads NAV-PVT and re-applies the
configuration itself when the output looks wrong. The code needed is small (~300 lines as pure,
gtest-able functions in the `net/protocol` style): frame sync and checksum, NAV-PVT decode,
VALSET/VALGET encode, ACK/NAK, termios. Libraries considered:
- **[ubxlib](https://github.com/u-blox/ubxlib)** (official, C): has a native Linux port (CMake
  `linux.cmake`), configuration-value calls, position streaming and assistance support. It's a
  heavy framework, and would need building outside the strict `-Werror` flags.
- **[ubloxcfg](https://github.com/phkehl/ubloxcfg)** (C): configuration-value library plus
  parser and serial port code. Check NAV-PVT decoding and its licence before using it.
- **libubx, Ublox_Controller:** immature or incomplete.
- For a Python configurator instead of bash + `ubxtool`, **[pyubx2](https://pypi.org/project/pyubx2)**
  is the established library.

**Transport:** stay on UART. As far as known, the MAX-M10S offers only UART and I²C.
- **I²C is worse:** it's polled; it's ~30–40 kB/s at 400 kHz; ubxlib's README warns the Pi's
  Broadcom I²C mishandles the clock stretching u-blox needs (the CM5's RP1 may be fine, but
  that's untested); and gpsd doesn't normally read u-blox over I²C.
- **SPI** isn't on this module.

### 5. Configuration script implementation

`configure_gps.sh` drives a binary protocol by parsing `ubxtool`'s text output (`awk`/`grep`), and
starts a Python process per setting.
- **If staying on gpsd:** replace it with one Python script using pyserial (+ pyubx2). That's
  deterministic, takes a few seconds, and needs no build step.
- **If going direct:** C++ in the dash, which is the base for fix 4.

### 6. Receiver dynamic model A/B test

- **What to test:** Automotive (`CFG-NAVSPG-DYNMODEL=4`, current) against Airborne <4g (`8`, often
  used in motorsport, less smoothing but noisier). u-blox doesn't publish per-model filter
  response, so it has to be measured.
- **How:** alternate models between stints (or every ~10 min); `ubxtool` can change it live
  through gpsd. Measure lag vs wheel speed per minute with `deeper.py`, plus speed noise against
  wheel speed on straights.
- **Prerequisite:** do it after the receiver configuration fix, or compare only healthy minutes
  (≥ 9.3 Hz).
- **Road vs track:**
  - **On the road:** this gives a first answer (does Airborne clearly help or hurt), but road
    accelerations (~0.2–0.3 g) may not show what ~1 g braking does. Hard stops in a safe place,
    such as an empty lot or an autocross, get closer.
  - **Script changes for road logs:** `deeper.py` drops any minute below 8 m/s for >20% of it or
    with correlation < 0.9, which rejects most stop-and-go driving; lower those thresholds or
    mask the stops. Position-based checks need lat/lon converted directly, since `lap.positionX/Y`
    only exist within 10 km of the track.

### 7. Wheel-speed fusion for along-track position

`s(now) = s_gps(t_fix) + k · ∫[t_fix → now] wheel_speed dt`

- **What it does:** GPS fixes, stamped with fix time, correct the position; wheel speed (CAN,
  ~17 ms updates) carries it forward to now. `k` (tyre radius, ~1.7% front/rear difference) is
  learned online against GPS distance.
- **What it gives:** removes GPS delay from live displays and gives frame-exact crossings.
- **Needs:** fix 2's fix timestamps, a mapping from fix time to the Pi's clock (PPS + chrony, or an
  online delay estimate), and guards for wheel slip and lockup.
- **2-D version:** would want yaw rate, but `ANGV_YAW_DSC` and `ACLN_VEH_ACRO_DSC` are pinned at
  −102.4 and −51.2 in these logs (not sent, or decoded wrong).
- **Where to build it:** prototype in `rayreplay` against these logs. Validating crossings needs
  laps, so a track.
- **Hardware alternative:** a u-blox sensor-fusion receiver (e.g. ZED-F9R) that takes wheel speed.

### 8. Robustness

- **Runtime reset recovery.** If the receiver browns out (cranking) while the Pi doesn't, it comes
  back at 9600 / 1 Hz / NMEA, and nothing re-applies the configuration. Add a health check, e.g. a
  watchdog that restarts gpsd (which re-runs configure) when the fix rate is ~1 Hz or NMEA appears.
- **The dash's gpsd reader doesn't reconnect.** `GpsdChannelProvider::readLoop()` returns for
  good on connect failure or read error, so a gpsd restart loses GPS until the next config
  reload. Make it retry, like the network publisher does with its interface.
- **Faster cold starts.** TTFF is ~25 s every stint. The backup cell (fix 9) solves this with hot
  starts. Without it, the Pi could send time and last position at boot (UBX-MGA-INI) and keep and
  restore the orbit database (UBX-MGA-DBD; believed supported on the M10, not verified).

### 9. Time sync and the backup cell

**The cell.** The carrier board's coin-cell footprint is wired to both the CM5 RTC and the GPS
module's `V_BCKP`. Plan: a rechargeable **ML2032**, charged by the CM5 RTC's trickle charger.
- **Draw with the car off:** ~30 µA. That's 28 µA for the GPS in hardware backup mode (MAX-M10S
  datasheet R08, Table 17, at 3.3 V) plus a few µA for the CM5 RTC (not confirmed). With the car
  on, the GPS draws ~3 µA from it.
- **Capacity:** 65 mAh. 24 h off costs ~0.75 mAh (~1%); a week ~8%; a month ~33%; flat after
  ~3 months. Charging at a few mA replaces a day's use in ~15–20 min, so between sessions and
  across a race weekend it's effectively always full.
- **The off-season** is the only time it runs flat. Nothing breaks then: GPS cold-starts and the
  clock comes from NTP. Check Panasonic's datasheet on deep discharge; worst case, fit a fresh
  cell each season.
- **Charging:** `dtparam=rtc_bbat_vchg=3000000` (3.0 V) is in this repo's `util/config.txt`,
  **commented out**, until the boot config moves to the OS image (`cm5-dash-os`). Enable it only once an ML cell is fitted. **Never with a primary CR2032**: charging a
  non-rechargeable lithium cell is a fire hazard. The shared node also puts 3.0 V on the GPS's
  `V_BCKP`, which is within its 1.65–3.6 V range.
- **Heat:** ML cells, like CR2032s, are typically rated to ~60 °C; a parked car gets hotter.
  Check the specific cell.

**What the cell gives:**
- **GPS hot starts:** ~1 s to first fix (datasheet) instead of ~25 s, with full satellite count
  straight away. Orbit data stays valid for a few hours, so restarts after a driver change are hot.
- **Configuration kept across power-off.** The receiver comes back from BBR already configured.
  `configure_gps.sh` handles that: baud detection succeeds first try, and because the
  constellation settings already match, it skips the write that would restart satellite tracking
  and destroy the hot start.
- **Correct clock from boot,** so log filenames and the start of `Utc` are right, and it stays
  right when there's no network.

**Time sources, layered** (in the `cm5-dash-os` image build, `stage2-dash-hw/04-gps/files/gps.conf`,
installed as `/etc/chrony/conf.d/gps.conf`):
1. **RTC:** within seconds from boot.
2. **NTP via the modem,** when it's connected (Debian's default pools).
3. **GPS message time via gpsd** (`refclock SHM 0`): the fallback with no network.
   - Each fix is stamped with when its message *arrived*, so it's late by the receiver's
     processing plus serial transfer. chrony's `offset` compensates.
   - Expect roughly 1–10 ms once calibrated, if the delivery delay is steady. That should hold
     with UBX output at the rated rate; with the weekend's 0.3–1.5 s swings it would have been
     poor.
   - `delay 0.2` rates it as imprecise, so chrony prefers NTP when it's available.
4. **PPS** (commented out): microseconds, once the receiver's timepulse is wired to GPIO 26 and the
   overlay is enabled. Whether the timepulse is wired can't be told from the repo.

Debian's default `chrony.conf` already has `rtcsync` (keeps the RTC set from chrony) and
`makestep 1 3` (step at boot if more than 1 s off). Both are left as defaults.

**What this time sync is and isn't for:**
- **For:** correct wall-clock time, with or without network: log filenames, the `Utc` column,
  lining logs up afterwards.
- **Not for lap timing:** fix 2 needs no clock sync at all, since lap times are differences
  between GPS fix times.
- **Not for wheel-speed fusion (fix 7):** that needs fix time mapped to the dash's steady clock
  precisely. PPS does that; message-time sync isn't precise enough.

**To do on the car:**
- Fit the ML2032, then enable the charging line.
- Rebuild and flash the image, or apply the steps to the running Pi from a `cm5-dash-os` clone
  (`sudo ./apply-on-pi.sh stage2-dash-hw/00-deps stage2-dash-hw/04-gps`). `cm5-dash-os` now
  installs chrony (replacing systemd-timesyncd), python3-serial, the receiver configuration, gpsd's
  options and chrony's GPS source, and enables `gpsd.service`. (`ubxtool` comes with the `gpsd`
  package itself, so nothing extra is needed for the configure scripts.)
- **Calibrate `offset`** with both NTP and GPS available (`chronyc sources -v`,
  `chronyc sourcestats`): adjust until GPS reads ~0 against the NTP-synced clock. If it shows −X,
  add +X. Until then chrony may reject GPS while NTP is up.
- **RTC on the Pi:** check the clock is read from the RTC at boot and that `fake-hwclock`, if
  installed, isn't also setting it.
- **Logger:** consider naming the log file after the clock is synced, or recording the step in the
  log.

## Open questions

- Where the ~1.4 s queue lives, and why the lag is bimodal.
- Which constellations were active on the weekend (not logged; the factory set is most likely).
- Whether SBAS affects the achievable rate. It's not separated in the datasheet table.
- Satellites *in view* over time: NAV-SAT is now enabled at 1 Hz, so this becomes visible once the
  new configuration is running, if gpsd passes it through.
- Whether gpsd is currently reconfiguring the receiver on connect, and whether this version has
  `-p`.
- Whether gpsd passes time to chrony before the receiver has a fix. With hot starts this hardly
  matters.
- The calibrated chrony `offset` for GPS message time, and how steady it is.
- Whether the receiver's timepulse pin is wired to GPIO 26.
- How much of the healthy ~330 ms is the Automotive model's filtering (section 6).
- Wheel speed's own latency (unknown; it biases every absolute lag figure low).
- RC receiver model and settings, and its CAN transmit scheduling.
- Lap 2 of 04 Sunday (−0.6 s) and the last ~10 minutes of that log weren't investigated. Probably
  pit/RC-reboot related.

## Reproducing

Needs Python 3 with pandas and numpy (`apt install python3-pandas`). Scripts write their outputs
(`data.pkl`, `all_results.json`, `windows.pkl`) to the current directory, so **run them from a
scratch directory**. Paths below are relative to the repo root.

### All logs (`debugging/gps_scripts/multi_log/`)

Each script uses 4 processes and takes a few minutes.

```bash
python3 .../multi_log/analyze.py debugging/*.log    # per-log metrics table (section 5, partly 1–3)
python3 .../multi_log/deeper.py  debugging/*.log    # per-minute Doppler lag -> windows.pkl; hour/fix-rate tables; odometer check
python3 .../multi_log/crosslag.py debugging/*.log   # crossing offset vs gpsd lag (needs windows.pkl; section 6)
python3 .../multi_log/resetscan.py debugging/*.log  # time to first fix, early satellite count, mid-stint resets (section 9)
python3 .../multi_log/clockscan.py debugging/*.log  # system clock jumps (section 10)
```

These scripts assume track driving. For road logs, see section 6 of "Proposed fixes" for the
`deeper.py` thresholds to relax.

Per-minute series for section 7:

```bash
python3 -c "
import pandas as pd; W=pd.read_pickle('windows.pkl')
W['clock']=pd.to_datetime(W.utc,unit='s').dt.tz_localize('UTC').dt.tz_convert('America/Los_Angeles')
for log,g in W.groupby('log',sort=False):
    print(log); print(g.sort_values('t')[['clock','lag','hz','sats']].to_string(index=False))"
```

### One log in depth (`debugging/gps_scripts/single_log/`)

These were exploratory scripts for 04 Sunday. Start with `load.py <log>`, which writes `data.pkl`;
every other script reads it.

| Script | What it does |
|---|---|
| `rates.py` | Update intervals; one-coordinate changes |
| `laps.py` | Logged lap times, both timers, side by side |
| `raw.py` | Raw fix sequence (shows the float32 grid and the arrival phase) |
| `offset.py` | Along-track lag/offset regression; writes `aligned.npz` |
| `byloc.py` | Bias by track location and by 10-minute block (needs `aligned.npz`) |
| `jitter.py` | Arrival jitter vs a 10 Hz grid |
| `relap.py` | Crossing reconstruction: arrival-stamped vs interpolated |
| `carframe.py` | Longitudinal/lateral offset by speed; stationary periods |
| `abslag.py` | Method A position/Doppler lag vs wheel speed (crude) |
| `xcorr.py` | Acceleration cross-correlation lag (good for Doppler only) |
| `distlag.py` | Method B integrated-distance lag |
