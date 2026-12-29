#pragma once

#include <mutex>

namespace harmonious {

// Shared mutex protecting non-thread-safe FFTW3 plan creation and destruction.
inline std::mutex& fftwPlanMutex() {
    static std::mutex m;
    return m;
}

} // namespace harmonious
