#include "oooo/RuntimeStatus.h"

#include <cstring>

namespace oooo {

namespace {

std::uint64_t encodeDouble(Seconds value) noexcept {
    std::uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value), "Unexpected double size");
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

Seconds decodeDouble(std::uint64_t bits) noexcept {
    Seconds value = 0.0;
    static_assert(sizeof(bits) == sizeof(value), "Unexpected double size");
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

}  // namespace

Status makeStatus(StatusCode code) noexcept {
    return Status {code};
}

const char* statusCodeToString(StatusCode code) noexcept {
    switch (code) {
    case StatusCode::Ok:
        return "Ok";
    case StatusCode::InvalidArgument:
        return "InvalidArgument";
    case StatusCode::InvalidVoiceId:
        return "InvalidVoiceId";
    case StatusCode::CapacityExceeded:
        return "CapacityExceeded";
    case StatusCode::NullPointer:
        return "NullPointer";
    case StatusCode::QueueOverflow:
        return "QueueOverflow";
    case StatusCode::InvalidState:
        return "InvalidState";
    default:
        return "UnknownStatus";
    }
}

void AtomicPositionSnapshot::reset() noexcept {
    sequence_.store(0, std::memory_order_release);
    sampleTime_.store(0, std::memory_order_relaxed);
    positionBits_.store(encodeDouble(0.0), std::memory_order_relaxed);
}

void AtomicPositionSnapshot::store(Seconds positionSeconds, std::uint64_t absoluteSampleTime) noexcept {
    sequence_.fetch_add(1, std::memory_order_seq_cst);
    sampleTime_.store(absoluteSampleTime, std::memory_order_seq_cst);
    positionBits_.store(encodeDouble(positionSeconds), std::memory_order_seq_cst);
    sequence_.fetch_add(1, std::memory_order_seq_cst);
}

PositionSnapshot AtomicPositionSnapshot::load() const noexcept {
    PositionSnapshot snapshot {};

    while (true) {
        const std::uint64_t begin = sequence_.load(std::memory_order_seq_cst);
        if ((begin & 1u) != 0u) {
            continue;
        }

        const std::uint64_t sampleTime = sampleTime_.load(std::memory_order_seq_cst);
        const std::uint64_t positionBits = positionBits_.load(std::memory_order_seq_cst);

        const std::uint64_t end = sequence_.load(std::memory_order_seq_cst);
        if (begin == end) {
            snapshot.absoluteSampleTime = sampleTime;
            snapshot.positionSeconds = decodeDouble(positionBits);
            return snapshot;
        }
    }
}

}  // namespace oooo
