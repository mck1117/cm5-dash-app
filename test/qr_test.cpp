#include <gtest/gtest.h>

#include "ui/qr.h"

TEST(QrTest, EncodesASquareWithFinderPatterns)
{
    const auto matrix = ui::qr::encode("WIFI:T:WPA;S:raydash-q4mb;P:vjefixsn;;");

    ASSERT_TRUE(matrix.has_value());
    // Versions run 21x21, 25x25, ... in steps of 4
    EXPECT_GE(matrix->size, 21);
    EXPECT_EQ((matrix->size - 21) % 4, 0);
    EXPECT_EQ(matrix->dark.size(), static_cast<size_t>(matrix->size * matrix->size));

    // The top-left finder pattern: a dark 7x7 ring, a light ring inside it, a dark 3x3 centre
    for (int i = 0; i < 7; i++)
    {
        EXPECT_TRUE(matrix->at(i, 0));
        EXPECT_TRUE(matrix->at(0, i));
        EXPECT_TRUE(matrix->at(i, 6));
        EXPECT_TRUE(matrix->at(6, i));
    }
    EXPECT_FALSE(matrix->at(1, 1));
    EXPECT_TRUE(matrix->at(3, 3));
}

TEST(QrTest, TooLongIsNullopt)
{
    EXPECT_FALSE(ui::qr::encode(std::string(8000, 'x')).has_value());
}
