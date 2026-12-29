#pragma once

#ifdef __linux__
#include <pthread.h>
#include <sched.h>
#endif

namespace lob {

/**
 * Pin the calling thread to a specific logical CPU core.
 *
 * Uses pthread_setaffinity_np on Linux. On Windows and other platforms,
 * acts as a safe no-op returning false.
 */
inline bool pin_thread_to_core(int core_id) noexcept {
#ifdef __linux__
    if (core_id < 0 || core_id >= CPU_SETSIZE) {
        return false;
    }
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(core_id, &cpuset);
    return pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset) == 0;
#else
    (void)core_id;
    return false;
#endif
}

}  // namespace lob
