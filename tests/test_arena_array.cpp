#include <gtest/gtest.h>

#include <cstdint>

#include "memory/arena_array.h"

TEST(ArenaArray, PushesUntilFullThenReturnsNullptr) {
    nm::ArenaAllocator arena(64);
    nm::ArenaArray<int> values;
    values.init(arena, 3);

    EXPECT_NE(values.push_back(10), nullptr);
    EXPECT_NE(values.push_back(20), nullptr);
    EXPECT_NE(values.push_back(30), nullptr);
    EXPECT_TRUE(values.full());
    EXPECT_EQ(values.push_back(40), nullptr);
    EXPECT_EQ(values.size(), 3U);
}

TEST(ArenaArray, PushBackPointersRemainStable) {
    nm::ArenaAllocator arena(64);
    nm::ArenaArray<int> values;
    values.init(arena, 4);

    int* first = values.push_back(10);
    ASSERT_NE(first, nullptr);
    for (int value = 20; value <= 40; value += 10) {
        ASSERT_NE(values.push_back(value), nullptr);
    }

    EXPECT_EQ(&values[0], first);
    EXPECT_EQ(*first, 10);
}

TEST(ArenaArray, SetHeadAdvancesBeginWithoutChangingAbsoluteIndices) {
    nm::ArenaAllocator arena(64);
    nm::ArenaArray<int> values;
    values.init(arena, 3);
    values.push_back(10);
    int* second = values.push_back(20);
    values.push_back(30);

    values.set_head(1);

    EXPECT_EQ(values.head(), 1U);
    EXPECT_EQ(values.begin(), second);
    EXPECT_EQ(values.end(), second + 2);
    EXPECT_EQ(values[0], 10);
    EXPECT_EQ(values[1], 20);
}

TEST(ArenaArray, ResetReusesFirstSlotAtSameAddress) {
    nm::ArenaAllocator arena(64);
    nm::ArenaArray<int> values;
    values.init(arena, 2);
    int* first = values.push_back(10);

    values.reset();

    EXPECT_EQ(values.head(), 0U);
    EXPECT_EQ(values.size(), 0U);
    EXPECT_FALSE(values.full());
    EXPECT_EQ(values.push_back(20), first);
    EXPECT_EQ(*first, 20);
}

TEST(ArenaArray, InitUsesCacheLineAlignedStorage) {
    nm::ArenaAllocator arena(128);
    nm::ArenaArray<std::uint64_t> values;
    values.init(arena, 2);

    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(values.begin()) % 64, 0U);
    EXPECT_EQ(values.capacity(), 2U);
}
