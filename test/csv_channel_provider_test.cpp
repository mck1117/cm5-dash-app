#include <gtest/gtest.h>

#include "app/config_validate.h"
#include "data/clock.h"
#include "io/csv_channel_provider.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace io;
using namespace data;
using namespace std::chrono_literals;

// skipMetadata() requires >= 5 columns to detect a header row.
// The units-row heuristic treats values with length <= 3 as potential units,
// so data values must be 4+ characters (e.g. "10.0" not "1.0") to avoid
// the first data row being consumed as a units row.

class CsvChannelProviderTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        tempDir_ = std::filesystem::temp_directory_path() /
                   ("csv_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(tempDir_);
    }

    void TearDown() override { std::filesystem::remove_all(tempDir_); }

    std::string writeFile(const std::string& name, const std::string& content)
    {
        auto path = tempDir_ / name;
        std::ofstream f(path);
        f << content;
        return path.string();
    }

    std::filesystem::path tempDir_;
};

// =============================================================================
// Basic parsing and stepping
// =============================================================================

TEST_F(CsvChannelProviderTest, BasicCsvParsing)
{
    auto path = writeFile("basic.csv",
                          "Time,A,B,C,D,E\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n"
                          "0.10,11.0,21.0,31.0,41.0,51.0\n");

    CsvChannelProvider csv(path);

    ASSERT_TRUE(csv.isValid());
    ASSERT_FALSE(csv.isFinished());

    auto t = csv.step();
    ASSERT_TRUE(t.has_value());
    EXPECT_DOUBLE_EQ(t.value(), 0.0);

    auto* a = csv.getChannel("A");
    auto* b = csv.getChannel("B");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_DOUBLE_EQ(a->get().value(), 10.0);
    EXPECT_DOUBLE_EQ(b->get().value(), 20.0);

    t = csv.step();
    ASSERT_TRUE(t.has_value());
    EXPECT_DOUBLE_EQ(t.value(), 0.1);
    EXPECT_DOUBLE_EQ(a->get().value(), 11.0);
    EXPECT_DOUBLE_EQ(b->get().value(), 21.0);
}

TEST_F(CsvChannelProviderTest, ChannelCreation)
{
    auto path = writeFile("channels.csv",
                          "Time,Speed,RPM,Temp,Pressure,Voltage\n"
                          "0.00,1000,3000,80.0,1.50,12.0\n");

    CsvChannelProvider csv(path);
    ASSERT_TRUE(csv.isValid());

    EXPECT_NE(csv.getChannel("Speed"), nullptr);
    EXPECT_NE(csv.getChannel("RPM"), nullptr);
    EXPECT_NE(csv.getChannel("Temp"), nullptr);
    EXPECT_NE(csv.getChannel("Pressure"), nullptr);
    EXPECT_NE(csv.getChannel("Voltage"), nullptr);
}

TEST_F(CsvChannelProviderTest, StepThroughAllRows)
{
    auto path = writeFile("rows.csv",
                          "Time,V,W,X,Y,Z\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n"
                          "0.10,11.0,21.0,31.0,41.0,51.0\n"
                          "0.20,12.0,22.0,32.0,42.0,52.0\n");

    CsvChannelProvider csv(path);
    ASSERT_TRUE(csv.isValid());

    auto t1 = csv.step();
    ASSERT_TRUE(t1.has_value());
    EXPECT_DOUBLE_EQ(t1.value(), 0.0);

    auto t2 = csv.step();
    ASSERT_TRUE(t2.has_value());
    EXPECT_DOUBLE_EQ(t2.value(), 0.1);

    auto t3 = csv.step();
    ASSERT_TRUE(t3.has_value());
    EXPECT_DOUBLE_EQ(t3.value(), 0.2);

    auto t4 = csv.step();
    EXPECT_FALSE(t4.has_value());
}

TEST_F(CsvChannelProviderTest, IsFinishedAfterAllRows)
{
    auto path = writeFile("finish.csv",
                          "Time,V,W,X,Y,Z\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n");

    CsvChannelProvider csv(path);
    ASSERT_TRUE(csv.isValid());

    EXPECT_FALSE(csv.isFinished());

    csv.step();
    EXPECT_FALSE(csv.step().has_value());
    EXPECT_TRUE(csv.isFinished());
}

TEST_F(CsvChannelProviderTest, Reset)
{
    auto path = writeFile("reset.csv",
                          "Time,V,W,X,Y,Z\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n"
                          "0.10,11.0,21.0,31.0,41.0,51.0\n");

    CsvChannelProvider csv(path);
    auto* v = csv.getChannel("V");
    ASSERT_NE(v, nullptr);

    csv.step();
    EXPECT_DOUBLE_EQ(v->get().value(), 10.0);
    csv.step();
    EXPECT_DOUBLE_EQ(v->get().value(), 11.0);
    EXPECT_FALSE(csv.step().has_value());

    csv.reset();

    EXPECT_FALSE(csv.isFinished());
    auto t = csv.step();
    ASSERT_TRUE(t.has_value());
    EXPECT_DOUBLE_EQ(t.value(), 0.0);
    EXPECT_DOUBLE_EQ(v->get().value(), 10.0);
}

// =============================================================================
// Skip fields
// =============================================================================

TEST_F(CsvChannelProviderTest, SkipFields)
{
    auto path = writeFile("skip.csv",
                          "Time,Keep,Skip,Also,Extra1,Extra2\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n");

    CsvChannelProvider csv(path, 0.0, 1.0, {"Skip"});
    ASSERT_TRUE(csv.isValid());

    EXPECT_NE(csv.getChannel("Keep"), nullptr);
    EXPECT_EQ(csv.getChannel("Skip"), nullptr);
    EXPECT_NE(csv.getChannel("Also"), nullptr);

    csv.step();
    EXPECT_DOUBLE_EQ(csv.getChannel("Keep")->get().value(), 10.0);
    EXPECT_DOUBLE_EQ(csv.getChannel("Also")->get().value(), 30.0);
}

// update() is the playback path raydash uses; skipped fields leave null channel slots behind.
TEST_F(CsvChannelProviderTest, SkipFieldsDuringRealtimePlayback)
{
    auto path = writeFile("skip_update.csv",
                          "Time,Keep,Skip,Also,Extra1,Extra2\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n");

    CsvChannelProvider csv(path, 0.0, 1.0, {"Skip"});
    ASSERT_TRUE(csv.isValid());

    csv.update();

    ASSERT_TRUE(csv.getChannel("Keep")->get().has_value());
    EXPECT_DOUBLE_EQ(csv.getChannel("Keep")->get().value(), 10.0);
    EXPECT_DOUBLE_EQ(csv.getChannel("Also")->get().value(), 30.0);
}

// =============================================================================
// Sample times
// =============================================================================

TEST_F(CsvChannelProviderTest, ChannelsFromOneRowShareSampleTime)
{
    auto path = writeFile("rowtime.csv",
                          "Time,A,B,C,D,E\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n"
                          "0.10,11.0,21.0,31.0,41.0,51.0\n");

    CsvChannelProvider csv(path);
    csv.step();
    auto t = csv.step();
    ASSERT_TRUE(t.has_value());

    for (const char* name : {"A", "B", "C", "D", "E"})
    {
        SCOPED_TRACE(name);
        auto s = csv.getChannel(name)->sample();
        ASSERT_TRUE(s.has_value());
        EXPECT_EQ(s->time, csv.sampleTimeOf(*t));
    }

    auto r = readConsistent<3>({csv.getChannel("A"), csv.getChannel("C"), csv.getChannel("E")});
    ASSERT_TRUE(r.has_value());
    EXPECT_DOUBLE_EQ((*r)[0].value, 11.0);
    EXPECT_DOUBLE_EQ((*r)[2].value, 51.0);
}

// Sample times are on the log's timeline: spaced as the rows are, however fast step() runs.
TEST_F(CsvChannelProviderTest, SampleTimesFollowRowTimes)
{
    auto path = writeFile("spacing.csv",
                          "Time,A,B,C,D,E\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n"
                          "0.25,11.0,21.0,31.0,41.0,51.0\n"
                          "60.25,12.0,22.0,32.0,42.0,52.0\n");

    CsvChannelProvider csv(path);
    auto* a = csv.getChannel("A");

    csv.step();
    auto t0 = a->sample()->time;
    csv.step();
    auto t1 = a->sample()->time;
    csv.step();
    auto t2 = a->sample()->time;

    EXPECT_EQ(t0, csv.sampleTimeOf(0.0));
    EXPECT_NEAR(std::chrono::duration<double>(t1 - t0).count(), 0.25, 1e-9);
    EXPECT_NEAR(std::chrono::duration<double>(t2 - t1).count(), 60.0, 1e-9);
}

// A channel with no value in the latest row keeps the previous row's sample, so it can be told
// apart from a new one -- and it doesn't read consistently with the channels that did update.
TEST_F(CsvChannelProviderTest, HeldValueKeepsItsOwnSampleTime)
{
    auto path = writeFile("held.csv",
                          "Time,Lat,Lon,C,D,E\n"
                          "0.00,47.25,-123.1,30.0,40.0,50.0\n"
                          "0.10,47.26,,31.0,41.0,51.0\n");

    CsvChannelProvider csv(path);
    auto* lat = csv.getChannel("Lat");
    auto* lon = csv.getChannel("Lon");

    csv.step();
    csv.step();

    EXPECT_EQ(lat->sample()->time, csv.sampleTimeOf(0.10));
    EXPECT_EQ(lon->sample()->time, csv.sampleTimeOf(0.00));
    EXPECT_DOUBLE_EQ(lon->get().value(), -123.1);
    EXPECT_FALSE((readConsistent<2>({lat, lon}).has_value()));
}

// Expiry follows the real clock, not the row time: a log whose times are far from now (Utc in
// ms, or hours in) is still live when played, and replaying faster than real time doesn't
// expire anything.
TEST_F(CsvChannelProviderTest, RowTimeDoesNotAffectExpiry)
{
    auto path = writeFile("far.csv",
                          "Time,A,B,C,D,E\n"
                          "36000.00,10.0,20.0,30.0,40.0,50.0\n"
                          "36100.00,11.0,21.0,31.0,41.0,51.0\n");

    CsvChannelProvider csv(path);
    auto* a = csv.getChannel("A");

    csv.step();
    ASSERT_TRUE(a->sample().has_value());
    EXPECT_EQ(a->sample()->time, csv.sampleTimeOf(36000.0));

    csv.step(); // 100 s later in the log, microseconds later in reality
    ASSERT_TRUE(a->sample().has_value());
    EXPECT_DOUBLE_EQ(a->sample()->value, 11.0);
}

// Playback rate changes when rows are played, not their sample times.
TEST_F(CsvChannelProviderTest, RealtimePlaybackUsesRowTimeAtAnyRate)
{
    auto path = writeFile("rate.csv",
                          "Time,A,B,C,D,E\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n"
                          "0.50,11.0,21.0,31.0,41.0,51.0\n");

    CsvChannelProvider csv(path, 0.0, 1000.0); // 0.5 s of log in 0.5 ms
    auto* a = csv.getChannel("A");

    csv.update();
    EXPECT_EQ(a->sample()->time, csv.sampleTimeOf(0.0));

    std::this_thread::sleep_for(5ms);
    csv.update();
    ASSERT_TRUE(csv.isFinished());
    EXPECT_DOUBLE_EQ(a->get().value(), 11.0);
    EXPECT_EQ(a->sample()->time, csv.sampleTimeOf(0.5));
}

// After a reset the replayed rows are new measurements: their sample times move on past every
// one given out before, keeping the rows' own spacing.
TEST_F(CsvChannelProviderTest, ResetMovesTimelineForward)
{
    auto path = writeFile("reset_time.csv",
                          "Time,A,B,C,D,E\n"
                          "5.00,10.0,20.0,30.0,40.0,50.0\n"
                          "5.20,11.0,21.0,31.0,41.0,51.0\n");

    CsvChannelProvider csv(path);
    auto* a = csv.getChannel("A");

    csv.step();
    csv.step();
    auto lastBeforeReset = a->sample()->time;

    csv.reset();
    csv.step();
    auto firstAfterReset = a->sample()->time;
    csv.step();
    auto secondAfterReset = a->sample()->time;

    EXPECT_GT(firstAfterReset, lastBeforeReset);
    EXPECT_EQ(firstAfterReset, csv.sampleTimeOf(5.0));
    EXPECT_NEAR(std::chrono::duration<double>(secondAfterReset - firstAfterReset).count(), 0.2, 1e-9);
}

TEST_F(CsvChannelProviderTest, NextRowTimeDoesNotAdvance)
{
    auto path = writeFile("peek.csv",
                          "Time,A,B,C,D,E\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n"
                          "0.10,11.0,21.0,31.0,41.0,51.0\n");

    CsvChannelProvider csv(path);

    EXPECT_EQ(csv.nextRowTime(), 0.0);
    EXPECT_EQ(csv.nextRowTime(), 0.0);
    EXPECT_FALSE(csv.getChannel("A")->get().has_value());

    EXPECT_EQ(csv.step(), 0.0);
    EXPECT_EQ(csv.nextRowTime(), 0.10);
    EXPECT_EQ(csv.step(), 0.10);
    EXPECT_FALSE(csv.nextRowTime().has_value());
    EXPECT_FALSE(csv.step().has_value());
}

// The time column is a channel like any other, so a replayed log keeps the original's times.
TEST_F(CsvChannelProviderTest, TimeColumnChannelCarriesRowTime)
{
    auto path = writeFile("timecol.csv",
                          "Time,A,B,C,D,E\n"
                          "12.345,10.0,20.0,30.0,40.0,50.0\n");

    CsvChannelProvider csv(path);
    auto* time = csv.getChannel("Time");
    ASSERT_NE(time, nullptr);

    csv.step();

    ASSERT_TRUE(time->get().has_value());
    EXPECT_DOUBLE_EQ(time->get().value(), 12.345);
    EXPECT_EQ(time->digits(), 3u);
    EXPECT_EQ(csv.getChannel("A")->digits(), 2u);
}

// How rayreplay drives it: data::now() set to each row's sample time before it plays. A channel
// that stops appearing in the log expires 500 ms of log time later, as it would have in the car.
TEST_F(CsvChannelProviderTest, ReplayClockExpiresOnLogTime)
{
    auto path = writeFile("replay_expiry.csv",
                          "Time,A,B,C,D,E\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n"
                          "0.40,11.0,,31.0,41.0,51.0\n"
                          "0.60,12.0,,32.0,42.0,52.0\n");

    CsvChannelProvider csv(path);
    auto* a = csv.getChannel("A");
    auto* b = csv.getChannel("B");
    ReplayClock clock(csv.sampleTimeOf(*csv.nextRowTime()));

    auto stepWithClock = [&]()
    {
        clock.set(csv.sampleTimeOf(*csv.nextRowTime()));
        csv.step();
    };

    stepWithClock(); // 0.00
    EXPECT_TRUE(b->get().has_value());

    stepWithClock(); // 0.40: B last set 0.4 s ago, inside its 500 ms timeout
    EXPECT_TRUE(b->get().has_value());

    stepWithClock(); // 0.60: B last set 0.6 s ago
    EXPECT_FALSE(b->get().has_value());
    ASSERT_TRUE(a->sample().has_value());
    EXPECT_EQ(a->sample()->time, csv.sampleTimeOf(0.60));
}

// =============================================================================
// Sample groups
// =============================================================================

// A log written at a fixed rate repeats a GPS fix on every row until the next one arrives. In a
// sample group, rows that only repeat it keep the fix's own sample time.
TEST_F(CsvChannelProviderTest, SampleGroupHoldsSampleTimeUntilAValueChanges)
{
    auto path = writeFile("groups.csv",
                          "Time,Lat,Lon,Rpm,D,E\n"
                          "0.00,47.25,-123.10,3000,40.0,50.0\n"
                          "0.02,47.25,-123.10,3100,40.0,50.0\n"
                          "0.04,47.25,-123.10,3200,40.0,50.0\n"
                          "0.10,47.26,-123.11,3300,40.0,50.0\n");

    CsvChannelProvider csv(path, 0.0, 1.0, {}, {{"Lat", "Lon"}});
    auto* lat = csv.getChannel("Lat");
    auto* lon = csv.getChannel("Lon");
    auto* rpm = csv.getChannel("Rpm");

    csv.step();
    EXPECT_EQ(lat->sample()->time, csv.sampleTimeOf(0.00));

    csv.step();
    csv.step();
    EXPECT_EQ(lat->sample()->time, csv.sampleTimeOf(0.00));
    EXPECT_EQ(lon->sample()->time, csv.sampleTimeOf(0.00));
    EXPECT_EQ(rpm->sample()->time, csv.sampleTimeOf(0.04)) << "ungrouped columns get every row's time";
    EXPECT_TRUE((readConsistent<2>({lat, lon}).has_value()));

    csv.step();
    EXPECT_EQ(lat->sample()->time, csv.sampleTimeOf(0.10));
    EXPECT_EQ(lon->sample()->time, csv.sampleTimeOf(0.10));
}

// Two thirds of the RC's fixes change only one coordinate (float32 quantization). One changed
// column is a new measurement for the whole group, so the pair still reads consistently.
TEST_F(CsvChannelProviderTest, SampleGroupAdvancesWhenAnyColumnChanges)
{
    auto path = writeFile("groups_one.csv",
                          "Time,Lat,Lon,C,D,E\n"
                          "0.00,47.25,-123.10,30.0,40.0,50.0\n"
                          "0.10,47.25,-123.11,30.0,40.0,50.0\n");

    CsvChannelProvider csv(path, 0.0, 1.0, {}, {{"Lat", "Lon"}});
    auto* lat = csv.getChannel("Lat");
    auto* lon = csv.getChannel("Lon");

    csv.step();
    csv.step();

    auto r = readConsistent<2>({lat, lon});
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ((*r)[0].time, csv.sampleTimeOf(0.10));
    EXPECT_DOUBLE_EQ((*r)[0].value, 47.25);
    EXPECT_DOUBLE_EQ((*r)[1].value, -123.11);
}

// A blank means the value was unavailable when the log was written; its return is a new
// measurement even if the value is the same as before.
TEST_F(CsvChannelProviderTest, SampleGroupReturningAfterBlankIsNew)
{
    auto path = writeFile("groups_blank.csv",
                          "Time,Lat,Lon,C,D,E\n"
                          "0.00,47.25,-123.10,30.0,40.0,50.0\n"
                          "0.10,,,30.0,40.0,50.0\n"
                          "0.20,47.25,-123.10,30.0,40.0,50.0\n");

    CsvChannelProvider csv(path, 0.0, 1.0, {}, {{"Lat", "Lon"}});
    auto* lat = csv.getChannel("Lat");

    csv.step();
    csv.step();
    EXPECT_EQ(lat->sample()->time, csv.sampleTimeOf(0.00)) << "blank row sets nothing";
    csv.step();
    EXPECT_EQ(lat->sample()->time, csv.sampleTimeOf(0.20));
}

// A held value is still refreshed every row it's repeated on, so it doesn't expire while the log
// keeps carrying it -- only when the log stops.
TEST_F(CsvChannelProviderTest, HeldSampleGroupDoesNotExpire)
{
    std::string content = "Time,Lat,Lon,C,D,E\n";
    for (int i = 0; i <= 20; ++i)
    {
        content += std::to_string(i * 0.1) + ",47.25,-123.10,30.0,40.0,50.0\n";
    }
    auto path = writeFile("groups_held.csv", content);

    CsvChannelProvider csv(path, 0.0, 1.0, {}, {{"Lat", "Lon"}});
    auto* lat = csv.getChannel("Lat");
    ReplayClock clock(csv.sampleTimeOf(*csv.nextRowTime()));

    while (auto next = csv.nextRowTime())
    {
        clock.set(csv.sampleTimeOf(*next));
        csv.step();
    }

    ASSERT_TRUE(lat->sample().has_value()) << "2 s of repeats, 500 ms timeout";
    EXPECT_EQ(lat->sample()->time, csv.sampleTimeOf(0.0));
}

TEST_F(CsvChannelProviderTest, SampleGroupIgnoresUnknownColumns)
{
    auto path = writeFile("groups_unknown.csv",
                          "Time,Lat,Lon,C,D,E\n"
                          "0.00,47.25,-123.10,30.0,40.0,50.0\n"
                          "0.10,47.25,-123.10,31.0,40.0,50.0\n");

    CsvChannelProvider csv(path, 0.0, 1.0, {}, {{"Lat", "Nope", "Lon"}, {"AlsoNope"}});
    ASSERT_TRUE(csv.isValid());

    csv.step();
    csv.step();
    EXPECT_EQ(csv.getChannel("Lat")->sample()->time, csv.sampleTimeOf(0.00));
    EXPECT_EQ(csv.getChannel("C")->sample()->time, csv.sampleTimeOf(0.10));
}

TEST_F(CsvChannelProviderTest, FromConfigReadsSampleGroups)
{
    auto path = writeFile("groups_config.csv",
                          "Time,Lat,Lon,C,D,E\n"
                          "0.00,47.25,-123.10,30.0,40.0,50.0\n"
                          "0.10,47.25,-123.10,31.0,40.0,50.0\n");

    using nlohmann::json;
    json config = {{"file", path},
                   {"sampleGroups", json::array({json::array({"Lat", "Lon"})})},
                   {"skipFields", json::array({"E"})}};
    auto csv = CsvChannelProvider::fromConfig(config);
    ASSERT_TRUE(csv->isValid());
    EXPECT_EQ(csv->getChannel("E"), nullptr);

    csv->step();
    csv->step();
    EXPECT_EQ(csv->getChannel("Lat")->sample()->time, csv->sampleTimeOf(0.00));
}

// =============================================================================
// Delimiter detection
// =============================================================================

TEST_F(CsvChannelProviderTest, TabDelimited)
{
    auto path = writeFile("tabs.csv",
                          "Time\tA\tB\tC\tD\tE\n"
                          "0.00\t10.0\t20.0\t30.0\t40.0\t50.0\n"
                          "0.10\t11.0\t21.0\t31.0\t41.0\t51.0\n");

    CsvChannelProvider csv(path);

    ASSERT_TRUE(csv.isValid());
    csv.step();

    auto* a = csv.getChannel("A");
    auto* b = csv.getChannel("B");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_DOUBLE_EQ(a->get().value(), 10.0);
    EXPECT_DOUBLE_EQ(b->get().value(), 20.0);
}

// =============================================================================
// Quoted fields
// =============================================================================

TEST_F(CsvChannelProviderTest, QuotedFields)
{
    auto path = writeFile("quoted.csv",
                          "\"Time\",\"A\",\"B\",\"C\",\"D\",\"E\"\n"
                          "\"0.00\",\"10.0\",\"20.0\",\"30.0\",\"40.0\",\"50.0\"\n"
                          "\"0.10\",\"11.0\",\"21.0\",\"31.0\",\"41.0\",\"51.0\"\n");

    CsvChannelProvider csv(path);
    ASSERT_TRUE(csv.isValid());

    csv.step();
    auto* a = csv.getChannel("A");
    ASSERT_NE(a, nullptr);
    EXPECT_DOUBLE_EQ(a->get().value(), 10.0);
}

// =============================================================================
// Metadata skipping (AiM-style headers)
// =============================================================================

TEST_F(CsvChannelProviderTest, MetadataSkipping)
{
    auto path = writeFile("metadata.csv",
                          "\"Format\",\"AiM CSV File\"\n"
                          "\"Session\",\"Test Session\"\n"
                          "\"Vehicle\",\"Test Car\"\n"
                          "\"Racer\",\"Test Driver\"\n"
                          "\"Championship\",\"\"\n"
                          "\"Comment\",\"\"\n"
                          "\"Date\",\"Monday, January 1, 2026\"\n"
                          "\"Time\",\"12:00 PM\"\n"
                          "\"Sample Rate\",\"20\"\n"
                          "\"Duration\",\"100\"\n"
                          "\"Segment\",\"Session\"\n"
                          "\"Beacon Markers\",\"50\",\"100\"\n"
                          "\"Segment Times\",\"0:50.000\",\"0:50.000\"\n"
                          "\n"
                          "Time,Speed,RPM,Temp,Extra1,Extra2,Extra3,Extra4,Extra5,Extra6,Extra7,Extra8\n"
                          "0.00,100.0,3000,80.0,10.0,20.0,30.0,40.0,50.0,60.0,70.0,80.0\n"
                          "0.10,110.0,3500,82.0,10.0,20.0,30.0,40.0,50.0,60.0,70.0,80.0\n");

    CsvChannelProvider csv(path);

    ASSERT_TRUE(csv.isValid());

    auto* speed = csv.getChannel("Speed");
    ASSERT_NE(speed, nullptr);

    auto t = csv.step();
    ASSERT_TRUE(t.has_value());
    EXPECT_DOUBLE_EQ(t.value(), 0.0);
    EXPECT_DOUBLE_EQ(speed->get().value(), 100.0);
}

// =============================================================================
// Units row
// =============================================================================

TEST_F(CsvChannelProviderTest, UnitsRow)
{
    auto path = writeFile("units.csv",
                          "Time,Speed,RPM,Temp,Pressure,Voltage,Extra1,Extra2,Extra3,Extra4,Extra5,Extra6\n"
                          "s,km/h,rpm,deg,bar,V,m,g,%,A,#,mm\n"
                          "0.00,100.0,3000,80.0,1.50,12.0,10.0,20.0,30.0,40.0,50.0,60.0\n");

    CsvChannelProvider csv(path);

    ASSERT_TRUE(csv.isValid());

    auto* speed = csv.getChannel("Speed");
    ASSERT_NE(speed, nullptr);
    EXPECT_EQ(speed->units(), "km/h");

    auto* rpm = csv.getChannel("RPM");
    ASSERT_NE(rpm, nullptr);
    EXPECT_EQ(rpm->units(), "rpm");

    // Verify units row was consumed - first step should give data, not units
    auto t = csv.step();
    ASSERT_TRUE(t.has_value());
    EXPECT_DOUBLE_EQ(t.value(), 0.0);
    EXPECT_DOUBLE_EQ(speed->get().value(), 100.0);
}

// =============================================================================
// Time column detection
// =============================================================================

TEST_F(CsvChannelProviderTest, TimeColumnDetection_Time)
{
    auto path = writeFile("time_col.csv",
                          "Time,A,B,C,D,E,F,G,H,I,J\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0,60.0,70.0,80.0,90.0,100.0\n");

    CsvChannelProvider csv(path);
    ASSERT_TRUE(csv.isValid());

    auto t = csv.step();
    ASSERT_TRUE(t.has_value());
    EXPECT_DOUBLE_EQ(t.value(), 0.0);
}

TEST_F(CsvChannelProviderTest, TimeColumnDetection_Interval)
{
    // "Interval" should be treated as ms (timeScale_ = 0.001)
    auto path = writeFile("interval.csv",
                          "Interval,A,B,C,D,E,F,G,H,I,J\n"
                          "1000,10.0,20.0,30.0,40.0,50.0,60.0,70.0,80.0,90.0,100.0\n");

    CsvChannelProvider csv(path);
    ASSERT_TRUE(csv.isValid());

    auto t = csv.step();
    ASSERT_TRUE(t.has_value());
    EXPECT_DOUBLE_EQ(t.value(), 1.0); // 1000ms -> 1.0s
}

TEST_F(CsvChannelProviderTest, TimeColumnDetection_LowercaseT)
{
    auto path = writeFile("t_col.csv",
                          "t,A,B,C,D,E,F,G,H,I,J\n"
                          "0.50,10.0,20.0,30.0,40.0,50.0,60.0,70.0,80.0,90.0,100.0\n");

    CsvChannelProvider csv(path);
    ASSERT_TRUE(csv.isValid());

    auto t = csv.step();
    ASSERT_TRUE(t.has_value());
    EXPECT_DOUBLE_EQ(t.value(), 0.5);
}

TEST_F(CsvChannelProviderTest, TimeColumnDetection_FallbackToFirstColumn)
{
    auto path = writeFile("fallback.csv",
                          "Elapsed,A,B,C,D,E,F,G,H,I,J\n"
                          "2.00,10.0,20.0,30.0,40.0,50.0,60.0,70.0,80.0,90.0,100.0\n");

    CsvChannelProvider csv(path);
    ASSERT_TRUE(csv.isValid());

    auto t = csv.step();
    ASSERT_TRUE(t.has_value());
    EXPECT_DOUBLE_EQ(t.value(), 2.0);
}

// =============================================================================
// Empty/missing values
// =============================================================================

TEST_F(CsvChannelProviderTest, EmptyValues)
{
    auto path = writeFile("empty.csv",
                          "Time,A,B,C,D,E\n"
                          "0.00,,20.0,30.0,40.0,50.0\n"
                          "0.10,11.0,,30.0,40.0,50.0\n");

    CsvChannelProvider csv(path);
    ASSERT_TRUE(csv.isValid());

    auto* a = csv.getChannel("A");
    auto* b = csv.getChannel("B");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    csv.step();
    // A was empty on first row - TimeoutChannel starts expired, so get() returns nullopt
    EXPECT_FALSE(a->get().has_value());
    EXPECT_TRUE(b->get().has_value());
    EXPECT_DOUBLE_EQ(b->get().value(), 20.0);

    csv.step();
    EXPECT_TRUE(a->get().has_value());
    EXPECT_DOUBLE_EQ(a->get().value(), 11.0);
    // B was empty on second row, but still holds previous value (within 500ms timeout)
    EXPECT_TRUE(b->get().has_value());
}

// =============================================================================
// Invalid file
// =============================================================================

TEST_F(CsvChannelProviderTest, InvalidFile)
{
    CsvChannelProvider csv("/nonexistent/path/to/file.csv");
    EXPECT_FALSE(csv.isValid());
}

// =============================================================================
// Blank lines in data
// =============================================================================

TEST_F(CsvChannelProviderTest, BlankLinesSkipped)
{
    auto path = writeFile("blanks.csv",
                          "Time,V,W,X,Y,Z\n"
                          "0.00,10.0,20.0,30.0,40.0,50.0\n"
                          "\n"
                          "\n"
                          "0.10,11.0,21.0,31.0,41.0,51.0\n"
                          "\n"
                          "0.20,12.0,22.0,32.0,42.0,52.0\n");

    CsvChannelProvider csv(path);
    ASSERT_TRUE(csv.isValid());

    auto* v = csv.getChannel("V");
    ASSERT_NE(v, nullptr);

    auto t1 = csv.step();
    ASSERT_TRUE(t1.has_value());
    EXPECT_DOUBLE_EQ(v->get().value(), 10.0);

    auto t2 = csv.step();
    ASSERT_TRUE(t2.has_value());
    EXPECT_DOUBLE_EQ(t2.value(), 0.1);
    EXPECT_DOUBLE_EQ(v->get().value(), 11.0);

    auto t3 = csv.step();
    ASSERT_TRUE(t3.has_value());
    EXPECT_DOUBLE_EQ(t3.value(), 0.2);
    EXPECT_DOUBLE_EQ(v->get().value(), 12.0);

    EXPECT_FALSE(csv.step().has_value());
}

// =============================================================================
// Real data file
// =============================================================================

TEST_F(CsvChannelProviderTest, RealDataFile)
{
    CsvChannelProvider csv("../test_data/ridge_log.csv");

    ASSERT_TRUE(csv.isValid());

    // ridge_log.csv has many data columns
    auto channels = csv.getChannels();
    EXPECT_GT(channels.size(), 70u);

    auto* speed = csv.getChannel("GPS Speed");
    auto* rpm = csv.getChannel("RPM");
    ASSERT_NE(speed, nullptr);
    ASSERT_NE(rpm, nullptr);

    // Check units were parsed from the units row
    EXPECT_EQ(speed->units(), "km/h");
    EXPECT_EQ(rpm->units(), "rpm");

    // Step first row and verify values
    auto t = csv.step();
    ASSERT_TRUE(t.has_value());
    EXPECT_DOUBLE_EQ(t.value(), 0.0);
    EXPECT_NEAR(speed->get().value(), 6.7577, 0.001);
    EXPECT_NEAR(rpm->get().value(), 1498.0, 0.1);
}

// =============================================================================
// Config validation
// =============================================================================

TEST(CsvConfigValidation, SampleGroupsMustBeArraysOfNames)
{
    auto errorsFor = [](nlohmann::json groups)
    {
        nlohmann::json config = {{"providers", {{"csv", {{"file", "x.csv"}, {"sampleGroups", groups}}}}}};
        return app::validate(config).errors;
    };

    using nlohmann::json;
    EXPECT_TRUE(errorsFor(json::array({json::array({"a", "b"}), json::array({"c"})})).empty());
    EXPECT_FALSE(errorsFor("a").empty());
    EXPECT_FALSE(errorsFor(json::array({"a", "b"})).empty());
    EXPECT_FALSE(errorsFor(json::array({json::array({"a", 1})})).empty());
    EXPECT_FALSE(errorsFor(json::object({{"a", "b"}})).empty());
}
