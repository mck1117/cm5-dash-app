#include <gtest/gtest.h>

#include "ui/text.h"

#include <fstream>

namespace fs = std::filesystem;

namespace
{

class FindFontTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        root_ = fs::temp_directory_path() /
                ("raydash_font_test_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
        installed_ = root_ / "installed";
        source_ = root_ / "source";
        fs::remove_all(root_);
        fs::create_directories(installed_);
        fs::create_directories(source_);
    }

    void TearDown() override { fs::remove_all(root_); }

    static void touch(const fs::path& p) { std::ofstream(p) << "x"; }

    std::vector<fs::path> dirs() const { return {installed_, source_}; }

    fs::path root_;
    fs::path installed_;
    fs::path source_;
};

} // namespace

TEST_F(FindFontTest, AppendsTtfToAName)
{
    touch(source_ / "B612-Regular.ttf");
    EXPECT_EQ(ui::text::findFont("B612-Regular", dirs()), source_ / "B612-Regular.ttf");
}

TEST_F(FindFontTest, AcceptsANameWithItsExtension)
{
    touch(source_ / "B612-Regular.ttf");
    EXPECT_EQ(ui::text::findFont("B612-Regular.ttf", dirs()), source_ / "B612-Regular.ttf");
}

TEST_F(FindFontTest, EarlierDirectoriesWin)
{
    touch(installed_ / "B612-Regular.ttf");
    touch(source_ / "B612-Regular.ttf");
    EXPECT_EQ(ui::text::findFont("B612-Regular", dirs()), installed_ / "B612-Regular.ttf");
}

TEST_F(FindFontTest, UnknownNameIsNotFound)
{
    touch(source_ / "B612-Regular.ttf");
    EXPECT_FALSE(ui::text::findFont("Comic-Sans", dirs()));
    EXPECT_FALSE(ui::text::findFont("", dirs()));
}

TEST_F(FindFontTest, DirectoriesAreNotFonts)
{
    fs::create_directories(source_ / "B612-Regular");
    EXPECT_FALSE(ui::text::findFont("B612-Regular", dirs()));
}

TEST_F(FindFontTest, AValueWithASlashIsAPath)
{
    // Used as is, even if missing: load() reports that, not the lookup.
    EXPECT_EQ(ui::text::findFont("/some/where/Font.ttf", dirs()), fs::path("/some/where/Font.ttf"));
}

TEST(FontDirs, FallsBackToTheSourceTreeAssets)
{
    auto dirs = ui::text::fontDirs();
    ASSERT_FALSE(dirs.empty());
    EXPECT_TRUE(ui::text::findFont(ui::text::kDefaultFont, dirs));
}
