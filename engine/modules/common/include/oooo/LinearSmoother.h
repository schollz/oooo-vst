#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "oooo/CommonTypes.h"

namespace oooo {

class LinearSmoother final {
public:
    explicit constexpr LinearSmoother(double epsilon = 1.0e-12) noexcept
        : epsilon_(epsilon > 0.0 ? epsilon : 1.0e-12) {}

    void reset(double value) noexcept {
        current_ = value;
        target_ = value;
        step_ = 0.0;
        rampSamples_ = 1;
        progress_ = 1;
    }

    void setTarget(double value) noexcept {
        target_ = value;
        if (rampSamples_ <= 1 || std::abs(target_ - current_) <= epsilon_) {
            current_ = target_;
            step_ = 0.0;
            progress_ = rampSamples_;
            return;
        }

        progress_ = 0;
        step_ = (target_ - current_) / static_cast<double>(rampSamples_);
    }

    void setRampSeconds(Seconds seconds, Seconds sampleRate) noexcept {
        const Seconds clamped = std::max<Seconds>(0.0, seconds);
        if (clamped <= 0.0 || !(sampleRate > 0.0)) {
            rampSamples_ = 1;
            progress_ = 1;
            step_ = 0.0;
            current_ = target_;
            return;
        }

        rampSamples_ = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(std::llround(clamped * sampleRate)));
        if (rampSamples_ <= 1) {
            current_ = target_;
            progress_ = rampSamples_;
            step_ = 0.0;
        } else {
            progress_ = 0;
            step_ = (target_ - current_) / static_cast<double>(rampSamples_);
        }
    }

    [[nodiscard]] double nextSample() noexcept {
        if (rampSamples_ <= 1 || progress_ >= rampSamples_ || std::abs(target_ - current_) <= epsilon_) {
            current_ = target_;
            progress_ = rampSamples_;
            return current_;
        }

        current_ += step_;
        ++progress_;
        if (progress_ >= rampSamples_ || std::abs(target_ - current_) <= epsilon_) {
            current_ = target_;
        }
        return current_;
    }

    [[nodiscard]] double advanceByFrames(std::uint32_t frames) noexcept {
        if (frames == 0) {
            return current_;
        }
        if (rampSamples_ <= 1 || progress_ >= rampSamples_ || std::abs(target_ - current_) <= epsilon_) {
            current_ = target_;
            progress_ = rampSamples_;
            return current_;
        }

        const std::uint32_t remaining = rampSamples_ - progress_;
        if (frames >= remaining) {
            current_ = target_;
            progress_ = rampSamples_;
            return current_;
        }

        current_ += step_ * static_cast<double>(frames);
        progress_ += frames;
        if (progress_ >= rampSamples_ || std::abs(target_ - current_) <= epsilon_) {
            current_ = target_;
            progress_ = rampSamples_;
        }
        return current_;
    }

    [[nodiscard]] double current() const noexcept { return current_; }
    [[nodiscard]] double target() const noexcept { return target_; }

private:
    double current_ = 0.0;
    double target_ = 0.0;
    double step_ = 0.0;
    std::uint32_t rampSamples_ = 1;
    std::uint32_t progress_ = 1;
    double epsilon_ = 1.0e-12;
};

}  // namespace oooo
