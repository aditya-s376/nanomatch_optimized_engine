#include <gtest/gtest.h>
#include "core/version.h"

TEST(Smoke, VersionIsSet) {
    EXPECT_STREQ(nm::version(), "0.1.0");
}
