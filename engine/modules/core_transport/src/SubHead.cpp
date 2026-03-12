#include "oooo/SubHead.h"

#include <algorithm>
#include <cmath>

namespace oooo {

double SubHead::hermite4Point3rdOrder(double sampleMinus1,
                                       double sample0,
                                       double sample1,
                                       double sample2,
                                       double fraction) noexcept {
    const double c0 = sample0;
    const double c1 = 0.5 * (sample1 - sampleMinus1);
    const double c2 = sampleMinus1 - (2.5 * sample0) + (2.0 * sample1) - (0.5 * sample2);
    const double c3 = (0.5 * (sample2 - sampleMinus1)) + (1.5 * (sample0 - sample1));

    const double t = std::clamp(fraction, 0.0, 1.0);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

void SubHead::reset() noexcept {
    state_ = HeadState::Stopped;
    phaseFrames_ = 0.0;
    playbackRate_ = 1.0;
    fadeValue_ = 0.0;
    fadeIncrement_ = 0.0;
}

void SubHead::setState(HeadState state) noexcept {
    state_ = state;
}

void SubHead::setPhase(PhaseValue phaseFrames) noexcept {
    phaseFrames_ = phaseFrames;
}

void SubHead::setPlaybackRate(double playbackRate) noexcept {
    playbackRate_ = playbackRate;
}

void SubHead::setFadeValue(double fadeValue) noexcept {
    fadeValue_ = std::clamp(fadeValue, 0.0, 1.0);
}

void SubHead::setFadeIncrement(double fadeIncrement) noexcept {
    fadeIncrement_ = fadeIncrement;
}

HeadState SubHead::state() const noexcept {
    return state_;
}

PhaseValue SubHead::phase() const noexcept {
    return phaseFrames_;
}

double SubHead::playbackRate() const noexcept {
    return playbackRate_;
}

double SubHead::fadeValue() const noexcept {
    return fadeValue_;
}

double SubHead::equalPowerGain() const noexcept {
    constexpr double kHalfPi = 1.5707963267948966;
    // Smoothstep the fade parameter so the gain curve has zero derivative
    // at both endpoints, ensuring C1 continuity at crossfade onset/offset.
    const double t = fadeValue_;
    const double s = t * t * (3.0 - 2.0 * t);
    return std::sin(s * kHalfPi);
}

AudioSample SubHead::readHermite(const AudioSample* channelBuffer, std::uint32_t bufferFrames) const noexcept {
    if (channelBuffer == nullptr || bufferFrames == 0) {
        return 0.0;
    }

    const double base = std::floor(phaseFrames_);
    const double fraction = phaseFrames_ - base;

    const auto i0 = wrapFrameIndex(base, bufferFrames);
    const auto im1 = wrapFrameIndex(base - 1.0, bufferFrames);
    const auto i1 = wrapFrameIndex(base + 1.0, bufferFrames);
    const auto i2 = wrapFrameIndex(base + 2.0, bufferFrames);

    return hermite4Point3rdOrder(channelBuffer[im1], channelBuffer[i0], channelBuffer[i1], channelBuffer[i2], fraction);
}

void SubHead::advanceAndWrap(std::uint32_t loopStartFrame,
                             std::uint32_t loopEndFrame,
                             bool loopEnabled,
                             bool* wrappedOut) noexcept {
    if (wrappedOut != nullptr) {
        *wrappedOut = false;
    }

    const double loopStart = static_cast<double>(loopStartFrame);
    const double loopEnd = static_cast<double>(loopEndFrame);
    phaseFrames_ += playbackRate_;

    if (loopEnabled) {
        if (playbackRate_ >= 0.0 && phaseFrames_ >= loopEnd) {
            if (wrappedOut != nullptr) {
                *wrappedOut = true;
            }
        } else if (playbackRate_ < 0.0 && phaseFrames_ < loopStart) {
            if (wrappedOut != nullptr) {
                *wrappedOut = true;
            }
        }
        return;
    }

    if (playbackRate_ >= 0.0 && phaseFrames_ >= loopEnd) {
        phaseFrames_ = loopEnd;
        state_ = HeadState::Stopped;
        fadeValue_ = 0.0;
    } else if (playbackRate_ < 0.0 && phaseFrames_ < loopStart) {
        phaseFrames_ = loopStart;
        state_ = HeadState::Stopped;
        fadeValue_ = 0.0;
    }
}

void SubHead::stepFade() noexcept {
    if (state_ == HeadState::FadeIn) {
        fadeValue_ = std::clamp(fadeValue_ + fadeIncrement_, 0.0, 1.0);
        if (fadeValue_ >= 1.0) {
            state_ = HeadState::Playing;
            fadeValue_ = 1.0;
        }
    } else if (state_ == HeadState::FadeOut) {
        fadeValue_ = std::clamp(fadeValue_ - fadeIncrement_, 0.0, 1.0);
        if (fadeValue_ <= 0.0) {
            state_ = HeadState::Stopped;
            fadeValue_ = 0.0;
        }
    }
}

std::uint32_t SubHead::wrapFrameIndex(double framePosition, std::uint32_t bufferFrames) noexcept {
    if (bufferFrames == 0) {
        return 0;
    }

    const double frames = static_cast<double>(bufferFrames);
    double wrapped = std::fmod(framePosition, frames);
    if (wrapped < 0.0) {
        wrapped += frames;
    }
    return static_cast<std::uint32_t>(wrapped);
}

}  // namespace oooo
