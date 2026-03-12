#pragma once

#include <cstdint>

namespace oooo {

enum class StatusCode : std::uint8_t {
    Ok = 0,
    InvalidArgument = 1,
    InvalidVoiceId = 2,
    CapacityExceeded = 3,
    NullPointer = 4,
    QueueOverflow = 5,
    InvalidState = 6
};

struct Status {
    StatusCode code {StatusCode::Ok};

    [[nodiscard]] constexpr bool ok() const { return code == StatusCode::Ok; }

    static constexpr Status okStatus() { return Status {StatusCode::Ok}; }
};

template <typename T>
class Result {
public:
    static constexpr Result<T> success(const T& value) { return Result<T>(Status::okStatus(), value); }
    static constexpr Result<T> failure(StatusCode code) { return Result<T>(Status {code}, T {}); }

    [[nodiscard]] constexpr bool ok() const { return status_.ok(); }
    [[nodiscard]] constexpr Status status() const { return status_; }
    [[nodiscard]] constexpr const T& value() const { return value_; }

private:
    constexpr Result(Status status, const T& value) : status_(status), value_(value) {}

    Status status_ {};
    T value_ {};
};

}  // namespace oooo
