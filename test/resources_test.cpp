#include <gtest/gtest.h>

#include "resources/resources.h"
#include "ui/text.h"

#include <cstdlib>
#include <fstream>

namespace fs = std::filesystem;

namespace
{

class ResourcesTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        root_ =
            fs::temp_directory_path() /
            ("raydash_resources_test_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
        override_ = root_ / "override";
        installed_ = root_ / "installed";
        source_ = root_ / "source";
        fs::remove_all(root_);
        for (const auto& dir : {override_, installed_, source_})
        {
            fs::create_directories(dir / "fonts");
            fs::create_directories(dir / "tracks");
        }
    }

    void TearDown() override { fs::remove_all(root_); }

    static void touch(const fs::path& p)
    {
        fs::create_directories(p.parent_path());
        std::ofstream(p) << "x";
    }

    std::vector<fs::path> roots() const { return {override_, installed_, source_}; }

    fs::path root_;
    fs::path override_;
    fs::path installed_;
    fs::path source_;
};

} // namespace

TEST_F(ResourcesTest, AppendsTheExtensionToAName)
{
    touch(source_ / "fonts" / "B612-Regular.ttf");
    EXPECT_EQ(resources::find(resources::kFonts, "B612-Regular", ".ttf", roots()),
              source_ / "fonts" / "B612-Regular.ttf");
}

TEST_F(ResourcesTest, AcceptsANameWithItsExtension)
{
    touch(source_ / "fonts" / "B612-Regular.ttf");
    EXPECT_EQ(resources::find(resources::kFonts, "B612-Regular.ttf", ".ttf", roots()),
              source_ / "fonts" / "B612-Regular.ttf");
}

TEST_F(ResourcesTest, ANameCanHaveSubdirectories)
{
    touch(installed_ / "tracks" / "ridge_new" / "ridge.csv");
    EXPECT_EQ(resources::find(resources::kTracks, "ridge_new/ridge.csv", {}, roots()),
              installed_ / "tracks" / "ridge_new" / "ridge.csv");
}

TEST_F(ResourcesTest, EarlierRootsWin)
{
    touch(override_ / "tracks" / "a.csv");
    touch(installed_ / "tracks" / "a.csv");
    touch(source_ / "tracks" / "a.csv");
    EXPECT_EQ(resources::find(resources::kTracks, "a.csv", {}, roots()), override_ / "tracks" / "a.csv");

    fs::remove(override_ / "tracks" / "a.csv");
    EXPECT_EQ(resources::find(resources::kTracks, "a.csv", {}, roots()), installed_ / "tracks" / "a.csv");
}

TEST_F(ResourcesTest, KindsAreSeparate)
{
    touch(source_ / "fonts" / "a.csv");
    EXPECT_FALSE(resources::find(resources::kTracks, "a.csv", {}, roots()));
}

TEST_F(ResourcesTest, MissingRootsAreSkipped)
{
    touch(source_ / "tracks" / "a.csv");
    std::vector<fs::path> withMissing{root_ / "nope", source_};
    EXPECT_EQ(resources::find(resources::kTracks, "a.csv", {}, withMissing), source_ / "tracks" / "a.csv");
}

TEST_F(ResourcesTest, UnknownNameIsNotFound)
{
    touch(source_ / "fonts" / "B612-Regular.ttf");
    EXPECT_FALSE(resources::find(resources::kFonts, "Comic-Sans", ".ttf", roots()));
    EXPECT_FALSE(resources::find(resources::kFonts, "", ".ttf", roots()));
}

TEST_F(ResourcesTest, DirectoriesAreNotResources)
{
    fs::create_directories(source_ / "fonts" / "B612-Regular");
    EXPECT_FALSE(resources::find(resources::kFonts, "B612-Regular", {}, roots()));
}

TEST_F(ResourcesTest, PathsAreUsedAsIs)
{
    // Even if missing: whatever opens the file reports that, not the lookup.
    EXPECT_EQ(resources::find(resources::kFonts, "/some/where/Font.ttf", ".ttf", roots()),
              fs::path("/some/where/Font.ttf"));
    EXPECT_EQ(resources::find(resources::kTracks, "./a.csv", {}, roots()), fs::path("./a.csv"));
    EXPECT_EQ(resources::find(resources::kTracks, "../a.csv", {}, roots()), fs::path("../a.csv"));
}

TEST(ResourcesIsPath, OnlyAbsoluteAndDotRelative)
{
    EXPECT_TRUE(resources::isPath("/a/b.csv"));
    EXPECT_TRUE(resources::isPath("./b.csv"));
    EXPECT_TRUE(resources::isPath("../b.csv"));
    EXPECT_FALSE(resources::isPath("b.csv"));
    EXPECT_FALSE(resources::isPath("ridge_new/ridge.csv"));
    EXPECT_FALSE(resources::isPath(".hidden"));
}

TEST(ResourcesSearchRoots, OverrideDirComesFirstWhenSet)
{
    ::setenv("RAYDASH_OVERRIDE_DIR", "/data/raydash", 1);
    auto withOverride = resources::searchRoots();
    ::unsetenv("RAYDASH_OVERRIDE_DIR");
    auto without = resources::searchRoots();

    ASSERT_EQ(withOverride.size(), without.size() + 1);
    EXPECT_EQ(withOverride.front(), fs::path("/data/raydash"));
}

TEST(ResourcesSearchRoots, FallsBackToTheSourceTreeAssets)
{
    EXPECT_TRUE(resources::find(resources::kFonts, ui::text::kDefaultFont, ".ttf"));
    EXPECT_TRUE(resources::find(resources::kTracks, "ridge_new/ridge.csv"));
    EXPECT_TRUE(resources::find(resources::kConfigs, "volvo", ".json"));
}

TEST(ResourcesFindConfig, AnExistingFileWinsOverAName)
{
    auto dir = fs::temp_directory_path() / "raydash_find_config_test";
    fs::create_directories(dir);
    auto file = dir / "volvo";
    std::ofstream(file) << "{}";

    EXPECT_EQ(resources::findConfig(file.string()), file);
    EXPECT_TRUE(resources::findConfig("volvo"));
    EXPECT_FALSE(resources::findConfig("no_such_config"));

    fs::remove_all(dir);
}
