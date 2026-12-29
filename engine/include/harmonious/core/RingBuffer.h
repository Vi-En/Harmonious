#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

namespace harmonious {

inline size_t nextPowerOfTwo(size_t n) {
    if (n < 2) return 2;
    --n;
    for (size_t shift = 1; shift < sizeof(size_t) * 8; shift <<= 1) {
        n |= (n >> shift);
    }
    return n + 1;
}

template <typename T>
class SpscRingBuffer {
    static_assert(std::is_trivially_copyable_v<T>, "SpscRingBuffer requires trivially copyable T");

public:
    explicit SpscRingBuffer(size_t capacity = 65536)
        : capacity_(nextPowerOfTwo(capacity)),
          mask_(capacity_ - 1),
          buffer_(capacity_) {}

    size_t capacity() const { return capacity_; }

    size_t availableRead() const {
        const size_t w = writePos_.load(std::memory_order_acquire);
        const size_t r = readPos_.load(std::memory_order_relaxed);
        return w - r;
    }

    size_t availableWrite() const {
        const size_t w = writePos_.load(std::memory_order_relaxed);
        const size_t r = readPos_.load(std::memory_order_acquire);
        return capacity_ - (w - r);
    }

    size_t push(const T* data, size_t count) {
        if (!data || count == 0) return 0;
        const size_t w = writePos_.load(std::memory_order_relaxed);
        const size_t r = readPos_.load(std::memory_order_acquire);
        const size_t avail = capacity_ - (w - r);
        const size_t toWrite = std::min(count, avail);
        if (toWrite == 0) return 0;

        const size_t idx = w & mask_;
        const size_t first = std::min(toWrite, capacity_ - idx);
        std::memcpy(buffer_.data() + idx, data, first * sizeof(T));
        if (toWrite > first) {
            std::memcpy(buffer_.data(), data + first, (toWrite - first) * sizeof(T));
        }

        writePos_.store(w + toWrite, std::memory_order_release);
        return toWrite;
    }

    size_t pop(T* dst, size_t count) {
        if (!dst || count == 0) return 0;
        const size_t r = readPos_.load(std::memory_order_relaxed);
        const size_t w = writePos_.load(std::memory_order_acquire);
        const size_t avail = w - r;
        const size_t toRead = std::min(count, avail);
        if (toRead == 0) return 0;

        const size_t idx = r & mask_;
        const size_t first = std::min(toRead, capacity_ - idx);
        std::memcpy(dst, buffer_.data() + idx, first * sizeof(T));
        if (toRead > first) {
            std::memcpy(dst + first, buffer_.data(), (toRead - first) * sizeof(T));
        }

        readPos_.store(r + toRead, std::memory_order_release);
        return toRead;
    }

    size_t discard(size_t count) {
        const size_t r = readPos_.load(std::memory_order_relaxed);
        const size_t w = writePos_.load(std::memory_order_acquire);
        const size_t toDiscard = std::min(count, w - r);
        readPos_.store(r + toDiscard, std::memory_order_release);
        return toDiscard;
    }

    // Only call when neither producer nor consumer is concurrently accessing.
    void clear() {
        readPos_.store(0, std::memory_order_relaxed);
        writePos_.store(0, std::memory_order_relaxed);
    }

private:
    size_t capacity_;
    size_t mask_;
    std::vector<T> buffer_;
    alignas(64) std::atomic<size_t> writePos_{0};
    alignas(64) std::atomic<size_t> readPos_{0};
};

} // namespace harmonious
