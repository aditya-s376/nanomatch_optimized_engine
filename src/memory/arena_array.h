#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <type_traits>

#include "memory/arena_allocator.h"

namespace nm {

template <class T>
class ArenaArray {
    static_assert(std::is_trivially_copyable_v<T>);

public:
    void init(ArenaAllocator& a, std::uint32_t cap) {
        if(cap > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
            throw std::bad_alloc{};
        }

        constexpr std::size_t alignment= alignof(T) > 64 ? alignof(T) : 64;
        auto* mem = static_cast<T*>(
            a.allocate(static_cast<std::size_t>(cap) * sizeof(T), alignment));
        data_ = mem;
        head_= 0;
        size_ =0;
        capacity_ = cap;
    }

    T* push_back(const T& x) noexcept {
        if (full()) {
            return nullptr;
        }

        T* p=data_ + size_;
        // Trivially copyable values can be stored without invoking user code.
        std::memcpy(p, &x, sizeof(T));
        ++size_;
        return p;
    }

    T& operator[](std::uint32_t i) noexcept { return data_[i]; }
    const T& operator[](std::uint32_t i) const noexcept { return data_[i]; }

    std::uint32_t head() const noexcept { return head_; }
    std::uint32_t size() const noexcept { return size_; }
    std::uint32_t capacity() const noexcept { return capacity_; }

    void set_head(std::uint32_t h) noexcept {
        assert(h <= size_);
        head_ = h;
    }

    bool full() const noexcept { return size_ >= capacity_; }

    void reset() noexcept {
        head_ =0;
        size_= 0;
    }

    T* begin() noexcept { return data_ + head_; }
    T* end() noexcept { return data_ + size_; }

private:
    T* data_ = nullptr;
    std::uint32_t head_ = 0;
    std::uint32_t size_ = 0;
    std::uint32_t capacity_ = 0;
};

}  // namespace nm
