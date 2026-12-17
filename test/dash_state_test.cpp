#include <gtest/gtest.h>

#include <algorithm>

#include "app/config_validate.h"
#include "app/dash_state.h"
#include "laps/lap_timer.h"
#include "resources/resources.h"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

using json = nlohmann::json;
using namespace app;

namespace
{

// skipMetadata() in CsvChannelProvider requires >= 5 columns to detect a header row, and its
// units-row heuristic treats values <= 3 characters as potential units -- see the comment atop
// csv_channel_provider_test.cpp. Keep this in sync with that shape so buildDashState() actually
// gets a working provider.
constexpr const char* kValidCsv = "Time,A,B,C,D,E\n"
                                  "0.00,10.0,20.0,30.0,40.0,50.0\n"
                                  "0.10,11.0,21.0,31.0,41.0,51.0\n";

json minimalConfig(const std::string& csvPath)
{
    return json{{"providers", {{"csv", {{"file", csvPath}}}}}};
}

} // namespace

class DashStateTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        tempDir_ = std::filesystem::temp_directory_path() /
                   ("dash_state_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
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
// validate()
// =============================================================================

TEST_F(DashStateTest, ValidMinimalConfigPassesValidation)
{
    auto csvPath = writeFile("valid.csv", kValidCsv);
    auto result = validate(minimalConfig(csvPath));

    EXPECT_TRUE(result.ok());
    EXPECT_TRUE(result.errors.empty());
}

TEST_F(DashStateTest, MissingProvidersIsReported)
{
    auto result = validate(json::object());

    EXPECT_FALSE(result.ok());
    ASSERT_FALSE(result.errors.empty());
    EXPECT_NE(result.errors[0].find("providers"), std::string::npos);
}

TEST_F(DashStateTest, MalformedTopLevelIsReported)
{
    auto result = validate(json::array({1, 2, 3}));

    EXPECT_FALSE(result.ok());
    ASSERT_FALSE(result.errors.empty());
}

TEST_F(DashStateTest, GaugeMissingWidthIsReported)
{
    json config = minimalConfig(writeFile("gauge.csv", kValidCsv));
    config["pages"] = json::array(
        {{{"name", "page1"},
          {"gauges", json::array({{{"center_x", 0.5}, {"center_y", 0.5}, {"height", 0.1}, {"channel", "A"}}})}}});

    auto result = validate(config);

    EXPECT_FALSE(result.ok());
    bool found = false;
    for (const auto& e : result.errors)
    {
        if (e.find("width") != std::string::npos)
        {
            found = true;
        }
    }
    EXPECT_TRUE(found);
}

TEST_F(DashStateTest, GaugeMissingChannelIsReported)
{
    json config = minimalConfig(writeFile("gauge2.csv", kValidCsv));
    config["pages"] = json::array(
        {{{"name", "page1"},
          {"gauges", json::array({{{"center_x", 0.5}, {"center_y", 0.5}, {"width", 0.1}, {"height", 0.1}}})}}});

    auto result = validate(config);

    EXPECT_FALSE(result.ok());
}

TEST_F(DashStateTest, UnknownGaugeTypeIsWarningNotError)
{
    json config = minimalConfig(writeFile("gauge3.csv", kValidCsv));
    config["pages"] = json::array({{{"name", "page1"},
                                    {"gauges",
                                     json::array({{{"center_x", 0.5},
                                                   {"center_y", 0.5},
                                                   {"width", 0.1},
                                                   {"height", 0.1},
                                                   {"channel", "A"},
                                                   {"type", "round_gauge"}}})}}});

    auto result = validate(config);

    EXPECT_TRUE(result.ok());
    EXPECT_FALSE(result.warnings.empty());
}

TEST_F(DashStateTest, MissingRaceCaptureDeviceIdIsReported)
{
    json config = minimalConfig(writeFile("rc.csv", kValidCsv));
    config["racecapture"] = json{{"host", "example.com"}};

    auto result = validate(config);

    EXPECT_FALSE(result.ok());
}

TEST_F(DashStateTest, BroadcastAndNetProviderValidate)
{
    json config = minimalConfig(writeFile("net.csv", kValidCsv));
    config["broadcast"] = json{{"interface", "eth0"}, {"port", 7373}, {"rate", 30}};
    config["providers"]["net"] = json{{"port", 7373}};

    auto result = validate(config);

    EXPECT_TRUE(result.ok()) << (result.errors.empty() ? "" : result.errors.front());
    EXPECT_TRUE(result.warnings.empty());
}

// Which interfaces exist is left to the publisher's constructor, so validate() accepts a name it
// can't check; everything about the shape of the section, it does check.
TEST_F(DashStateTest, MalformedBroadcastIsReported)
{
    auto csvPath = writeFile("broadcast.csv", kValidCsv);

    for (const json& broadcast : {json{{"interface", 5}},
                                  json{{"port", 0}},
                                  json{{"port", 70000}},
                                  json{{"port", "7373"}},
                                  json{{"rate", -1}},
                                  json{{"metadataRate", 0}},
                                  json::array()})
    {
        json config = minimalConfig(csvPath);
        config["broadcast"] = broadcast;

        EXPECT_FALSE(validate(config).ok()) << broadcast.dump();
    }
}

TEST_F(DashStateTest, MalformedNetProviderIsReported)
{
    for (const json& net : {json{{"port", 0}}, json{{"timeoutMs", -1}}, json{{"discoveryTimeoutMs", 0}}, json::array()})
    {
        json config = {{"providers", {{"net", net}}}};

        EXPECT_FALSE(validate(config).ok()) << net.dump();
    }
}

TEST_F(DashStateTest, MissingCsvFileIsReported)
{
    json config = {{"providers", {{"csv", json::object()}}}};

    auto result = validate(config);

    EXPECT_FALSE(result.ok());
}

TEST_F(DashStateTest, MissingLapTimerTrackPathIsReported)
{
    json config = minimalConfig(writeFile("lap.csv", kValidCsv));
    config["lap_timer"] = json{{"latitudeChannel", "lat"}};

    auto result = validate(config);

    EXPECT_FALSE(result.ok());
}

TEST_F(DashStateTest, LapTimerArrayIsValidatedEntryByEntry)
{
    json config = minimalConfig(writeFile("laps.csv", kValidCsv));
    config["lap_timer"] =
        json::array({{{"trackPath", "a.csv"}, {"prefix", "gpsd"}}, {{"latitudeChannel", "lat"}, {"prefix", "can"}}});

    auto result = validate(config);

    EXPECT_FALSE(result.ok());
    ASSERT_FALSE(result.errors.empty());
    EXPECT_NE(result.errors[0].find("lap_timer[1]"), std::string::npos) << result.errors[0];
    EXPECT_NE(result.errors[0].find("trackPath"), std::string::npos) << result.errors[0];
}

TEST_F(DashStateTest, TwoLapTimersWithDistinctPrefixesValidate)
{
    json config = minimalConfig(writeFile("laps2.csv", kValidCsv));
    config["lap_timer"] = json::array({{{"trackPath", "a.csv"}}, // defaults to "lap"
                                       {{"trackPath", "a.csv"}, {"prefix", "can"}}});

    EXPECT_TRUE(validate(config).ok());
}

// Both timers would publish "lap.bestTime" and collide in the channel manager.
TEST_F(DashStateTest, DuplicateLapTimerPrefixIsReported)
{
    json config = minimalConfig(writeFile("laps3.csv", kValidCsv));
    config["lap_timer"] =
        json::array({{{"trackPath", "a.csv"}, {"prefix", "can"}}, {{"trackPath", "a.csv"}, {"prefix", "can"}}});

    auto result = validate(config);

    EXPECT_FALSE(result.ok());
    ASSERT_FALSE(result.errors.empty());
    EXPECT_NE(result.errors[0].find("duplicate prefix"), std::string::npos) << result.errors[0];
}

// An unprefixed entry is "lap", so this is the same collision spelled differently.
TEST_F(DashStateTest, DuplicateDefaultLapTimerPrefixIsReported)
{
    json config = minimalConfig(writeFile("laps4.csv", kValidCsv));
    config["lap_timer"] = json::array({{{"trackPath", "a.csv"}}, {{"trackPath", "a.csv"}, {"prefix", "lap"}}});

    EXPECT_FALSE(validate(config).ok());
}

namespace
{

// CAN messages 100 (lat, lon) and 101 (time), plus gpsd
json gpsSourcesConfig()
{
    auto channel = [](const char* name, int bitpos)
    {
        return json{{"name", name}, {"bitpos", bitpos}, {"length", 32}};
    };
    json msg100 = {{"id", 100}, {"channels", json::array({channel("rc.lat", 0), channel("rc.lon", 32)})}};
    json msg101 = {{"id", 101}, {"channels", json::array({channel("rc.time", 0)})}};
    return json{{"providers",
                 {{"can", json::array({{{"interface", "can0"}, {"messages", json::array({msg100, msg101})}}})},
                  {"gpsd", json::object()}}}};
}

json timerOn(const char* lat, const char* lon)
{
    return json{{"trackPath", "ridge_new/ridge.csv"}, {"latitudeChannel", lat}, {"longitudeChannel", lon}};
}

bool anyWarningContains(const app::ValidationResult& result, const std::string& text)
{
    return std::any_of(result.warnings.begin(),
                       result.warnings.end(),
                       [&](const std::string& w) { return w.find(text) != std::string::npos; });
}

} // namespace

TEST_F(DashStateTest, LapTimerChannelsFromOneCanMessageValidate)
{
    json config = gpsSourcesConfig();
    config["lap_timer"] = timerOn("rc.lat", "rc.lon");

    auto result = validate(config);

    EXPECT_TRUE(result.ok());
    EXPECT_FALSE(anyWarningContains(result, "never read as one fix"));
}

TEST_F(DashStateTest, LapTimerChannelsFromDifferentCanMessagesWarn)
{
    json config = gpsSourcesConfig();
    config["lap_timer"] = timerOn("rc.lat", "rc.time");

    auto result = validate(config);

    EXPECT_TRUE(result.ok()) << "it builds; it just never times anything";
    EXPECT_TRUE(anyWarningContains(result, "CAN message 100 on can0"));
    EXPECT_TRUE(anyWarningContains(result, "CAN message 101 on can0"));
}

TEST_F(DashStateTest, LapTimerTimeChannelFromAnotherMessageWarns)
{
    json config = gpsSourcesConfig();
    config["lap_timer"] = timerOn("rc.lat", "rc.lon");
    config["lap_timer"]["timeChannel"] = "rc.time";

    auto result = validate(config);

    EXPECT_TRUE(anyWarningContains(result, "timeChannel"));
}

TEST_F(DashStateTest, LapTimerChannelsFromCanAndGpsdWarn)
{
    json config = gpsSourcesConfig();
    config["lap_timer"] = json::array({timerOn("gps.latitude", "gps.longitude"), timerOn("gps.latitude", "rc.lon")});
    config["lap_timer"][1]["prefix"] = "mixed";

    auto result = validate(config);

    EXPECT_TRUE(anyWarningContains(result, "lap_timer[1]"));
    EXPECT_FALSE(anyWarningContains(result, "lap_timer[0]"));
    EXPECT_TRUE(anyWarningContains(result, "gpsd"));
}

// A track that isn't a resource leaves that timer out at build time, so validate() says so.
TEST_F(DashStateTest, UnknownTrackWarns)
{
    json config = minimalConfig(writeFile("laps_track.csv", kValidCsv));
    config["lap_timer"] = json{{"trackPath", "no_such_track.csv"}};

    auto result = validate(config);
    EXPECT_TRUE(result.ok());
    EXPECT_TRUE(anyWarningContains(result, "no track named \"no_such_track.csv\""));

    config["lap_timer"]["trackPath"] = "ridge_new/ridge.csv";
    EXPECT_FALSE(anyWarningContains(validate(config), "trackPath"));
}

// Channels the config can't place (CSV, network, derived) aren't second-guessed.
TEST_F(DashStateTest, LapTimerChannelsOfUnknownSourceDoNotWarn)
{
    json config = minimalConfig(writeFile("laps6.csv", kValidCsv));
    config["lap_timer"] = timerOn("GPS Latitude", "GPS Longitude");

    EXPECT_FALSE(anyWarningContains(validate(config), "never read as one fix"));
}

TEST_F(DashStateTest, NonStringLapTimerChannelIsReported)
{
    json config = minimalConfig(writeFile("laps7.csv", kValidCsv));
    config["lap_timer"] = json{{"trackPath", "a.csv"}, {"timeChannel", 5}};

    EXPECT_FALSE(validate(config).ok());
}

TEST_F(DashStateTest, EmptyLapTimerPrefixIsReported)
{
    json config = minimalConfig(writeFile("laps5.csv", kValidCsv));
    config["lap_timer"] = json{{"trackPath", "a.csv"}, {"prefix", ""}};

    EXPECT_FALSE(validate(config).ok());
}

TEST_F(DashStateTest, PagerSelectorModeMissingChannelIsReported)
{
    json config = minimalConfig(writeFile("pager.csv", kValidCsv));
    config["pages"] = json::array();
    config["pager"] = json{{"mode", "selector"}};

    auto result = validate(config);

    EXPECT_FALSE(result.ok());
}

TEST_F(DashStateTest, OverlayGaugeIsValidatedLikePageGauge)
{
    json config = minimalConfig(writeFile("overlay.csv", kValidCsv));
    config["overlay"] =
        json{{"gauges", json::array({{{"center_x", 0.5}, {"center_y", 0.5}, {"width", 0.1}, {"channel", "A"}}})}};

    auto result = validate(config);

    EXPECT_FALSE(result.ok());
}

// -----------------------------------------------------------------------------
// layout containers
// -----------------------------------------------------------------------------

TEST_F(DashStateTest, GaugeInAGridNeedsNoCenterCoordinates)
{
    // The whole point of the grid: children are positioned by the container, so the placement
    // keys an absolute container demands must not be required here.
    json config = minimalConfig(writeFile("grid1.csv", kValidCsv));
    config["pages"] = json::array({{{"name", "page1"},
                                    {"layout",
                                     {{"type", "grid"},
                                      {"rows", 2},
                                      {"cols", 2},
                                      {"gap", 8},
                                      {"padding", 12},
                                      {"children", json::array({{{"channel", "A"}}, {{"channel", "B"}}})}}}}});

    auto result = validate(config);

    EXPECT_TRUE(result.ok());
    EXPECT_TRUE(result.warnings.empty()) << result.warnings.front();
}

TEST_F(DashStateTest, GaugeInAnAbsoluteContainerStillNeedsPlacement)
{
    json config = minimalConfig(writeFile("grid2.csv", kValidCsv));
    config["pages"] = json::array(
        {{{"name", "page1"},
          {"layout", {{"type", "absolute"}, {"children", json::array({{{"channel", "A"}, {"width", 0.1}}})}}}}});

    auto result = validate(config);

    EXPECT_FALSE(result.ok());
}

TEST_F(DashStateTest, GridSpanRunningPastTheGridIsWarningNotError)
{
    // ui::layout::resolve() is total -- the gauge is simply dropped -- so the rest of the page
    // must still build rather than the reload being refused.
    json config = minimalConfig(writeFile("grid3.csv", kValidCsv));
    config["pages"] =
        json::array({{{"name", "page1"},
                      {"layout",
                       {{"type", "grid"},
                        {"rows", 1},
                        {"cols", 3},
                        {"children", json::array({{{"channel", "A"}, {"row", 1}, {"col", 1}, {"colSpan", 9}}})}}}}});

    auto result = validate(config);

    EXPECT_TRUE(result.ok());
    EXPECT_FALSE(result.warnings.empty());
}

TEST_F(DashStateTest, GridChildrenClaimingTheSameCellIsWarned)
{
    json config = minimalConfig(writeFile("grid4.csv", kValidCsv));
    config["pages"] = json::array({{{"name", "page1"},
                                    {"layout",
                                     {{"type", "grid"},
                                      {"rows", 2},
                                      {"cols", 2},
                                      {"children",
                                       json::array({{{"channel", "A"}, {"row", 1}, {"col", 1}},
                                                    {{"channel", "B"}, {"row", 1}, {"col", 1}}})}}}}});

    auto result = validate(config);

    EXPECT_TRUE(result.ok());
    EXPECT_FALSE(result.warnings.empty());
}

TEST_F(DashStateTest, NestedContainerChildrenAreValidated)
{
    // A gauge buried two containers deep still gets its missing "channel" reported.
    json config = minimalConfig(writeFile("grid5.csv", kValidCsv));
    config["pages"] = json::array({{{"name", "page1"},
                                    {"layout",
                                     {{"type", "absolute"},
                                      {"children",
                                       json::array({{{"type", "grid"},
                                                     {"cols", 2},
                                                     {"center_x", 0.5},
                                                     {"center_y", 0.5},
                                                     {"width", 1.0},
                                                     {"height", 1.0},
                                                     {"children", json::array({json::object()})}}})}}}}});

    auto result = validate(config);

    EXPECT_FALSE(result.ok());
}

TEST_F(DashStateTest, HavingBothLayoutAndGaugesIsWarned)
{
    json config = minimalConfig(writeFile("grid6.csv", kValidCsv));
    config["pages"] = json::array({{{"name", "page1"},
                                    {"layout", {{"type", "grid"}, {"children", json::array({{{"channel", "A"}}})}}},
                                    {"gauges", json::array()}}});

    auto result = validate(config);

    EXPECT_TRUE(result.ok());
    EXPECT_FALSE(result.warnings.empty());
}

TEST_F(DashStateTest, OverlayAcceptsALayoutToo)
{
    json config = minimalConfig(writeFile("grid7.csv", kValidCsv));
    config["overlay"] = json{{"layout", {{"type", "grid"}, {"children", json::array({{{"channel", "A"}}})}}}};

    auto result = validate(config);

    EXPECT_TRUE(result.ok());
    EXPECT_TRUE(result.warnings.empty()) << result.warnings.front();
}

// =============================================================================
// buildDashState()
// =============================================================================

TEST_F(DashStateTest, ValidConfigBuildsNonNullChannelManager)
{
    json config = minimalConfig(writeFile("build.csv", kValidCsv));
    config["pages"] = json::array({{{"name", "page1"}, {"gauges", json::array()}}});

    auto state = buildDashState(config);

    ASSERT_NE(state, nullptr);
    ASSERT_NE(state->channelManager, nullptr);
    EXPECT_NE(state->channelManager->getChannel("A"), nullptr);
    EXPECT_TRUE(state->pager.has_value());
    // One configured page plus the always-appended status and debug pages.
    EXPECT_EQ(state->pager->pageCount(), 3u);
}

TEST_F(DashStateTest, ConfigWithLogGetsALogger)
{
    json config = minimalConfig(writeFile("logbuild.csv", kValidCsv));
    config["log"] = json{{"dir", tempDir_.string()}};

    auto state = buildDashState(config);

    ASSERT_NE(state, nullptr);
    EXPECT_TRUE(state->logger.has_value());
}

TEST_F(DashStateTest, ValidatedConfigThatFailsAtBuildTimeDoesNotThrow)
{
    // trackPath passes validate() (it's present and a string) but doesn't resolve to a real
    // file. loadTrackFile() (src/laps/track_file.cpp) returns nullopt in that case, and
    // makeLapTimer() (src/laps/lap_timer.cpp:376-379) returns nullptr rather than throwing --
    // so the build succeeds overall, just without lap timing. Needs latitude/longitude
    // channels present (makeLapTimer's own first check, src/laps/lap_timer.cpp:369-373) so it's
    // actually the missing track file being exercised here, not that earlier check.
    json config = minimalConfig(writeFile("laptimer.csv",
                                          "Time,latitude,longitude,C,D,E\n"
                                          "0.00,10.0,20.0,30.0,40.0,50.0\n"
                                          "0.10,11.0,21.0,31.0,41.0,51.0\n"));
    config["lap_timer"] = json{{"trackPath", (tempDir_ / "does_not_exist.csv").string()}};

    ASSERT_TRUE(validate(config).ok());

    std::unique_ptr<DashState> state;
    EXPECT_NO_THROW(state = buildDashState(config));

    ASSERT_NE(state, nullptr);
    EXPECT_TRUE(state->lapTimers.empty());
}

// The comparison case: the same track timed off two position sources at once. Each timer owns
// its own set of channels, so the log ends up with both and they can be diffed afterwards.
TEST_F(DashStateTest, TwoLapTimersEachPublishTheirOwnChannels)
{
    // A square kilometre-ish loop is enough geometry for makeTrackPositionFinder().
    auto trackPath = writeFile("track.csv",
                               "47.2500000,-123.2000000\n"
                               "47.2500000,-123.1900000\n"
                               "47.2570000,-123.1900000\n"
                               "47.2570000,-123.2000000\n");

    json config = minimalConfig(writeFile("twogps.csv",
                                          "Time,latitude,longitude,canLat,canLon,E\n"
                                          "0.00,47.2500,-123.2000,47.2500,-123.2000,50.0\n"
                                          "0.10,47.2501,-123.2001,47.2501,-123.2001,51.0\n"));
    config["lap_timer"] = json::array(
        {{{"trackPath", trackPath}},
         {{"trackPath", trackPath}, {"prefix", "can"}, {"latitudeChannel", "canLat"}, {"longitudeChannel", "canLon"}}});

    ASSERT_TRUE(validate(config).ok());

    auto state = buildDashState(config);
    ASSERT_NE(state, nullptr);
    ASSERT_EQ(state->lapTimers.size(), 2u);
    EXPECT_EQ(state->lapTimers[0]->prefix(), "lap");
    EXPECT_EQ(state->lapTimers[1]->prefix(), "can");

    for (const char* name : {"lap.bestTime", "lap.positionX", "can.bestTime", "can.positionX"})
    {
        EXPECT_NE(state->channelManager->getChannel(name), nullptr) << name;
    }
}

// A lone object is still the single-timer case every existing config is written as.
TEST_F(DashStateTest, SingleLapTimerObjectStillBuilds)
{
    auto trackPath = writeFile("track_single.csv",
                               "47.2500000,-123.2000000\n"
                               "47.2500000,-123.1900000\n"
                               "47.2570000,-123.1900000\n"
                               "47.2570000,-123.2000000\n");

    json config = minimalConfig(writeFile("onegps.csv",
                                          "Time,latitude,longitude,C,D,E\n"
                                          "0.00,47.2500,-123.2000,30.0,40.0,50.0\n"
                                          "0.10,47.2501,-123.2001,31.0,41.0,51.0\n"));
    config["lap_timer"] = json{{"trackPath", trackPath}};

    auto state = buildDashState(config);
    ASSERT_NE(state, nullptr);
    ASSERT_EQ(state->lapTimers.size(), 1u);
    EXPECT_EQ(state->lapTimers[0]->prefix(), "lap");
    EXPECT_NE(state->channelManager->getChannel("lap.bestTime"), nullptr);
}

TEST_F(DashStateTest, CallerCanRebuildFromPreviousConfigAfterABuildFailure)
{
    auto goodCsv = writeFile("good.csv", kValidCsv);
    json goodConfig = minimalConfig(goodCsv);

    auto goodState = buildDashState(goodConfig);
    ASSERT_NE(goodState, nullptr);

    // validate() only checks the required-key .at() sites (providers.csv.file), not every
    // optional, defaulted .value() call -- "rate" is one of those, so a config with the wrong
    // type there passes validate() cleanly but throws json::type_error out of
    // csvConfig.value("rate", 1.0) (src/app/dash_state.cpp) when built. That's exactly the kind
    // of build-time-only failure the caller's fallback path exists for.
    json badConfig = minimalConfig(writeFile("bad.csv", kValidCsv));
    badConfig["providers"]["csv"]["rate"] = "fast";
    ASSERT_TRUE(validate(badConfig).ok());

    EXPECT_THROW({ buildDashState(badConfig); }, std::exception);

    // The caller's fallback path (src/main.cpp's applyConfig()) rebuilds from the last good
    // config on exactly this kind of throw; confirm that still works from a fresh state.
    auto rebuilt = buildDashState(goodConfig);
    ASSERT_NE(rebuilt, nullptr);
    EXPECT_NE(rebuilt->channelManager->getChannel("A"), nullptr);
}

// The config a new dash starts with. No pages of its own, so the pager's first page is the
// status page, followed by the channel table.
TEST_F(DashStateTest, DefaultConfigShowsOnlyTheBuiltInPages)
{
    auto path = resources::findConfig("default");
    ASSERT_TRUE(path);
    std::ifstream file(*path);
    auto config = json::parse(file, nullptr, true, true);

    auto result = validate(config);
    EXPECT_TRUE(result.ok());
    EXPECT_TRUE(result.warnings.empty());

    auto state = buildDashState(config);
    ASSERT_TRUE(state->pager);
    EXPECT_EQ(state->pager->pageCount(), 2u);
    EXPECT_EQ(state->pager->currentPage(), 0u);
}
