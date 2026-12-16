#include <gtest/gtest.h>

#include "data/clock.h"
#include "laps/lap_timer.h"
#include "test_helpers.h"

#include <chrono>
#include <cstdlib>
#include <optional>
#include <vector>

using namespace std::chrono_literals;
using lap_timer::FindPositionResult;
using lap_timer::LapTimer;
using lap_timer::PositionRead;
using lap_timer::PositionSample;
using lap_timer::Vector2;

// =============================================================================
// TimeoutChannel::clear() — the primitive used by resetBests()
// =============================================================================

TEST(TimeoutChannelClearTest, ClearMakesValueUnavailable)
{
    data::TimeoutChannel channel("test", "", 60000, 0);
    channel.set(42.0);
    ASSERT_TRUE(channel.get().has_value());

    channel.clear();

    EXPECT_FALSE(channel.get().has_value());
}

TEST(TimeoutChannelClearTest, SetAfterClearRestoresValue)
{
    data::TimeoutChannel channel("test", "", 60000, 0);
    channel.set(1.0);
    channel.clear();
    ASSERT_FALSE(channel.get().has_value());

    channel.set(99.0);

    ASSERT_TRUE(channel.get().has_value());
    EXPECT_DOUBLE_EQ(channel.get().value(), 99.0);
}

TEST(TimeoutChannelClearTest, ClearOnFreshChannelIsNoOp)
{
    data::TimeoutChannel channel("test", "", 60000, 0);
    channel.clear();
    EXPECT_FALSE(channel.get().has_value());
}

// =============================================================================
// Fixture
// =============================================================================

class LapTimerTest : public ::testing::Test
{
protected:
    // Injected track position. Tests write this before each update() call.
    FindPositionResult mockPos_{0.003, 3.0, 0.0};

    // Set to false to simulate GPS dropout (getPosition returns nullopt).
    bool gpsValid_{true};

    // Set to false to simulate car off-track or in pits (findPosition returns nullopt).
    bool onTrack_{true};

    ControllableChannel resetChannel_{"reset", "", 0};

    // The frame time each update() is called with. Unless overridden below, it's also the fix's
    // sample time, so every update() carries a new fix -- the frame-per-fix case.
    std::chrono::steady_clock::time_point currentTime_{};

    // When set, the fix's sample time instead of currentTime_: hold it across several update()
    // calls to model frames that see the same fix again.
    std::optional<std::chrono::steady_clock::time_point> fixSampleTime_;

    // When set, the fix's time in the timer's time base (a "timeChannel", i.e. GPS time) instead
    // of its sample time.
    std::optional<std::chrono::steady_clock::time_point> fixTime_;

    // Set to true to simulate position channels that never read as one measurement.
    bool mismatch_{false};

    std::unique_ptr<LapTimer> makeTimer(data::Channel* resetCh = nullptr, std::string prefix = "lap")
    {
        return std::make_unique<LapTimer>(
            [this]() -> PositionRead
            {
                if (mismatch_)
                {
                    return {std::nullopt, true};
                }
                if (!gpsValid_)
                {
                    return {};
                }
                const auto sampleTime = fixSampleTime_.value_or(currentTime_);
                return {PositionSample{Vector2{0, 0}, sampleTime, fixTime_.value_or(sampleTime)}, false};
            },
            [this](Vector2) -> std::optional<FindPositionResult>
            {
                if (!onTrack_)
                {
                    return std::nullopt;
                }
                return mockPos_;
            },
            10.0,
            0.2,
            resetCh,
            std::vector<Vector2>{},
            std::move(prefix));
    }

    // Drive from just past start/finish through the full lap and cross the line.
    // Crossing distance is kept small (3 m) so the next lap's sampleDistanceIntervals
    // interpolation starts from a valid lastDistanceFromStart.
    //
    // Call count → effect:
    //   1st call: triggers first crossing → sets lapStartTime, lapCount = 1
    //   2nd call: triggers second crossing → records first lap time + best lap
    void driveOneLap(LapTimer& timer, std::chrono::milliseconds stepDuration = 100ms)
    {
        for (double f = 0.025; f <= 0.98; f += 0.005)
        {
            mockPos_ = {f, f * 1000.0, 0.0};
            timer.update(currentTime_);
            currentTime_ += stepDuration;
        }
        mockPos_ = {0.003, 3.0, 0.0};
        timer.update(currentTime_);
        currentTime_ += stepDuration;
    }

    void completeTwoLaps(LapTimer& timer, std::chrono::milliseconds stepDuration = 100ms)
    {
        driveOneLap(timer, stepDuration);
        driveOneLap(timer, stepDuration);
    }

    std::optional<double> get(LapTimer& timer, const std::string& name)
    {
        auto* c = timer.getChannel(name);
        return c ? c->get() : std::nullopt;
    }
};

// =============================================================================
// Channel output
// =============================================================================

TEST_F(LapTimerTest, TrackPositionChannelsAreUnavailableBeforeFirstUpdate)
{
    auto timer = makeTimer();

    EXPECT_FALSE(get(*timer, "lap.trackFraction").has_value());
    EXPECT_FALSE(get(*timer, "lap.distanceFromStart").has_value());
    EXPECT_FALSE(get(*timer, "lap.crossTrack").has_value());
    EXPECT_FALSE(get(*timer, "lap.number").has_value());
}

TEST_F(LapTimerTest, TrackPositionChannelsUpdateFromMockPosition)
{
    auto timer = makeTimer();
    mockPos_ = {0.42, 420.0, 1.5};

    timer->update(currentTime_);

    EXPECT_DOUBLE_EQ(get(*timer, "lap.trackFraction").value(), 0.42);
    EXPECT_DOUBLE_EQ(get(*timer, "lap.distanceFromStart").value(), 420.0);
    EXPECT_DOUBLE_EQ(get(*timer, "lap.crossTrack").value(), 1.5);
}

TEST_F(LapTimerTest, NoGps_DoesNotUpdateTrackChannels)
{
    auto timer = makeTimer();
    mockPos_ = {0.5, 500.0, 0.0};
    timer->update(currentTime_);
    currentTime_ += 100ms;
    ASSERT_DOUBLE_EQ(get(*timer, "lap.trackFraction").value(), 0.5);

    // GPS drops out; new mock position would push fraction to 0.8 if processed
    gpsValid_ = false;
    mockPos_ = {0.8, 800.0, 0.0};
    timer->update(currentTime_);

    // Channel not updated to 0.8 — either still stale at 0.5 or expired, never 0.8
    auto frac = get(*timer, "lap.trackFraction");
    EXPECT_TRUE(!frac.has_value() || frac.value() != 0.8);
}

TEST_F(LapTimerTest, OffTrack_DoesNotUpdateTrackFraction_ButDoesUpdateXYChannels)
{
    auto timer = makeTimer();
    mockPos_ = {0.5, 500.0, 0.0};
    timer->update(currentTime_);
    currentTime_ += 100ms;
    ASSERT_DOUBLE_EQ(get(*timer, "lap.trackFraction").value(), 0.5);

    // Car goes off-track; new position would give fraction 0.8 if findPosition succeeded
    onTrack_ = false;
    mockPos_ = {0.8, 800.0, 0.0};
    timer->update(currentTime_);

    // Track fraction not updated to 0.8 (off-track path skips it)
    auto frac = get(*timer, "lap.trackFraction");
    EXPECT_TRUE(!frac.has_value() || frac.value() != 0.8);

    // Raw X/Y position channels are still refreshed (GPS is valid even when off-track)
    EXPECT_TRUE(get(*timer, "lap.positionX").has_value());
    EXPECT_TRUE(get(*timer, "lap.positionY").has_value());
}

// =============================================================================
// Lap counting and current time
// =============================================================================

TEST_F(LapTimerTest, LapCountIsZeroBeforeFirstCrossing)
{
    auto timer = makeTimer();
    mockPos_ = {0.5, 500.0, 0.0};
    timer->update(currentTime_);

    ASSERT_TRUE(get(*timer, "lap.number").has_value());
    EXPECT_DOUBLE_EQ(get(*timer, "lap.number").value(), 0.0);
}

TEST_F(LapTimerTest, FirstCrossing_SetsLapCount1_NoTimeRecorded)
{
    auto timer = makeTimer();
    driveOneLap(*timer);

    // Published after the crossing is handled, so it changes on the fix that crossed the line
    EXPECT_DOUBLE_EQ(get(*timer, "lap.number").value(), 1.0);
    EXPECT_FALSE(get(*timer, "lap.lastTime").has_value());
    EXPECT_FALSE(get(*timer, "lap.bestTime").has_value());
}

TEST_F(LapTimerTest, SecondCrossing_RecordsFirstLapTime)
{
    auto timer = makeTimer();
    completeTwoLaps(*timer);

    EXPECT_TRUE(get(*timer, "lap.lastTime").has_value());
    EXPECT_GT(get(*timer, "lap.lastTime").value(), 0.0);
    EXPECT_TRUE(get(*timer, "lap.bestTime").has_value());
    EXPECT_DOUBLE_EQ(get(*timer, "lap.lastTime").value(), get(*timer, "lap.bestTime").value());
}

TEST_F(LapTimerTest, LapCountIncrementsEachCrossing)
{
    auto timer = makeTimer();

    driveOneLap(*timer);
    EXPECT_DOUBLE_EQ(get(*timer, "lap.number").value(), 1.0);

    driveOneLap(*timer);
    EXPECT_DOUBLE_EQ(get(*timer, "lap.number").value(), 2.0);

    driveOneLap(*timer);
    EXPECT_DOUBLE_EQ(get(*timer, "lap.number").value(), 3.0);
}

TEST_F(LapTimerTest, CurrentTime_NotSetBeforeFirstCrossing)
{
    auto timer = makeTimer();
    // Drive partway through a lap (high fraction, never crossing start/finish)
    mockPos_ = {0.5, 500.0, 0.0};
    timer->update(currentTime_);

    EXPECT_FALSE(get(*timer, "lap.currentTime").has_value());
}

TEST_F(LapTimerTest, CurrentTime_IncreasesEachFrameAfterFirstCrossing)
{
    auto timer = makeTimer();
    driveOneLap(*timer); // First crossing — lap clock starts

    // Drive a few steps and record current time at each
    mockPos_ = {0.1, 100.0, 0.0};
    timer->update(currentTime_);
    double t0 = get(*timer, "lap.currentTime").value();
    currentTime_ += 100ms;

    mockPos_ = {0.2, 200.0, 0.0};
    timer->update(currentTime_);
    double t1 = get(*timer, "lap.currentTime").value();

    EXPECT_GT(t1, t0);
}

// =============================================================================
// Best lap logic
// =============================================================================

TEST_F(LapTimerTest, FirstTimedLap_IsAlwaysBest)
{
    auto timer = makeTimer();
    completeTwoLaps(*timer);

    double bestAfterFirstTimedLap = get(*timer, "lap.bestTime").value();
    EXPECT_GT(bestAfterFirstTimedLap, 0.0);

    // Third lap is slower — best must not change
    driveOneLap(*timer, 300ms);

    EXPECT_DOUBLE_EQ(get(*timer, "lap.bestTime").value(), bestAfterFirstTimedLap);
}

TEST_F(LapTimerTest, FasterLap_UpdatesBestTime)
{
    auto timer = makeTimer();
    completeTwoLaps(*timer, 100ms); // Establishes first best

    double firstBest = get(*timer, "lap.bestTime").value();

    driveOneLap(*timer);       // Start third lap
    driveOneLap(*timer, 30ms); // Third crossing → new best (3× faster)

    EXPECT_LT(get(*timer, "lap.bestTime").value(), firstBest);
}

TEST_F(LapTimerTest, SlowerLap_PreservesExistingBest)
{
    auto timer = makeTimer();
    completeTwoLaps(*timer, 100ms);

    double firstBest = get(*timer, "lap.bestTime").value();

    driveOneLap(*timer);        // Start third lap
    driveOneLap(*timer, 300ms); // Third crossing → much slower, best unchanged

    EXPECT_DOUBLE_EQ(get(*timer, "lap.bestTime").value(), firstBest);
}

// =============================================================================
// Predicted time and delta
// =============================================================================

TEST_F(LapTimerTest, PredictedAndDelta_UnavailableDuringFirstTimedLap)
{
    auto timer = makeTimer();
    driveOneLap(*timer); // First crossing starts clock; no reference lap yet

    // Drive partway into the first timed lap
    for (double f = 0.1; f <= 0.5; f += 0.01)
    {
        mockPos_ = {f, f * 1000.0, 0.0};
        timer->update(currentTime_);
        currentTime_ += 100ms;
    }

    EXPECT_FALSE(get(*timer, "lap.predictedTime").has_value());
    EXPECT_FALSE(get(*timer, "lap.deltaFromBest").has_value());
}

TEST_F(LapTimerTest, PredictedAndDelta_AvailableOnLapAfterReferenceEstablished)
{
    auto timer = makeTimer();
    completeTwoLaps(*timer); // Sets up reference lap

    // Drive past the near-start dead zone into the second timed lap
    for (double f = 0.1; f <= 0.6; f += 0.01)
    {
        mockPos_ = {f, f * 1000.0, 0.0};
        timer->update(currentTime_);
        currentTime_ += 100ms;
    }

    EXPECT_TRUE(get(*timer, "lap.predictedTime").has_value());
    EXPECT_TRUE(get(*timer, "lap.deltaFromBest").has_value());
}

TEST_F(LapTimerTest, Delta_IsNegativeWhenAheadOfReference)
{
    auto timer = makeTimer();
    completeTwoLaps(*timer, 100ms); // Reference lap at 100 ms/step

    driveOneLap(*timer); // Cross start/finish to start third lap

    // Drive halfway through at 3× the reference speed
    for (double f = 0.1; f <= 0.6; f += 0.01)
    {
        mockPos_ = {f, f * 1000.0, 0.0};
        timer->update(currentTime_);
        currentTime_ += 30ms;
    }

    ASSERT_TRUE(get(*timer, "lap.deltaFromBest").has_value());
    EXPECT_LT(get(*timer, "lap.deltaFromBest").value(), 0.0);
}

TEST_F(LapTimerTest, Delta_IsPositiveWhenBehindReference)
{
    auto timer = makeTimer();
    completeTwoLaps(*timer, 100ms); // Reference lap at 100 ms/step

    driveOneLap(*timer); // Cross start/finish to start third lap

    // Drive halfway through at 3× slower than reference speed
    for (double f = 0.1; f <= 0.6; f += 0.01)
    {
        mockPos_ = {f, f * 1000.0, 0.0};
        timer->update(currentTime_);
        currentTime_ += 300ms;
    }

    ASSERT_TRUE(get(*timer, "lap.deltaFromBest").has_value());
    EXPECT_GT(get(*timer, "lap.deltaFromBest").value(), 0.0);
}

// =============================================================================
// Real-circuit edge cases
// =============================================================================

// Car comes to a stop at or near the start/finish line (e.g. grid, pit lane exit).
// The fraction stays below 0.1 for many frames; no false crossing should fire.
TEST_F(LapTimerTest, CarParkedAtStartFinish_NoFalseCrossings)
{
    auto timer = makeTimer();
    mockPos_ = {0.05, 50.0, 0.0};

    for (int i = 0; i < 200; ++i)
    {
        timer->update(currentTime_);
        currentTime_ += 100ms;
    }

    EXPECT_FALSE(get(*timer, "lap.lastTime").has_value());
    EXPECT_FALSE(get(*timer, "lap.bestTime").has_value());
}

// Car completes a full lap then loses GPS on the straight.  The lap clock must
// keep running; the crossing is still detected when GPS returns.
TEST_F(LapTimerTest, GpsLoss_MidLap_LapContinuesOnReturn)
{
    auto timer = makeTimer();
    driveOneLap(*timer); // First crossing: clock starts

    // Drive partway into second lap
    for (double f = 0.1; f <= 0.5; f += 0.005)
    {
        mockPos_ = {f, f * 1000.0, 0.0};
        timer->update(currentTime_);
        currentTime_ += 100ms;
    }

    // GPS drops out
    gpsValid_ = false;
    for (int i = 0; i < 20; ++i)
    {
        timer->update(currentTime_);
        currentTime_ += 100ms;
    }

    // GPS returns; continue to crossing
    gpsValid_ = true;
    for (double f = 0.5; f <= 0.98; f += 0.005)
    {
        mockPos_ = {f, f * 1000.0, 0.0};
        timer->update(currentTime_);
        currentTime_ += 100ms;
    }
    mockPos_ = {0.003, 3.0, 0.0};
    timer->update(currentTime_);

    EXPECT_TRUE(get(*timer, "lap.lastTime").has_value());
    EXPECT_TRUE(get(*timer, "lap.bestTime").has_value());
}

// Car goes off-track (e.g. excursion through a chicane, or pits) and returns.
// Lap must survive the gap and complete normally.
TEST_F(LapTimerTest, OffTrack_MidLap_LapContinuesOnReturn)
{
    auto timer = makeTimer();
    driveOneLap(*timer);

    for (double f = 0.1; f <= 0.5; f += 0.005)
    {
        mockPos_ = {f, f * 1000.0, 0.0};
        timer->update(currentTime_);
        currentTime_ += 100ms;
    }

    onTrack_ = false;
    for (int i = 0; i < 20; ++i)
    {
        timer->update(currentTime_);
        currentTime_ += 100ms;
    }

    onTrack_ = true;
    for (double f = 0.5; f <= 0.98; f += 0.005)
    {
        mockPos_ = {f, f * 1000.0, 0.0};
        timer->update(currentTime_);
        currentTime_ += 100ms;
    }
    mockPos_ = {0.003, 3.0, 0.0};
    timer->update(currentTime_);

    EXPECT_TRUE(get(*timer, "lap.lastTime").has_value());
    EXPECT_TRUE(get(*timer, "lap.bestTime").has_value());
}

// Five laps at varying speeds.  Best time must equal the fastest individual lap.
TEST_F(LapTimerTest, BestLap_IsPreservedAsTheFastestOverMultipleLaps)
{
    auto timer = makeTimer();

    // First crossing: start clock
    driveOneLap(*timer, 100ms);

    // Lap 1 (slow), Lap 2 (fast — becomes best), Lap 3 (slow), Lap 4 (medium)
    driveOneLap(*timer, 200ms); // Lap 1 recorded
    double lapAfterSlow = get(*timer, "lap.bestTime").value();

    driveOneLap(*timer, 50ms); // Lap 2 recorded (faster — new best)
    double bestAfterFast = get(*timer, "lap.bestTime").value();
    EXPECT_LT(bestAfterFast, lapAfterSlow);

    driveOneLap(*timer, 200ms); // Lap 3 (slow — best unchanged)
    EXPECT_DOUBLE_EQ(get(*timer, "lap.bestTime").value(), bestAfterFast);

    driveOneLap(*timer, 100ms); // Lap 4 (medium — best unchanged)
    EXPECT_DOUBLE_EQ(get(*timer, "lap.bestTime").value(), bestAfterFast);
}

// After a full lap, the car rejoins the track at high fraction (e.g. safety car
// restart after an incident).  Only one crossing per full loop — no phantom laps.
TEST_F(LapTimerTest, NoCrossingWhenFractionDoesNotDropBelow01)
{
    auto timer = makeTimer();
    driveOneLap(*timer); // First crossing

    // Drive from 0.5 to 0.99 without ever going through start/finish
    for (double f = 0.5; f <= 0.99; f += 0.005)
    {
        mockPos_ = {f, f * 1000.0, 0.0};
        timer->update(currentTime_);
        currentTime_ += 100ms;
    }

    // Still only lap 1 (no second crossing)
    EXPECT_FALSE(get(*timer, "lap.lastTime").has_value());
    EXPECT_DOUBLE_EQ(get(*timer, "lap.number").value(), 1.0);
}

// =============================================================================
// Reset channel
// =============================================================================

TEST_F(LapTimerTest, ResetChannelGoingNonzeroClearsBestLapData)
{
    auto timer = makeTimer(&resetChannel_);
    completeTwoLaps(*timer);
    ASSERT_TRUE(get(*timer, "lap.bestTime").has_value());

    resetChannel_.set(1.0);
    timer->update(currentTime_);

    EXPECT_FALSE(get(*timer, "lap.bestTime").has_value());
    EXPECT_FALSE(get(*timer, "lap.lastTime").has_value());
    EXPECT_FALSE(get(*timer, "lap.predictedTime").has_value());
    // lap.number is re-set to 0 in the same update (car is on-track)
    EXPECT_DOUBLE_EQ(get(*timer, "lap.number").value(), 0.0);
}

TEST_F(LapTimerTest, ResetIsEdgeTriggered_SustainedNonzeroDoesNotResetAgain)
{
    auto timer = makeTimer(&resetChannel_);
    completeTwoLaps(*timer);

    resetChannel_.set(1.0);
    timer->update(currentTime_);
    currentTime_ += 100ms;
    ASSERT_FALSE(get(*timer, "lap.bestTime").has_value());

    completeTwoLaps(*timer);
    ASSERT_TRUE(get(*timer, "lap.bestTime").has_value());

    // Channel still nonzero — must NOT wipe the new best
    timer->update(currentTime_);

    EXPECT_TRUE(get(*timer, "lap.bestTime").has_value());
}

TEST_F(LapTimerTest, ResetFiresAgainAfterChannelReturnedToZero)
{
    auto timer = makeTimer(&resetChannel_);
    completeTwoLaps(*timer);

    resetChannel_.set(1.0);
    timer->update(currentTime_);
    currentTime_ += 100ms;

    resetChannel_.set(0.0);
    timer->update(currentTime_);
    currentTime_ += 100ms;

    completeTwoLaps(*timer);
    ASSERT_TRUE(get(*timer, "lap.bestTime").has_value());

    resetChannel_.set(1.0);
    timer->update(currentTime_);

    EXPECT_FALSE(get(*timer, "lap.bestTime").has_value());
}

TEST_F(LapTimerTest, ResetChannelNulloptDoesNotTriggerReset)
{
    auto timer = makeTimer(&resetChannel_);
    completeTwoLaps(*timer);
    ASSERT_TRUE(get(*timer, "lap.bestTime").has_value());

    resetChannel_.clear(); // nullopt → treated as zero
    timer->update(currentTime_);

    EXPECT_TRUE(get(*timer, "lap.bestTime").has_value());
}

TEST_F(LapTimerTest, NoResetChannelConfigured_DataPersists)
{
    auto timer = makeTimer(nullptr);
    completeTwoLaps(*timer);
    ASSERT_TRUE(get(*timer, "lap.bestTime").has_value());

    for (int i = 0; i < 10; ++i)
    {
        timer->update(currentTime_);
        currentTime_ += 100ms;
    }

    EXPECT_TRUE(get(*timer, "lap.bestTime").has_value());
}

TEST_F(LapTimerTest, AfterReset_NewLapsAccumulate)
{
    auto timer = makeTimer(&resetChannel_);
    completeTwoLaps(*timer);

    resetChannel_.set(1.0);
    timer->update(currentTime_);
    currentTime_ += 100ms;
    resetChannel_.set(0.0);

    ASSERT_FALSE(get(*timer, "lap.bestTime").has_value());

    completeTwoLaps(*timer);

    EXPECT_TRUE(get(*timer, "lap.bestTime").has_value());
    EXPECT_GT(get(*timer, "lap.bestTime").value(), 0.0);
}

// =============================================================================
// Channel prefix — one timer per position source, running the same track
// =============================================================================

TEST_F(LapTimerTest, PrefixRenamesEveryPublishedChannel)
{
    auto timer = makeTimer(nullptr, "gps2");
    completeTwoLaps(*timer);

    for (const char* suffix : {".trackFraction",
                               ".distanceFromStart",
                               ".crossTrack",
                               ".positionX",
                               ".positionY",
                               ".number",
                               ".currentTime",
                               ".lastTime",
                               ".bestTime",
                               ".predictedTime",
                               ".deltaFromBest",
                               ".crossTrackDelta",
                               ".trackSpeed",
                               ".dDeltaDt"})
    {
        EXPECT_NE(timer->getChannel(std::string("gps2") + suffix), nullptr) << suffix;
        EXPECT_EQ(timer->getChannel(std::string("lap") + suffix), nullptr) << suffix;
    }

    EXPECT_EQ(timer->prefix(), "gps2");
    EXPECT_TRUE(get(*timer, "gps2.bestTime").has_value());
}

TEST_F(LapTimerTest, TwoTimersKeepSeparateLapState)
{
    auto slow = makeTimer(nullptr, "lap");
    auto fast = makeTimer(nullptr, "gps2");

    // The same lap driven twice, once at half the sample rate, so the two timers have to
    // disagree about the lap time -- neither can be reading the other's state.
    auto lapStart = currentTime_;
    completeTwoLaps(*slow, 200ms);

    currentTime_ = lapStart;
    completeTwoLaps(*fast, 100ms);

    auto slowBest = get(*slow, "lap.bestTime");
    auto fastBest = get(*fast, "gps2.bestTime");
    ASSERT_TRUE(slowBest.has_value());
    ASSERT_TRUE(fastBest.has_value());

    EXPECT_NEAR(*slowBest, 2 * *fastBest, 0.01);
    EXPECT_EQ(slow->getChannel("gps2.bestTime"), nullptr);
    EXPECT_EQ(fast->getChannel("lap.bestTime"), nullptr);
}

// findTimer() is how a track map picks the timer whose geometry it draws.
// =============================================================================
// Fixes, not frames
// =============================================================================

namespace
{

// Fractions one lap's fixes are at: 0.025, 0.030, ... 0.975, i.e. 191 fixes.
std::vector<double> lapFractions()
{
    std::vector<double> f;
    for (int i = 5; i <= 195; ++i)
    {
        f.push_back(i * 0.005);
    }
    return f;
}

} // namespace

// A fix held across frames isn't processed again: a frame that sees the same fix can't move the
// car, count a crossing, or record a profile sample, whatever the position source returns.
TEST_F(LapTimerTest, HeldFixIsNotReprocessed)
{
    auto timer = makeTimer();
    driveOneLap(*timer);

    mockPos_ = {0.95, 950.0, 0.0};
    fixSampleTime_ = currentTime_;
    timer->update(currentTime_);
    ASSERT_DOUBLE_EQ(get(*timer, "lap.trackFraction").value(), 0.95);

    // Later frames, same fix: a position that would be a crossing is ignored
    mockPos_ = {0.02, 20.0, 0.0};
    for (int i = 1; i <= 5; ++i)
    {
        timer->update(currentTime_ + i * 16ms);
    }

    EXPECT_DOUBLE_EQ(get(*timer, "lap.trackFraction").value(), 0.95);
    EXPECT_FALSE(get(*timer, "lap.lastTime").has_value());
}

// Fixes arrive at 10 Hz but are seen on 17 ms frames, so each fix is first seen up to a frame
// after it was measured, by a different amount each lap. Crossings interpolate between the fixes'
// own times, so the lap time is exact: 191 fixes x 100 ms.
TEST_F(LapTimerTest, CrossingsInterpolateBetweenFixesNotFrames)
{
    auto timer = makeTimer();
    const auto start = currentTime_;
    auto frame = start;
    int fixIndex = 0;

    auto driveLap = [&]()
    {
        for (double f : lapFractions())
        {
            const auto fixAt = start + fixIndex++ * 100ms;
            mockPos_ = {f, f * 1000.0, 0.0};
            fixSampleTime_ = fixAt;
            while (frame < fixAt)
            {
                frame += 17ms;
            }
            // Several frames see each fix before the next one is measured
            for (; frame < fixAt + 100ms; frame += 17ms)
            {
                timer->update(frame);
            }
        }
    };

    driveLap();
    driveLap(); // the 0.025 fix that starts it closes the out-lap
    driveLap();

    ASSERT_TRUE(get(*timer, "lap.lastTime").has_value());
    EXPECT_NEAR(get(*timer, "lap.lastTime").value(), 19.1, 1e-9);
    EXPECT_NEAR(get(*timer, "lap.bestTime").value(), 19.1, 1e-9);
}

// With a time channel, the timer measures in the fix's own (GPS) time: delivery jitter in when
// fixes arrive -- their sample times -- doesn't reach the lap time at all.
TEST_F(LapTimerTest, TimeBaseIsTheFixTimeNotItsArrival)
{
    auto timer = makeTimer();
    const auto start = currentTime_;
    const auto gpsEpoch = std::chrono::steady_clock::time_point{} + 1'700'000'000s;
    int fixIndex = 0;

    auto driveLap = [&]()
    {
        for (double f : lapFractions())
        {
            const int i = fixIndex++;
            // Arrival delayed by 0-450 ms, swinging back and forth as the gpsd lag did in the logs.
            // It changes by less than the fix period, so fixes still arrive in order.
            const auto arrival = start + i * 100ms + std::chrono::milliseconds(9 * std::abs(i % 100 - 50));
            mockPos_ = {f, f * 1000.0, 0.0};
            fixSampleTime_ = arrival;
            fixTime_ = gpsEpoch + i * 100ms;
            timer->update(arrival);
        }
    };

    driveLap();
    driveLap();
    driveLap();
    driveLap();

    EXPECT_NEAR(get(*timer, "lap.lastTime").value(), 19.1, 1e-6);
    EXPECT_NEAR(get(*timer, "lap.bestTime").value(), 19.1, 1e-6);
}

// Between fixes, currentTime counts up from the last fix on the dash's own clock.
TEST_F(LapTimerTest, CurrentTimeCountsUpBetweenFixes)
{
    auto timer = makeTimer();
    driveOneLap(*timer);

    mockPos_ = {0.1, 100.0, 0.0};
    fixSampleTime_ = currentTime_;
    timer->update(currentTime_);
    const double atFix = get(*timer, "lap.currentTime").value();

    timer->update(currentTime_ + 40ms);
    EXPECT_NEAR(get(*timer, "lap.currentTime").value(), atFix + 0.040, 1e-9);

    timer->update(currentTime_ + 90ms);
    EXPECT_NEAR(get(*timer, "lap.currentTime").value(), atFix + 0.090, 1e-9);
}

// Every channel published from a fix carries the fix's sample time, so they read together.
TEST_F(LapTimerTest, PublishedChannelsCarryTheFixSampleTime)
{
    auto timer = makeTimer();
    driveOneLap(*timer);

    const auto fixAt = currentTime_ - 30ms;
    mockPos_ = {0.1, 100.0, 1.5};
    fixSampleTime_ = fixAt;
    timer->update(currentTime_);

    for (const char* name : {"lap.trackFraction",
                             "lap.distanceFromStart",
                             "lap.crossTrack",
                             "lap.positionX",
                             "lap.trackSpeed",
                             "lap.number"})
    {
        SCOPED_TRACE(name);
        ASSERT_TRUE(timer->getChannel(name)->sample().has_value());
        EXPECT_EQ(timer->getChannel(name)->sample()->time, fixAt);
    }
}

// The fix time going backwards (a receiver reset) can't be timed across: the lap in progress is
// dropped rather than given a negative or garbage time, and timing resumes at the next crossing.
TEST_F(LapTimerTest, TimeGoingBackwardsAbandonsTheLap)
{
    auto timer = makeTimer();
    completeTwoLaps(*timer);
    const double best = get(*timer, "lap.bestTime").value();

    mockPos_ = {0.5, 500.0, 0.0};
    fixSampleTime_ = currentTime_;
    fixTime_ = std::chrono::steady_clock::time_point{} + 1s; // long before every earlier fix
    timer->update(currentTime_);
    currentTime_ += 100ms;
    fixSampleTime_.reset();
    fixTime_.reset();

    EXPECT_FALSE(get(*timer, "lap.currentTime").has_value());

    // currentTime_ is still ahead of the bogus time, so the next fix moves forward again
    driveOneLap(*timer); // crosses: starts a new lap
    driveOneLap(*timer); // crosses: times it

    EXPECT_GT(get(*timer, "lap.lastTime").value(), 0.0);
    EXPECT_DOUBLE_EQ(get(*timer, "lap.bestTime").value(), best);
}

// =============================================================================
// Mismatched position channels
// =============================================================================

TEST_F(LapTimerTest, PersistentMismatchIsReported)
{
    auto timer = makeTimer();
    mismatch_ = true;

    const auto start = currentTime_;
    timer->update(start);
    timer->update(start + LapTimer::kMismatchReportAfter - 1ms);
    EXPECT_FALSE(timer->problem().has_value());

    timer->update(start + LapTimer::kMismatchReportAfter);
    ASSERT_TRUE(timer->problem().has_value());
    EXPECT_NE(timer->problem()->find("\"lap\""), std::string::npos) << *timer->problem();
}

TEST_F(LapTimerTest, MismatchClearsOnAConsistentRead)
{
    auto timer = makeTimer();
    mismatch_ = true;
    timer->update(currentTime_);
    timer->update(currentTime_ + 5s);
    ASSERT_TRUE(timer->problem().has_value());

    mismatch_ = false;
    timer->update(currentTime_ + 6s);
    EXPECT_FALSE(timer->problem().has_value());
}

// No GPS isn't a mismatch: nothing to report, however long it lasts.
TEST_F(LapTimerTest, MissingPositionIsNotAMismatch)
{
    auto timer = makeTimer();
    gpsValid_ = false;
    timer->update(currentTime_);
    timer->update(currentTime_ + 1min);
    EXPECT_FALSE(timer->problem().has_value());
}

// =============================================================================
// makeLapTimer() on real channels
// =============================================================================

namespace
{

constexpr const char* kRidge = "../test_data/tracks/ridge_new/ridge.csv";

// A point on ridge (line 78 of the track file)
constexpr double kOnTrackLat = 47.256937;
constexpr double kOnTrackLon = -123.1862509;

} // namespace

TEST(MakeLapTimerTest, ReadsLatitudeAndLongitudeAsOneFix)
{
    TestChannelProvider gps;
    auto* lat = gps.addChannel("lat");
    auto* lon = gps.addChannel("lon");

    auto timer =
        lap_timer::makeLapTimer({{"trackPath", kRidge}, {"latitudeChannel", "lat"}, {"longitudeChannel", "lon"}}, gps);
    ASSERT_NE(timer, nullptr);

    const auto fix = data::Clock::now();
    lat->set(kOnTrackLat, fix, fix);
    lon->set(kOnTrackLon, fix, fix);
    timer->update();

    ASSERT_TRUE(timer->getChannel("lap.positionX")->sample().has_value());
    EXPECT_EQ(timer->getChannel("lap.positionX")->sample()->time, fix);
    EXPECT_TRUE(timer->getChannel("lap.trackFraction")->get().has_value());
}

// Latitude and longitude from different measurements -- different CAN messages, say -- never
// give a position, and the timer says so.
TEST(MakeLapTimerTest, MismatchedChannelsGiveNoPositionAndAreReported)
{
    TestChannelProvider gps;
    auto* lat = gps.addChannel("lat");
    auto* lon = gps.addChannel("lon");

    auto timer =
        lap_timer::makeLapTimer({{"trackPath", kRidge}, {"latitudeChannel", "lat"}, {"longitudeChannel", "lon"}}, gps);
    ASSERT_NE(timer, nullptr);

    const auto t = data::Clock::time_point{} + 1h;
    data::ReplayClock clock(t);
    lat->set(kOnTrackLat, t, t);
    lon->set(kOnTrackLon, t + 1ms, t);

    timer->update();
    EXPECT_FALSE(timer->getChannel("lap.positionX")->get().has_value());

    clock.advance(LapTimer::kMismatchReportAfter);
    timer->update();
    EXPECT_TRUE(timer->problem().has_value());
}

TEST(MakeLapTimerTest, TimeChannelSetsTheTimeBase)
{
    TestChannelProvider gps;
    auto* lat = gps.addChannel("lat");
    auto* lon = gps.addChannel("lon");
    auto* time = gps.addChannel("gpsTime");

    auto timer = lap_timer::makeLapTimer(
        {{"trackPath", kRidge}, {"latitudeChannel", "lat"}, {"longitudeChannel", "lon"}, {"timeChannel", "gpsTime"}},
        gps);
    ASSERT_NE(timer, nullptr);

    // The fix only counts when all three are from one measurement
    const auto fix = data::Clock::now();
    lat->set(kOnTrackLat, fix, fix);
    lon->set(kOnTrackLon, fix, fix);
    timer->update();
    EXPECT_FALSE(timer->getChannel("lap.positionX")->get().has_value());

    time->set(1'700'000'000.25, fix, fix);
    timer->update();
    EXPECT_TRUE(timer->getChannel("lap.positionX")->get().has_value());
}

TEST(MakeLapTimerTest, MissingTimeChannelFailsToBuild)
{
    TestChannelProvider gps;
    gps.addChannel("lat");
    gps.addChannel("lon");

    auto timer = lap_timer::makeLapTimer(
        {{"trackPath", kRidge}, {"latitudeChannel", "lat"}, {"longitudeChannel", "lon"}, {"timeChannel", "nope"}}, gps);

    EXPECT_EQ(timer, nullptr);
}

TEST(FindTimerTest, EmptyPrefixTakesTheFirstTimer)
{
    LapTimer first(nullptr, nullptr, 10.0, 0.2, nullptr, {}, "lap");
    LapTimer second(nullptr, nullptr, 10.0, 0.2, nullptr, {}, "gps2");
    std::vector<LapTimer*> timers{&first, &second};

    EXPECT_EQ(lap_timer::findTimer(timers, ""), &first);
    EXPECT_EQ(lap_timer::findTimer(timers, "lap"), &first);
    EXPECT_EQ(lap_timer::findTimer(timers, "gps2"), &second);
    EXPECT_EQ(lap_timer::findTimer(timers, "nope"), nullptr);
    EXPECT_EQ(lap_timer::findTimer({}, ""), nullptr);
}
