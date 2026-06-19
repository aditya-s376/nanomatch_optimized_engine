#pragma once

#include <immintrin.h>
#include <pthread.h>
#include <sched.h>

#include <thread>

namespace nm {
inline void cpu_relax() noexcept {
    _mm_pause();
}

inline bool pin_thread(std::thread& thread, int cpu) noexcept {
    if (!thread.joinable() || cpu < 0 || cpu >= CPU_SETSIZE) {
        return false;
    }

    cpu_set_t cpu_set;
    CPU_ZERO(&cpu_set);
    CPU_SET(cpu, &cpu_set);
    return pthread_setaffinity_np(thread.native_handle(), sizeof(cpu_set), &cpu_set) == 0;
}
}  // namespace nm
