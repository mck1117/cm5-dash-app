#include <gtest/gtest.h>

#include "laps/lap_timer.h"
#include "test_helpers.h"

#include <chrono>

using namespace std::chrono_literals;
using lap_timer::FindPositionResult;
using lap_timer::LapTimer;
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
    std::chrono::steady_clock::time_point currentTime_{};

    std::unique_ptr<LapTimer> makeTimer(data::Channel* resetCh = nullptr, std::string prefix = "lap")
    {
        return std::make_unique<LapTimer>(
            [this]() -> std::optional<Vector2>
            {
                if (!gpsValid_)
                {
                    return std::nullopt;
                }
                return Vector2{0, 0};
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

    // lapNumberChannel_ is written at the top of update() before the crossing block
    // increments lapCount_, so it's one frame behind at the crossing instant.
    // One more update flushes the post-crossing count into the channel.
    timer->update(currentTime_);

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

    // One extra update after each crossing flushes the post-crossing lapCount
    // into the channel (see comment in FirstCrossing_SetsLapCount1 test).
    driveOneLap(*timer);
    timer->update(currentTime_);
    EXPECT_DOUBLE_EQ(get(*timer, "lap.number").value(), 1.0);

    driveOneLap(*timer);
    timer->update(currentTime_);
    EXPECT_DOUBLE_EQ(get(*timer, "lap.number").value(), 2.0);

    driveOneLap(*timer);
    timer->update(currentTime_);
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
