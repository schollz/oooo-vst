#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace oooo {

template <typename T, std::size_t Capacity>
class FixedSpscQueue final {
public:
    static_assert(Capacity > 0, "FixedSpscQueue capacity must be greater than zero");
    static_assert(std::is_trivially_copyable<T>::value, "FixedSpscQueue requires trivially copyable T");

    bool tryPush(const T& item) noexcept {
        const std::uint64_t writeIndex = writeIndex_.load(std::memory_order_relaxed);
        const std::uint64_t readIndex = readIndex_.load(std::memory_order_acquire);
        if ((writeIndex - readIndex) >= Capacity) {
            droppedNewest_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }

        storage_[writeIndex % Capacity] = item;
        writeIndex_.store(writeIndex + 1, std::memory_order_release);
        return true;
    }

    bool tryPop(T& out) noexcept {
        const std::uint64_t readIndex = readIndex_.load(std::memory_order_relaxed);
        const std::uint64_t writeIndex = writeIndex_.load(std::memory_order_acquire);
        if (readIndex == writeIndex) {
            return false;
        }

        out = storage_[readIndex % Capacity];
        readIndex_.store(readIndex + 1, std::memory_order_release);
        return true;
    }

    std::size_t size() const noexcept {
        const std::uint64_t writeIndex = writeIndex_.load(std::memory_order_acquire);
        const std::uint64_t readIndex = readIndex_.load(std::memory_order_acquire);
        return static_cast<std::size_t>(writeIndex - readIndex);
    }

    std::uint64_t droppedNewestCount() const noexcept {
        return droppedNewest_.load(std::memory_order_relaxed);
    }

    void reset() noexcept {
        readIndex_.store(0, std::memory_order_relaxed);
        writeIndex_.store(0, std::memory_order_relaxed);
        droppedNewest_.store(0, std::memory_order_relaxed);
    }

private:
    alignas(64) std::array<T, Capacity> storage_ {};
    alignas(64) std::atomic<std::uint64_t> readIndex_ {0};
    alignas(64) std::atomic<std::uint64_t> writeIndex_ {0};
    alignas(64) std::atomic<std::uint64_t> droppedNewest_ {0};
};

} // namespace oooo

