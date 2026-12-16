# Lap timer

How `src/laps/` turns a stream of GPS fixes into track position, lap times, and a live
prediction against the best lap. Three layers, each built on the one before:

1. **On-track localization** — where on the track is the car? (`coordinate_converter.h`,
   `track_file.*`, `track.*`)
2. **Lap timing** — when did the car cross the line, and how long did the lap take?
   (`lap_timer.cpp`, `LapTimer::update()`)
3. **Prediction** — how does this lap compare with the best one, right now?
   (`lap_timer.cpp`, the lap profiles)

```
 latitude ─┐ readConsistent()
 longitude ┼─► one fix ─► CoordinateConverter ─► Vector2 ─┬─► positionX / positionY
 time      ┘ (or none)    (lat/lon → local metres)        │
 (optional)                                               └─► TrackPositionFinder ─► trackFraction
                                                              (spline search)        distanceFromStart
                                                                                     crossTrack
                                                                       │
                               ┌───────────────────────────────────────┘
                               ▼
                 LapTimer::update(now), for a fix newer than the last one processed
                   ├─ trackSpeed          (d distance / dt, filtered)
                   ├─ start/finish crossing ─► number, currentTime, lastTime, bestTime
                   └─ lap profile vs best ─► predictedTime, deltaFromBest,
                                              crossTrackDelta, dDeltaDt
```

## Configuration

```json
"lap_timer": {
    "trackPath": "/home/pi/tracks/ridge.csv",
    "latitudeChannel": "GPS Latitude",
    "longitudeChannel": "GPS Longitude",
    "distanceIntervalM": 5,
    "filterTimeConstant": 1,
    "resetChannel": "LapResetButton",
    "timeChannel": "gps.time",
    "prefix": "lap"
}
```

| Key                  | Default     | Meaning                                                            |
|----------------------|-------------|--------------------------------------------------------------------|
| `trackPath`          | *required*  | CSV of `lat,lon` track points, in driving order                    |
| `latitudeChannel`    | `latitude`  | Channel supplying latitude in degrees                              |
| `longitudeChannel`   | `longitude` | Channel supplying longitude in degrees                             |
| `distanceIntervalM`  | `10`        | Spacing of lap-profile samples (see [Prediction](#3-prediction))   |
| `filterTimeConstant` | `0.2`       | EMA time constant in seconds for speed, delta and predicted time   |
| `timeChannel`        | none        | Each fix's own time in seconds (GPS time); see [2.6](#26-fixes-time-bases-and-mismatched-channels) |
| `resetChannel`       | none        | Rising edge (0 → non-zero) wipes all lap state                     |
| `prefix`             | `lap`       | Name prefix for every channel this timer publishes                 |

`lap_timer` may also be an array of these objects. `makeLapTimers()` builds one independent
`LapTimer` per entry — typically one per position source (gpsd vs a CAN GPS, say) against the
same track — and each publishes under its own `prefix`, so both sets of channels are logged side
by side and can be compared afterwards. An entry that fails to build (missing lat/lon channels,
unreadable track file) is logged and skipped; the others still run.

`main.cpp` calls `update()` on every timer once per frame. `replay.cpp` calls it once per CSV
row, with the replay clock (`data::ReplayClock`) set to the row's time, so a replay is
deterministic and runs at any speed; the unit tests drive the same entry point with synthetic
times. Either way, a call only *processes* anything when the position channels carry a fix the
timer hasn't seen yet (section 2.6): every crossing and profile sample is interpolated between
consecutive fixes, never between frames.

`app::validate()` warns about a timer whose latitude, longitude and time channels come from
different CAN messages, or from CAN and gpsd: those never read as one fix, so the timer would
never see a position. The timer reports the same thing on screen at runtime (section 2.6).

### Published channels

With the default prefix `lap`:

| Channel                  | Unit | Timeout  | Section                         |
|--------------------------|------|----------|---------------------------------|
| `lap.positionX`          | m    | 1 s      | Localization                    |
| `lap.positionY`          | m    | 1 s      | Localization                    |
| `lap.trackFraction`      |      | 1 s      | Localization                    |
| `lap.distanceFromStart`  | m    | 1 s      | Localization                    |
| `lap.crossTrack`         | m    | 1 s      | Localization                    |
| `lap.trackSpeed`         | m/s  | 1 s      | Lap timing                      |
| `lap.number`             |      | never    | Lap timing                      |
| `lap.currentTime`        | sec  | 1 s      | Lap timing                      |
| `lap.lastTime`           | sec  | never    | Lap timing                      |
| `lap.bestTime`           | sec  | never    | Lap timing                      |
| `lap.predictedTime`      | sec  | never    | Prediction                      |
| `lap.deltaFromBest`      | sec  | 1 s      | Prediction                      |
| `lap.crossTrackDelta`    | m    | 1 s      | Prediction                      |
| `lap.dDeltaDt`           |      | 1 s      | Prediction                      |

"Never" is really 24 hours (`kNoExpire`): those values describe completed laps and stay valid
however long the car sits in the pits. The 1-second channels describe the car's *current* state,
and go blank shortly after the position becomes unavailable.

Every channel except `currentTime` is set when a fix is processed, with that fix's sample time,
so they read consistently with each other (`data::readConsistent()`). `currentTime` is set every
frame (section 2.3).

---

## 1. On-track localization

Localization answers one question per fix: given a GPS fix, how far along the track is the car
(`distanceFromStart`, `trackFraction`) and how far to the side of the centreline
(`crossTrack`)? Everything later in the pipeline is expressed in terms of distance along the
track, so this layer is the foundation.

### 1.1 The track file

`loadTrackFile()` (`track_file.cpp`) reads a plain text file with one `lat,lon` pair per line.
Lines that don't parse as two numbers separated by a single character are silently skipped, so
a header row is harmless. Two properties of the file define the whole track model:

- **The first point is the start/finish line.** Distance along the track is measured from it, so
  `distanceFromStart == 0` and `trackFraction == 0` there. There is no separate "start line"
  setting — to move the line, rotate the file.
- **Point order is the direction of travel.** Distance increases from each point to the next, and
  the sign of `crossTrack` is defined relative to that direction.

The track is always treated as a closed loop: the last point joins back to the first. If the file
already repeats its first point at the end, the duplicate is dropped (`makeSplineSegments()`) so
the loop doesn't get a zero-length segment. Point-to-point stages are not supported.

Point spacing doesn't need to be uniform — the spline handles uneven spacing well (see below).
The test tracks in `test_data/tracks/` use 150–200 points for circuits of a few kilometres, i.e. a
point every 20–30 m, denser through corners.

### 1.2 Lat/lon → local metres

`CoordinateConverter` (`coordinate_converter.h`) is a local equirectangular projection anchored on
the track file's first point:

```
x = (lon − lon₀) · (40 075 017 / 360) · cos(lat₀)     metres east of the start point
y = (lat − lat₀) · (40 075 017 / 360)                 metres north of the start point
```

Over the few kilometres a circuit spans this is accurate to well under GPS noise — the error comes
from treating `cos(lat)` as constant across the track, which at mid latitudes amounts to a few
centimetres per kilometre of north–south extent. A spherical Earth is fine for the same reason.

The converter lives in the `TrackFile` alongside the converted points, and both the timer and the
track map share it. That is what guarantees `lap.positionX`/`lap.positionY` land in the same frame
as the geometry `TrackMap` draws from `LapTimer::trackPoints()`.

The position closure built in `makeLapTimer()` adds one sanity check: a converted point more than
**10 km** from the start point is rejected as a bad fix. The common case is a receiver reporting
`0,0` ("null island") before it has a lock, which would otherwise produce a position thousands of
kilometres away.

### 1.3 The spline model

A polyline through the track points would have kinks at every point: distance along it would be
fine, but the direction — which `crossTrack` depends on — would jump at every vertex, and the
closest-point projection would be discontinuous on the outside of every bend. So the points are
instead joined by a **centripetal Catmull-Rom spline** (`track.cpp`).

For a closed track of N points there are N segments. Segment *i* runs from point *i* to point
*i+1* and uses the points either side of it to set its tangents:

```
        P0 ─ ─ ─ P1 ━━━━━━━━━━ P2 ─ ─ ─ P3
     (point i-1) (point i)  (point i+1) (point i+2)

     the curve passes through P1 and P2; P0 and P3 only shape it
```

Indices wrap, so segment N−1 runs from the last point back to the first, and the curve is smooth
(C¹) through the start/finish point like everywhere else.

**Centripetal parameterization.** The knots are spaced by the *square root* of the distance
between control points (`computeKnot()`, α = 0.5), rather than uniformly (α = 0) or by distance
(α = 1). This is the variant that is guaranteed not to form cusps or self-intersections within a
segment and that follows the control polygon tightly when neighbouring points are unevenly spaced
— exactly the situation of a track file that is dense in corners and sparse on straights. A floor
of 0.001 on each knot interval protects against coincident points.

**Evaluation** uses the Barry–Goldman pyramid: three linear interpolations between control
points, two between those, one final one. `derivative()` differentiates the same pyramid
analytically (product rule at each level, then the chain rule from knot time back to the segment
parameter `u ∈ [0, 1]`). `evaluateAll()` computes position, first and second derivative in one
pass, sharing the intermediate terms, for the Newton iteration below. The reciprocals of all the
knot differences are precomputed in the constructor so that evaluation involves no divisions.

**Arc length.** Each segment tabulates its cumulative arc length — the integral of `|C′(u)|` — at
32 evenly spaced values of `u`, once at construction, with Simpson's rule over each interval
(`computeArcLength()`). The last entry is the segment's `arcLength`. Segments also store
`startDistance` (the cumulative length before them), and the finder stores the total lap length.

### 1.4 Finding the closest point on one segment

`SplineSegment::closestPoint()` finds the parameter `u` minimising the squared distance
`f(u) = |C(u) − p|²` from the car `p` to the curve:

1. **Seed** with the linear projection of `p` onto the chord `P1 → P2`, clamped to `[0, 1]`.
   Segments are short and gently curved, so this is already close.
2. **Refine** with Newton–Raphson on `f′(u) = 0`:

   ```
   f′(u)  ∝ (C − p) · C′
   f″(u)  ∝ C′ · C′ + (C − p) · C″
   u ← clamp(u − f′/f″, 0, 1)
   ```

   for at most 5 iterations, stopping early when the step drops below 10⁻⁶ or `f″` is
   degenerate.

Clamping means a point beyond either end of the segment reports `u = 0` or `u = 1` — which the
segment search uses as a signal that the car is really on a neighbour.

The returned distance is measured to the position from the last `evaluateAll()`, i.e. one Newton
step behind the returned `u`. Near convergence that step is sub-millimetre, so it doesn't matter
in practice.

### 1.5 Finding the right segment

Projecting onto *every* segment every frame would be wasteful, and worse, would be ambiguous on
tracks where two parts of the circuit run close together (a hairpin, parallel straights, a
crossover). `TrackPositionFinder::findPosition()` therefore searches **locally, starting from the
segment the car was on last time**, and walks forward:

```
current = lastSegment_  (segment 0 if there isn't one)
repeat up to N+5 times:
    r = current.closestPoint(car)
    if r.distance > 30 m:           skip — not near this segment; try the next
    remember r if it's the best so far
    if 0.1 < r.u < 0.9 and r.distance < 20 m:
                                    accept — squarely inside this segment
    if r.u ≥ 0.9:                   also try next(current), keep the better; stop
    if r.u ≤ 0.1:                   also try prev(current), keep the better; stop
    current = next(current)
if no candidate, or best distance > 20 m:
    lastSegment_ = none; return nullopt   (off track)
```

In steady state the car is on the same segment as last fix or the next one, so this costs one
to three `closestPoint()` calls. Checking the *previous* segment when `u` clamps to 0 covers the
car rolling backwards or GPS jitter across a segment boundary.

Because the search starts where the car was and only walks forward, it prefers continuity over
global nearness: when two parts of the track are both within 20 m, the one reached first going
forward from the last known position wins. That is the right answer while tracking continuously.
It is weaker on **reacquisition**: after the car has been off track (more than 20 m from the
centreline — the pits, a paddock, a GPS dropout that invalidated the position), `lastSegment_` is
cleared, the search restarts from segment 0, and on a track that folds back on itself the first
match could briefly be the wrong part of the circuit. It corrects itself once the car is clear of
the ambiguous area.

The thresholds are hard-coded: **30 m** to consider a segment at all, **20 m** to accept a
position. Anything further than 20 m from the centreline is "not on the track", which with a
typical circuit width of 10–15 m leaves room for GPS error and use of run-off, and in most places
excludes the pit lane.

### 1.6 Outputs

Given the winning segment and parameter `u`:

**Distance along the track**

```
distanceFromStart = segment.startDistance + segment.distanceAt(u)
trackFraction     = distanceFromStart / totalLength
```

`distanceAt(u)` is the arc length from the start of the segment to `u`: the table entry at or
below `u`, plus one more Simpson step from there to `u` itself. It is **not** `u · arcLength`. The
parameter doesn't advance at a constant rate along a Catmull-Rom curve — on a long segment between
short neighbours it runs slowly near the ends and fast in the middle. The timer used to assume it
did, and on `ridge_new` (a 314 m straight between 19 m and 9 m segments) that put
`distanceFromStart` up to 22 m off mid-straight. The warp was identical on every lap, so deltas
between laps were barely affected, but everything that reads distance as metres was: `trackSpeed`
and `dDeltaDt` (both derived from the change in distance), and any distance quoted against the
real track. Logs recorded before the fix carry that warp.

**Cross-track position**

```
crossTrack = cross(tangent, car − C(u))   = tangent.x · Δy − tangent.y · Δx
```

The signed perpendicular distance from the centreline: **positive to the left** of the direction
of travel, negative to the right. The tangent is the normalised `C′(u)`, but within 15% of either
end of a segment it is blended linearly towards the neighbouring segment's cached end tangent.
The spline is already C¹, so this doesn't fix a discontinuity in the curve itself; it guards
against the closest-point search flipping between two segments at a boundary and the sign of a
small cross-track value flickering with it.

**Position** — `positionX`/`positionY` are published before the track search runs, so they
remain valid while the car is off the track (e.g. showing it in the pits on the track map). The
three track-relative channels are only updated when the finder returns a position, and otherwise
time out after a second.

**Track map geometry** — `sampleSplinePath()` builds the same segments and samples 12 points per
segment for `TrackMap`, which then simplifies the path for its on-screen size. The map therefore
draws exactly the curve the timer projects onto.

---

## 2. Lap timing

`LapTimer::update(now)` runs once per frame (or per replay row). In order it:

1. checks the reset channel for a rising edge;
2. reads the position channels as one fix (section 2.6), noting a mismatch if they don't agree;
3. if the fix is new — its sample time is later than the last fix processed — processes it:
   1. localizes the car (section 1) — **if that fails, nothing else happens for this fix**, and
      all the "last sample" state is left untouched;
   2. computes track speed;
   3. if a lap is in progress, records the lap profile and updates the prediction (section 3);
   4. detects a start/finish crossing and closes out the lap;
   5. publishes `number`;
   6. stores this fix's fraction, time, distance, cross-track and speed as the "last sample";
4. publishes `currentTime`, counting up from the last fix if this frame had no new one.

A frame that sees the same fix again does nothing but step 4. Times in steps 3.2–3.6 are the
fix's time in the timer's time base (section 2.6), never the frame time.

### 2.1 Detecting the line

A crossing is a wrap of the track fraction from the end of the lap to the beginning:

```
lastLapFraction_ > 0.9   and   trackFraction < 0.1
```

i.e. the previous valid position was in the last 10% of the lap and this one is in the first 10%.
Using a window instead of "fraction decreased" means noise anywhere else on the track can't look
like a crossing: a small backwards step at mid-lap (0.50 → 0.49) is a decrease but doesn't
satisfy either condition, and a car parked just past the line never crosses
(`CarParkedAtStartFinish_NoFalseCrossings`). There is no hysteresis beyond that, though. A car
sitting *exactly on* the line with position noise flickering 0.999 ↔ 0.001 counts a crossing on
every forward flicker, each closing a very short "lap" (which then becomes the best lap). In
practice that only happens if the car stops on the line with a valid fix, and a reset clears it.

Because `lastLapFraction_` only updates on fixes with a valid position, the check works across
gaps: if GPS drops out at 0.95 and returns at 0.03, that still counts as a crossing, and its time
is still interpolated correctly (below). A gap is only a problem if it spans more than the
window — returning after 0.1 means the crossing is missed and the next lap time covers two laps.

Two consequences of this rule worth knowing:

- **Pit stops.** A pit lane more than 20 m from the track is "off track", so `lastLapFraction_`
  freezes at the pit entry. If the pit exit rejoins before 10% of the lap, the pass through the
  pits is timed as a normal (slow) lap. If it rejoins later than that, no crossing is seen and the
  lap in progress continues until the car next crosses the line.
- **Direction.** Only forward crossings count. Reversing back over the line (0.05 → 0.95) isn't
  a crossing, but driving forwards over it again afterwards is, so it closes the lap.

### 2.2 Interpolating the crossing time

The line is almost never exactly on a fix. The timer knows the fraction and time of the
previous fix and the current one, and linearly interpolates the moment the fraction passed
1.0 → 0.0:

```
lastResidual     = 1 − lastLapFraction_          distance left to the line before
interval         = lastResidual + trackFraction  total distance covered, across the wrap
startFinishFrac  = lastResidual / interval
crossTime        = lerp(lastSampleTime_, now, startFinishFrac)
```

So lap times have sub-fix resolution: their precision is limited by the accuracy of the positions
and times of the fixes either side of the line, not by the frame rate. The same interpolated
`crossTime` both ends one lap and starts the next, so no time is lost or double counted between
laps.

Until stage 4 of `docs/channel_sample_times.md`, `now` was the frame time: a held fix was
re-processed every frame, and a new fix was time-stamped with the frame that first saw it, so
each crossing was interpolated between the frame before the fix arrived and the frame it arrived
on. That put the frame-to-fix phase — up to a frame, different every lap — into every lap time.
Interpolating between the fixes' own times removes it. What's left depends on the time base:
with a `timeChannel`, nothing of the delivery; without one, the variation in delivery delay
between the two fixes either side of the line (section 2.6).

### 2.3 Closing a lap

On a crossing:

- **First crossing** (no lap in progress, `lapStartTime_` unset): this ends the out-lap.
  Nothing is timed; `lapCount_` becomes 1 and the lap starts at `crossTime`.
- **Every later crossing**: `lapTime = crossTime − lapStartTime_`. It is written to
  `lastTime`, logged to stdout (`[lap] Lap 3 time 92.417`), and if it is the first timed lap or
  faster than the best, it becomes `bestTime` and **the lap's profile becomes the new reference
  lap** for prediction. `lapCount_` increments.
- Either way the new lap starts at `crossTime`, its profile is cleared and seeded with a sample
  at distance 0, and the prediction filters are reset.

`lap.number` is therefore the lap currently being driven: 0 on the out-lap, 1 during the first
timed lap, and so on. It's published for every on-track fix, after the crossing check, so it
changes on the fix that crossed the line.

`lap.currentTime` is published every frame once a lap is in progress, as long as there's a fix
and the last one processed was on the track: the elapsed time at the last fix, plus how long ago
(on the dash's clock, `now`) that fix was processed. So it counts up smoothly between fixes rather
than stepping at the fix rate. It lags the true elapsed time by the fix's delivery delay, which
isn't visible on screen. It is not published on the out-lap, so a gauge shows blank rather than a
meaningless time.

### 2.4 Track speed

```
trackSpeed = EMA( Δ distanceFromStart / Δt )
```

This is speed **along the centreline**, derived from the track position — not the GPS receiver's
speed. It is the speed the prediction needs (section 3.4), because the prediction works in
distance along the track. It reads slightly differently from true ground speed whenever the car's
line is longer or shorter than the centreline (outside vs inside of a corner).

Fixes where distance went backwards (the wrap at the line, or jitter) don't feed the filter; they
carry its last value forward. Only new fixes are processed, so a display running faster than the
GPS no longer feeds zeros between real updates (before stage 4 it did, and relied on the EMA to
average them away).

The filter is `EmaFilter` (`utils/ema_filter.h`), a time-based exponential moving average:

```
α = 1 − exp(−Δt / τ)       filtered ← α · raw + (1 − α) · filtered
```

Computing α from the elapsed time makes the smoothing independent of the fix rate — the same τ
behaves the same whatever rate fixes arrive at. τ = 0 disables filtering.

### 2.5 Reset

If `resetChannel` is configured, a transition from zero/unavailable to non-zero calls
`resetBests()`. It's edge triggered: holding the button doesn't keep resetting, and an
unavailable channel counts as "not pressed". Reset clears the lap count, the lap in progress, the
last and best times, the reference profile, and all filters, and clears the `number`, `lastTime`,
`bestTime`, `predictedTime` and `dDeltaDt` channels immediately. The next crossing is treated as
the end of an out-lap again.

Lap state also lives only in memory. It doesn't survive a restart, nor a config reload or anything
else that rebuilds the `DashState` (including a network-channel epoch change), because those
construct new `LapTimer`s.

### 2.6 Fixes, time bases and mismatched channels

`docs/channel_sample_times.md` is the background; this is how the timer uses it.

**One fix.** `makeLapTimer()` reads latitude, longitude and (if configured) the time channel
with `data::readConsistent()`: the values only count as a fix if all of them carry the identical
sample time, i.e. came from one measurement — one gpsd report, one CAN frame, one CSV row (or row
group). Values from different measurements are never paired, so a position can't tear (one
coordinate from one fix, the other from the next).

**New fixes only.** The fix's sample time identifies it. `update()` processes a fix only if its
sample time is later than the last fix processed, so a display running faster than the GPS sees
each fix once, however many frames it's held for.

**Time base.** Everything the timer measures — crossings, lap times, elapsed times, track speed,
the profile — is in one time base, chosen per timer:

| `timeChannel` | Time base | What reaches lap times |
|---|---|---|
| set, e.g. `gps.time` | The fix's own time from the receiver | Nothing of the delivery: lap times are as exact as the fixes |
| absent | The position channels' sample time: when the fix was received (a CAN frame's kernel timestamp, a gpsd report's arrival) | The *change* in delivery delay between the fixes either side of the line. Constant delay cancels |

GPS time and the dash's steady clock have different epochs, but only differences are taken, so
they're never mixed. The one exception is `currentTime`'s count-up between fixes, which adds a
steady-clock interval to a time-base interval — both durations.

A fix whose time base goes *backwards* (a receiver reset) can't be timed across: the lap in
progress is abandoned (`currentTime` clears) and timing resumes at the next crossing. Best laps
are kept. A new fix at the *same* instant as the last is ignored.

**Mismatched channels.** If every position channel has a value but they keep failing to read as
one fix, they can never match — latitude and longitude from different CAN messages, say. After
`kMismatchReportAfter` (2 s) of that, `problem()` returns a message, which `main.cpp` shows in the
on-screen config banner, and which clears on the next consistent read. `app::validate()` catches
the cases the config alone reveals (CAN messages, CAN vs gpsd) before anything runs. No fix at all
(no GPS, expired channels) isn't a mismatch.

**Replaying logs.** A log written at a fixed rate repeats each fix on every row until the next
one. Replayed row by row, every row would look like a new fix — the frame-based behaviour this
section exists to avoid. Give the CSV provider a `sampleGroups` entry per GPS source (its
latitude and longitude columns), and repeated rows replay as the held fix they were.

---

## 3. Prediction

Once there is a best lap, the timer compares the lap in progress against it continuously and
publishes four channels:

| Channel           | Meaning                                                                    |
|-------------------|----------------------------------------------------------------------------|
| `deltaFromBest`   | Time gained/lost vs best lap at this point on track. **+ = behind.**       |
| `predictedTime`   | The lap time you'll get if the rest of the lap matches the best lap        |
| `crossTrackDelta` | Lateral offset from where you were at this point on the best lap. + = left |
| `dDeltaDt`        | Rate the delta is changing: + = losing time right now, − = gaining         |

All four are comparisons **at equal distance along the track**, not equal elapsed time. "How
long did it take me to get to this corner last time?" is what makes a delta meaningful; comparing
positions at equal times would say nothing useful.

### 3.1 Lap profiles

During every lap the timer records a **profile**: one `LapSample` each `distanceIntervalM` metres
(10 m by default), at the fixed distances 0, 10, 20, 30, … from the line.

```cpp
struct LapSample
{
    double elapsed;    // seconds since the lap started
    double crossTrack; // metres, + = left of centreline
    double speed;      // m/s along the centreline (filtered trackSpeed)
};
```

Entry *i* is the sample at distance `i · distanceIntervalM`, so a profile is indexed by distance
directly — no search is needed to look up a point in it.

GPS fixes don't land on those distances, so `sampleDistanceIntervals()` interpolates. For each
fix it emits a sample for every threshold passed since the previous fix, linearly interpolating
time, cross-track and speed between the previous and current fix:

```
   last sample                     current sample
   d = 47 m, t = 12.30 s           d = 73 m, t = 12.80 s
        │         │          │          │
        ●─────────┼──────────┼──────────●
                 50 m       60 m      70 m        three samples emitted:
                                                  50 m → 12.358 s, 60 m → 12.550 s,
                                                  70 m → 12.742 s
```

If the fixes are further apart than the interval — a slow GPS, or a gap while it dropped out —
several samples are emitted for one fix, and a gap is filled by a straight line between the fixes
either side of it. The profile therefore always has every entry up to the car's current distance.

When a lap turns out to be the new best, its profile is moved into `referenceLapProfile_` along
with its total time. The reference is always the best lap of the session; a slower lap's profile
is discarded.

### 3.2 Looking up the reference

`interpolateAtDistance(reference, d)` returns the reference lap's state at distance `d`:

```
i        = floor(d / interval)
fraction = (d − i · interval) / interval
result   = lerp(reference[i], reference[i+1], fraction)       (every field)
```

The reference profile doesn't quite reach the line: its last entry is the last threshold before
the crossing, up to one interval short of the full lap length. For distances beyond it the lookup
**extrapolates** linearly using the slope of the final interval. It's also what keeps the
comparison going if this lap's `distanceFromStart` reaches slightly further than the reference's
did.

### 3.3 Delta and predicted time

At the car's current distance `d` and elapsed time `t`, with `ref = interpolateAtDistance(d)`:

```
deltaFromBest = EMA( t − ref.elapsed )
predictedTime = EMA( bestLapTime − ref.elapsed + t )
```

The delta is how much later (positive) or earlier (negative) you arrived at this point than you
did on the best lap. The prediction assumes the remainder of the lap is driven exactly as on the
best lap: time so far, plus the best lap's time from here to the line. Algebraically
`predictedTime = bestLapTime + deltaFromBest`, and since both use the same filter settings and
are reset together they stay in exactly that relationship; they are two presentations of one
number.

Both are smoothed by EMA filters (`filterTimeConstant`) and those filters are reset at every
crossing, so a new lap's delta doesn't drag in the end of the last lap's. The prediction becomes
available on the first lap after a best lap has been set — i.e. the second timed lap — and is
blank until then.

### 3.4 Rate of change of delta

`dDeltaDt` says whether time is being gained or lost *at this moment*, which reacts well before
the accumulated delta visibly moves. Delta as a function of distance `s` is
`Δ(s) = t(s) − t_ref(s)`, and `dt/ds = 1/v`, so

```
dΔ/dt = (dΔ/ds) · (ds/dt) = (1/v − 1/v_ref) · v = 1 − v / v_ref
```

It is dimensionless — seconds lost per second driven. `+0.05` means you are losing 0.05 s every
second at the current speed ratio (5% slower than the best lap at this spot); `−0.1` means you are
10% faster. It compares the filtered current track speed with the reference lap's recorded speed
at the same distance, and is skipped when the reference speed is below 0.1 m/s to avoid dividing
by nearly zero.

### 3.5 Cross-track delta

```
crossTrackDelta = crossTrack − ref.crossTrack
```

How far left (+) or right (−) of your best-lap line you are at this point. It is not filtered;
the spline projection is already smooth. Paired with `dDeltaDt` it shows *why* time is being
gained or lost — a wider or tighter line through a corner compared with the best lap.

### 3.6 The first 20 metres

Both `sampleDistanceIntervals()` and `updatePredictedTime()` do nothing while
`distanceFromStart < 20 m`. This is about the ordering in `update()`: the profile and
prediction are updated *before* the crossing is detected. On the fix that crosses the line,
the distance has already wrapped to a few metres but `lapStartTime_` still belongs to the lap that
is ending, so without the guard it would record a sample at "distance 3 m, elapsed 91 s" and
publish a wildly wrong delta. The guard just delays sampling, it doesn't lose samples: on the
first fix past 20 m, the 10 m and 20 m entries are still filled in by interpolation from the
previous fix. The side effect is that for the first 20 m of each lap, `deltaFromBest` and
the others hold their last value from the previous lap, and `predictedTime` keeps showing the
previous lap's final prediction.

### 3.7 Choosing `distanceIntervalM` and `filterTimeConstant`

- **`distanceIntervalM`** trades resolution against memory. Between samples the reference lap is
  a straight line in (distance, time), so an interval much larger than the length of a braking
  zone blurs where exactly time is lost. At 10 m a 4 km lap is a 400-entry profile (~10 KB);
  there's little reason to go below a few metres, since GPS position noise dominates at that
  scale.
- **`filterTimeConstant`** trades responsiveness against noise, for speed, delta and prediction
  alike. It should exceed the GPS update period, since the filter only sees one value per fix —
  0.2 s suits a 10 Hz+ receiver; slower receivers or noisier positions want more, e.g. the 1 s
  used in `test_data/ridge_replay.json`.

---

## Where to look

| Question                                           | Code                                                      |
|----------------------------------------------------|-----------------------------------------------------------|
| Track file format, coordinate frame                | `track_file.cpp`, `coordinate_converter.h`                |
| Spline maths                                       | `SplineSegment` in `track.cpp`                            |
| Which segment am I on / off-track thresholds       | `TrackPositionFinder::findPosition()`                     |
| Order of operations each frame, line crossing      | `LapTimer::update()`, `LapTimer::processSample()`         |
| Reading a fix, time base, mismatches               | `readPosition()` in `lap_timer.cpp`, section 2.6          |
| Profile recording                                  | `LapTimer::sampleDistanceIntervals()`                     |
| Delta, prediction, dDeltaDt                        | `LapTimer::updatePredictedTime()`, `interpolateAtDistance()` |
| Config parsing, GPS sanity check                   | `makeLapTimer()`                                          |
| Behavioural spec                                   | `test/lap_timer_test.cpp`                                 |
