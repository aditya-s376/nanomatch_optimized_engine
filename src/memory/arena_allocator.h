#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <type_traits>
#include <utility>

namespace nm {

class ArenaAllocator {
public:
    explicit ArenaAllocator(std::size_t cap, bool pre = false)
        : base_(nullptr), capacity_(round_capacity(cap)) {
        base_ = static_cast<std::byte*>(std::aligned_alloc(64, capacity_));
        if (base_== nullptr) {
            throw std::bad_alloc{};
        }
        if(pre) {
            std::memset(base_, 0, capacity_);
        }
    }

    ~ArenaAllocator() { std::free(base_); }

    ArenaAllocator(const ArenaAllocator&) = delete;
    ArenaAllocator& operator=(const ArenaAllocator&) = delete;
    ArenaAllocator(ArenaAllocator&&) = delete;
    ArenaAllocator& operator=(ArenaAllocator&&) = delete;

    void* allocate(std::size_t nbytes,
                   std::size_t align = alignof(std::max_align_t)) {
        assert(align != 0 && (align & (align - 1)) == 0);
        if (offset_ > std::numeric_limits<std::size_t>::max() - (align - 1)) {
            throw std::bad_alloc{};
        }

        std::size_t aligned;
        if (align <= 64) {
            aligned = (offset_ + align - 1) & ~(align - 1);
        } else {
            const auto addr=
                reinterpret_cast<std::uintptr_t>(base_ + offset_);
            const auto mask= static_cast<std::uintptr_t>(align - 1);
            const std::size_t pad =
                static_cast<std::size_t>((-addr) & mask);
            if (pad > std::numeric_limits<std::size_t>::max() - offset_) {
                throw std::bad_alloc{};
            }
            aligned = offset_ + pad;
        }
        if (aligned > capacity_ || nbytes> capacity_ - aligned) {
            throw std::bad_alloc{};
        }

        void* out = base_ + aligned;
        offset_ = aligned + nbytes;
        return out;
    }

    template <class T, class... Args>
    T* create(Args&&... x) {
        static_assert(std::is_trivially_destructible_v<T>,
                      "ArenaAllocator does not run object destructors");
        return ::new (allocate(sizeof(T), alignof(T))) T(std::forward<Args>(x)...);
    }

    template <class T>
    T* allocate_array(std::size_t n) {
        if (n > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
            throw std::bad_alloc{};
        }
        return static_cast<T*>(allocate(n * sizeof(T), alignof(T)));
    }

    void reset() noexcept { offset_= 0; }

    std::size_t used() const noexcept { return offset_ ; }
    std::size_t capacity() const noexcept { return capacity_; }

private:
    static std::size_t round_capacity(std::size_t cap) {
        constexpr std::size_t alignment = 64;
        constexpr std::size_t padding = alignment - 1;
        if (cap > std::numeric_limits<std::size_t>::max() - padding) {
            throw std::bad_alloc{};
        }
        return (cap + padding)& ~padding;
    }

    std::byte* base_;
    std::size_t capacity_;
    std::size_t offset_ = 0;
};

}  // namespace nm
