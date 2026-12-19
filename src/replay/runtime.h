#pragma once

#include <chrono>
#include <cstdint>
#include <sched.h>
#include <stdexcept>

namespace coldpath::replay {

inline uint64_t Now()
{
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

inline void Pause()
{
#if defined(__x86_64__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield");
#endif
}

inline void Pin(int64_t cpu)
{
#ifdef __linux__
    if (cpu < 0 || cpu >= CPU_SETSIZE) {
        throw std::invalid_argument("invalid CPU");
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set) || sched_getcpu() != cpu) {
        throw std::runtime_error("cannot pin replay thread");
    }
#else
    (void)cpu;
    throw std::runtime_error("timed replay requires Linux CPU affinity");
#endif
}

} // namespace coldpath::replay
