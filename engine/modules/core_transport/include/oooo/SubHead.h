#pragma once

#include <array>
#include <cstdint>

#include "oooo/CommonTypes.h"

namespace oooo {

class SubHead final {
public:
    static double hermite4Point3rdOrder(double sampleMinus1,
                                        double sample0,
                                        double sample1,
                                        double sample2,
                                        double fraction) noexcept;

    void reset() noexcept;
    void setState(HeadState state) noexcept;
    void setPhase(PhaseValue phaseFrames) noexcept;
    void setPlaybackRate(double playbackRate) noexcept;
    void setFadeValue(double fadeValue) noexcept;
    void setFadeIncrement(double fadeIncrement) noexcept;

    [[nodiscard]] HeadState state() const noexcept;
    [[nodiscard]] PhaseValue phase() const noexcept;
    [[nodiscard]] double playbackRate() const noexcept;
    [[nodiscard]] double fadeValue() const noexcept;
    [[nodiscard]] double equalPowerGain() const noexcept;

    [[nodiscard]] AudioSample readHermite(const AudioSample* channelBuffer, std::uint32_t bufferFrames) const noexcept;

    void advanceAndWrap(std::uint32_t loopStartFrame,
                        std::uint32_t loopEndFrame,
                        bool loopEnabled,
                        bool* wrappedOut) noexcept;

    void stepFade() noexcept;

private:
    static std::uint32_t wrapFrameIndex(double framePosition, std::uint32_t bufferFrames) noexcept;

    HeadState state_ {HeadState::Stopped};
    PhaseValue phaseFrames_ = 0.0;
    double playbackRate_ = 1.0;
    double fadeValue_ = 0.0;
    double fadeIncrement_ = 0.0;
};

}  // namespace oooo
