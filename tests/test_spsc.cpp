#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <thread>

#include "concurrency/spsc_ring_buffer.h"
#include "concurrency/thread_utils.h"

TEST(SPSCRingBuffer, EmptyAndPushPopPreserveOrder) {
    nm::SPSCRingBuffer<int, 8> ring;
    int value = 0;

    EXPECT_FALSE(ring.try_pop(value));
    EXPECT_TRUE(ring.try_push(17));
    EXPECT_TRUE(ring.try_push(29));
    ASSERT_TRUE(ring.try_pop(value));
    EXPECT_EQ(value, 17);
    ASSERT_TRUE(ring.try_pop(value));
    EXPECT_EQ(value, 29);
    EXPECT_FALSE(ring.try_pop(value));
}

TEST(SPSCRingBuffer, LeavesOneSlotEmptyToDistinguishFullFromEmpty) {
    nm::SPSCRingBuffer<int, 4> ring;
    int value = 0;

    EXPECT_TRUE(ring.try_push(1));
    EXPECT_TRUE(ring.try_push(2));
    EXPECT_TRUE(ring.try_push(3));
    EXPECT_FALSE(ring.try_push(4));

    ASSERT_TRUE(ring.try_pop(value));
    EXPECT_EQ(value, 1);
    EXPECT_TRUE(ring.try_push(4));
    for (int expected = 2; expected <= 4; ++expected) {
        ASSERT_TRUE(ring.try_pop(value));
        EXPECT_EQ(value, expected);
    }
    EXPECT_FALSE(ring.try_pop(value));
}

TEST(SPSCRingBuffer, WrapsAroundAcrossTenCapacityWorthOfValues) {
    constexpr std::size_t kCapacity = 8;
    constexpr std::size_t kUsable = kCapacity - 1;
    constexpr std::size_t kValues = 10 * kCapacity;
    nm::SPSCRingBuffer<std::size_t, kCapacity> ring;
    std::size_t next = 0;
    std::size_t value = 0;

    while (next < kValues) {
        const std::size_t batch = std::min(kUsable, kValues - next);
        for (std::size_t i = 0; i < batch; ++i) {
            ASSERT_TRUE(ring.try_push(next + i));
        }
        for (std::size_t i = 0; i < batch; ++i) {
            ASSERT_TRUE(ring.try_pop(value));
            EXPECT_EQ(value, next + i);
        }
        next += batch;
    }
    EXPECT_FALSE(ring.try_pop(value));
}

TEST(SPSCRingBuffer, TransfersTenMillionSequentialValuesBetweenThreads) {
    constexpr std::uint64_t kValueCount = 10'000'000;
    nm::SPSCRingBuffer<std::uint64_t, 1024> ring;
    bool sequence_ok = true;

    std::thread consumer([&] {
        std::uint64_t expected = 0;
        std::uint64_t value = 0;
        while (expected < kValueCount) {
            if (ring.try_pop(value)) {
                if (value != expected) {
                    sequence_ok = false;
                }
                ++expected;
            } else {
                nm::cpu_relax();
            }
        }
    });

    for (std::uint64_t value = 0; value < kValueCount;) {
        if (ring.try_push(value)) {
            ++value;
        } else {
            nm::cpu_relax();
        }
    }
    consumer.join();

    EXPECT_TRUE(sequence_ok);
}
