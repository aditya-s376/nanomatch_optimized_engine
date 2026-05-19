#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <new>

#include "memory/arena_allocator.h"

namespace {

struct ConstructedValue {
    ConstructedValue(int value, char marker) : value(value), marker(marker) {}

    int value;
    char marker;
};

}  // namespace

TEST(ArenaAllocator, RoundsCapacityAndAlignsBaseToCacheLine) {
    nm::ArenaAllocator arena(65);
    ASSERT_EQ(arena.capacity(), 128U);

    void* allocation = arena.allocate(1, 64);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(allocation) % 64, 0U);
}

TEST(ArenaAllocator, HonoursRequestedAlignments) {
    nm::ArenaAllocator arena(256);

    for (const std::size_t alignment : {8U, 16U, 64U, 128U}) {
        void* allocation = arena.allocate(1, alignment);
        EXPECT_EQ(reinterpret_cast<std::uintptr_t>(allocation) % alignment, 0U);
    }
}

TEST(ArenaAllocator, SequentialAllocationsDoNotOverlapAndTrackPadding) {
    nm::ArenaAllocator arena(64);
    auto* first = static_cast<std::byte*>(arena.allocate(3, 1));
    EXPECT_EQ(arena.used(), 3U);

    auto* second = static_cast<std::byte*>(arena.allocate(5, 8));
    EXPECT_EQ(arena.used(), 13U);
    EXPECT_GE(second, first + 3);
}

TEST(ArenaAllocator, ThrowsWhenCapacityIsExhausted) {
    nm::ArenaAllocator arena(64);
    arena.allocate(64, 1);

    EXPECT_THROW(arena.allocate(1, 1), std::bad_alloc);
}

TEST(ArenaAllocator, ResetReusesTheSameAddress) {
    nm::ArenaAllocator arena(64);
    void* first = arena.allocate(16, 8);

    arena.reset();

    EXPECT_EQ(arena.used(), 0U);
    EXPECT_EQ(arena.allocate(16, 8), first);
}

TEST(ArenaAllocator, CreateForwardsConstructorArguments) {
    nm::ArenaAllocator arena(64);

    const auto* value = arena.create<ConstructedValue>(42, 'x');

    ASSERT_NE(value, nullptr);
    EXPECT_EQ(value->value, 42);
    EXPECT_EQ(value->marker, 'x');
}

TEST(ArenaAllocator, AllocateArrayReservesContiguousAlignedStorage) {
    nm::ArenaAllocator arena(64);

    auto* values = arena.allocate_array<std::uint64_t>(4);

    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(values) % alignof(std::uint64_t), 0U);
    EXPECT_EQ(arena.used(), 4 * sizeof(std::uint64_t));
}

TEST(ArenaAllocator, PrefaultInitializesArenaBytes) {
    nm::ArenaAllocator arena(64, true);
    auto* bytes = static_cast<const std::byte*>(arena.allocate(64, 1));

    for (std::size_t i = 0; i < arena.capacity(); ++i) {
        EXPECT_EQ(bytes[i], std::byte{0});
    }
}
