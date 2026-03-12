#include "oooo/CoreTransport.h"
#include "oooo/ParameterRanges.h"
#include "oooo/RecordingConstants.h"

#include <algorithm>
#include <cmath>

namespace oooo {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kMaxNormalizedCutoff = 0.48;
constexpr double kMinCutoffHz = 20.0;
constexpr double kButterworthResonance = 1.41421356237309504880;  // sqrt(2) → Q = 1/sqrt(2)
constexpr double kCutoffChangeThreshold = 0.5;  // Hz, avoid recomputing coefficients needlessly

std::uint32_t wrapFrameIndex(double framePosition, std::uint32_t bufferFrames) noexcept {
    if (bufferFrames == 0) {
        return 0;
    }

    const double frames = static_cast<double>(bufferFrames);
    double wrapped = std::fmod(framePosition, frames);
    if (wrapped < 0.0) {
        wrapped += frames;
    }
    return static_cast<std::uint32_t>(wrapped) % bufferFrames;
}

double wrapPhaseToRange(double phase,
                        double rangeStart,
                        double rangeEnd) noexcept {
    const double rangeLength = rangeEnd - rangeStart;
    if (!(rangeLength > 0.0)) {
        return rangeStart;
    }
    double wrapped = std::fmod(phase - rangeStart, rangeLength);
    if (wrapped < 0.0) {
        wrapped += rangeLength;
    }
    return rangeStart + wrapped;
}

std::uint32_t wrapFrameIndexInRange(double framePosition,
                                    std::uint32_t rangeStartFrame,
                                    std::uint32_t rangeEndFrame) noexcept {
    if (rangeEndFrame <= rangeStartFrame) {
        return rangeStartFrame;
    }
    const double rangeStart = static_cast<double>(rangeStartFrame);
    const double rangeEnd = static_cast<double>(rangeEndFrame);
    return static_cast<std::uint32_t>(wrapPhaseToRange(framePosition, rangeStart, rangeEnd));
}

double wrappedPhaseError(double target, double current, std::uint32_t bufferFrames) noexcept {
    if (bufferFrames == 0) {
        return target - current;
    }
    const double frames = static_cast<double>(bufferFrames);
    double delta = std::fmod(target - current, frames);
    if (delta > frames * 0.5) {
        delta -= frames;
    } else if (delta < -frames * 0.5) {
        delta += frames;
    }
    return delta;
}

double wrappedPhaseErrorInRange(double target,
                                double current,
                                std::uint32_t rangeStartFrame,
                                std::uint32_t rangeEndFrame) noexcept {
    if (rangeEndFrame <= rangeStartFrame) {
        return target - current;
    }
    const double rangeStart = static_cast<double>(rangeStartFrame);
    const double rangeLength = static_cast<double>(rangeEndFrame - rangeStartFrame);
    const double wrappedTarget = wrapPhaseToRange(target, rangeStart, static_cast<double>(rangeEndFrame));
    const double wrappedCurrent = wrapPhaseToRange(current, rangeStart, static_cast<double>(rangeEndFrame));
    double delta = std::fmod(wrappedTarget - wrappedCurrent, rangeLength);
    if (delta > rangeLength * 0.5) {
        delta -= rangeLength;
    } else if (delta < -rangeLength * 0.5) {
        delta += rangeLength;
    }
    return delta;
}
}  // namespace

// --- AntiAliasFilter implementation ---

int CoreTransport::WriteResampler::processFrame(AudioSample sample) noexcept {
    inIndex = (inIndex + 1u) & 3u;
    in[inIndex] = sample;
    primedCount = std::min<std::uint32_t>(primedCount + 1u, 4u);

    if (rate <= 1.0e-12) {
        out[0] = sample;
        return 1;
    }

    auto interpolate = [&](double fraction) {
        const auto i0 = (inIndex + 1u) & 3u;
        const auto i1 = (inIndex + 2u) & 3u;
        const auto i2 = (inIndex + 3u) & 3u;
        const auto i3 = inIndex;
        return SubHead::hermite4Point3rdOrder(in[i0], in[i1], in[i2], in[i3], fraction);
    };

    if (rate > 1.0) {
        const double p = phase + rate;
        const int framesToWrite = static_cast<int>(p);
        if (framesToWrite <= 0) {
            phase = p;
            return 0;
        }

        const int clampedFrames = std::min<int>(framesToWrite, static_cast<int>(kOutFrames));
        if (primedCount < 4u) {
            for (int i = 0; i < clampedFrames; ++i) {
                out[static_cast<std::size_t>(i)] = sample;
            }
            phase = p - static_cast<double>(framesToWrite);
            return clampedFrames;
        }

        double fraction = (1.0 - phase) * invRate;
        for (int i = 0; i < clampedFrames; ++i) {
            out[static_cast<std::size_t>(i)] = interpolate(fraction);
            fraction += invRate;
        }
        phase = p - static_cast<double>(framesToWrite);
        return clampedFrames;
    }

    const double p = phase + rate;
    const int framesToWrite = static_cast<int>(p);
    if (framesToWrite > 0) {
        if (primedCount < 4u) {
            out[0] = sample;
            phase = p - static_cast<double>(framesToWrite);
            return 1;
        }

        const double fraction = (1.0 - phase) * invRate;
        if (fraction <= 1.0e-9 || (1.0 - fraction) <= 1.0e-9) {
            out[0] = sample;
        } else {
            out[0] = interpolate(fraction);
        }
        phase = p - static_cast<double>(framesToWrite);
        return 1;
    }

    phase = p;
    return 0;
}

void CoreTransport::AntiAliasFilter::prepare(double sampleRate) noexcept {
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    reset();
    currentCutoff_ = 0.0;
    setCutoff(sampleRate_ * kMaxNormalizedCutoff);
}

void CoreTransport::AntiAliasFilter::reset() noexcept {
    left = {};
    right = {};
}

void CoreTransport::AntiAliasFilter::setCutoff(double cutoffHz) noexcept {
    const double maxCutoff = sampleRate_ * kMaxNormalizedCutoff;
    const double clamped = std::min(std::max(cutoffHz, kMinCutoffHz), maxCutoff);
    if (std::abs(clamped - currentCutoff_) < kCutoffChangeThreshold) {
        return;
    }
    currentCutoff_ = clamped;
    const double g = std::tan(kPi * clamped / sampleRate_);
    g1_ = g / (1.0 + g * (g + kButterworthResonance));
    g2_ = 2.0 * (g + kButterworthResonance) * g1_;
    g3_ = g * g1_;
    g4_ = 2.0 * g1_;
}

void CoreTransport::AntiAliasFilter::updateCutoffForRate(double absRate) noexcept {
    // cutoff = Nyquist / rate. When rate <= 1.0, cutoff >= Nyquist → clamped to max.
    const double nyquist = sampleRate_ * 0.5;
    const double effectiveRate = std::max(absRate, 1.0e-6);
    setCutoff(nyquist / effectiveRate);
}

AudioSample CoreTransport::AntiAliasFilter::processOneLp(Channel& ch, double input) noexcept {
    const double v3 = input + ch.v0z - 2.0 * ch.v2;
    const double pv1 = ch.v1;
    ch.v1 += g1_ * v3 - g2_ * pv1;
    ch.v2 += g3_ * v3 + g4_ * pv1;
    ch.v0z = input;
    return ch.v2;  // lowpass output
}

void CoreTransport::AntiAliasFilter::processSample(double inL, double inR,
                                                    double& outL, double& outR) noexcept {
    outL = processOneLp(left, inL);
    outR = processOneLp(right, inR);
}

// --- CoreTransport implementation ---

void CoreTransport::initialize(double sampleRate,
                               AudioSample* bufferLeft,
                               AudioSample* bufferRight,
                               std::uint32_t bufferFrames,
                               std::uint32_t loopStartFrame,
                               std::uint32_t loopEndFrame,
                               double crossfadeTimeSeconds) noexcept {
    bufferLeft_ = bufferLeft;
    bufferRight_ = bufferRight;
    bufferFrames_ = bufferFrames;
    loopStartFrame_ = loopStartFrame;
    loopEndFrame_ = loopEndFrame;
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    playbackRate_ = 1.0;
    recordEnabled_ = false;
    loopEnabled_ = true;
    writeCursorPhase_ = 0.0;
    writeCursorDirection_ = 1.0;
    writeCursorInitialized_ = false;
    lastWriteActivitySnapshot_.writeIndexCount = 0;
    lastWriteActivitySnapshot_.overflowed = false;

    antiAliasFilter_.prepare(sampleRate_);
    writeResamplerLeft_.reset();
    writeResamplerRight_.reset();

    readWriteHead_.reset(bufferFrames, loopStartFrame, loopEndFrame, sampleRate, crossfadeTimeSeconds);
    readWriteHead_.setPlaybackRate(playbackRate_);
}

void CoreTransport::setPlaybackEnabled(bool playbackEnabled) noexcept {
    readWriteHead_.setPlaybackEnabled(playbackEnabled);
}

void CoreTransport::forceStopAtCurrentPhase() noexcept {
    readWriteHead_.forceStopAtCurrentPhase();
}

void CoreTransport::setRecordEnabled(bool recordEnabled) noexcept {
    recordEnabled_ = recordEnabled;
}

void CoreTransport::setLoopEnabled(bool loopEnabled) noexcept {
    loopEnabled_ = loopEnabled;
    readWriteHead_.setLoopEnabled(loopEnabled);
}

void CoreTransport::setPlaybackRate(double playbackRate) noexcept {
    playbackRate_ = clampPlaybackRate(playbackRate);
    readWriteHead_.setPlaybackRate(playbackRate_);
}

void CoreTransport::setCrossfadeTimeSeconds(double crossfadeTimeSeconds) noexcept {
    readWriteHead_.setCrossfadeTimeSeconds(crossfadeTimeSeconds);
}

void CoreTransport::setLoopRegion(std::uint32_t loopStartFrame, std::uint32_t loopEndFrame) noexcept {
    if (bufferFrames_ == 0) {
        loopStartFrame_ = 0;
        loopEndFrame_ = 1;
    } else {
        loopStartFrame_ = std::min(loopStartFrame, bufferFrames_ - 1u);
        loopEndFrame_ = std::min(loopEndFrame, bufferFrames_);
        if (loopEndFrame_ <= loopStartFrame_) {
            loopEndFrame_ = std::min(loopStartFrame_ + 1u, bufferFrames_);
        }
    }
    readWriteHead_.setLoopRegion(loopStartFrame, loopEndFrame);
}

void CoreTransport::cutToPositionAndRate(double targetPhaseFrames, double newHeadPlaybackRate) noexcept {
    playbackRate_ = clampPlaybackRate(newHeadPlaybackRate);
    readWriteHead_.cutToPositionAndRate(targetPhaseFrames, playbackRate_);
}

void CoreTransport::processBlock(const ProcessContext& context) noexcept {
    if (context.outputLeft == nullptr || context.outputRight == nullptr) {
        return;
    }
    lastWriteActivitySnapshot_.writeIndexCount = 0;
    lastWriteActivitySnapshot_.overflowed = false;

    for (std::uint32_t i = 0; i < context.numFrames; ++i) {
        const AudioSample inLeft = context.inputLeft != nullptr ? context.inputLeft[i] : 0.0;
        const AudioSample inRight = context.inputRight != nullptr ? context.inputRight[i] : 0.0;
        const double readPhase = readWriteHead_.activeHeadPhase();
        const double readRate = readWriteHead_.activeHeadRate();

        const auto frame = readWriteHead_.processFrame(bufferLeft_, bufferRight_, bufferFrames_);
        context.outputLeft[i] = frame.outputLeft;
        context.outputRight[i] = frame.outputRight;

        if (recordEnabled_ && bufferLeft_ != nullptr && bufferRight_ != nullptr && bufferFrames_ > 0) {
            // Anti-alias filter: track cutoff to Nyquist / abs(rate) to prevent
            // aliasing when buffer content is played back at non-unity rates.
            // Only active when abs(rate) > 1.0; at unity rate no filtering is needed.
            const double absRate = std::abs(playbackRate_);
            double filteredLeft = inLeft;
            double filteredRight = inRight;
            if (absRate > 1.0) {
                antiAliasFilter_.updateCutoffForRate(absRate);
                antiAliasFilter_.processSample(inLeft, inRight, filteredLeft, filteredRight);
            } else {
                // Keep filter primed with input so there's no transient when rate crosses 1.0
                antiAliasFilter_.processSample(inLeft, inRight, filteredLeft, filteredRight);
                filteredLeft = inLeft;
                filteredRight = inRight;
            }

            const double writeRate = std::abs(playbackRate_);
            writeResamplerLeft_.setRate(writeRate);
            writeResamplerRight_.setRate(writeRate);
            const int writeFramesLeft = writeResamplerLeft_.processFrame(filteredLeft);
            const int writeFramesRight = writeResamplerRight_.processFrame(filteredRight);
            const int writeFrames = std::min(writeFramesLeft, writeFramesRight);
            if (writeFrames <= 0) {
                continue;
            }

            const auto* writeSamplesLeft = writeResamplerLeft_.output();
            const auto* writeSamplesRight = writeResamplerRight_.output();
            const double direction = readRate >= 0.0 ? 1.0 : -1.0;
            const double desiredWritePhase = readPhase
                - (direction * static_cast<double>(kTransportWriteOffsetFrames));
            const bool constrainToLoopRange =
                loopEnabled_ && (loopEndFrame_ > loopStartFrame_);
            const double writePhase = constrainToLoopRange
                ? wrapPhaseToRange(desiredWritePhase,
                                   static_cast<double>(loopStartFrame_),
                                   static_cast<double>(loopEndFrame_))
                : desiredWritePhase;
            // Keep a continuous write cursor so rate-slew recording doesn't jitter
            // between integer write indices from repeated read-phase quantization.
            // Re-anchor only when first initialized, direction changes, or phase
            // error indicates the cursor has drifted too far from desired phase.
            const double phaseError = constrainToLoopRange
                ? wrappedPhaseErrorInRange(writePhase, writeCursorPhase_, loopStartFrame_, loopEndFrame_)
                : wrappedPhaseError(writePhase, writeCursorPhase_, bufferFrames_);
            if (!writeCursorInitialized_
                || (direction != writeCursorDirection_)
                || std::abs(phaseError) > 2.0) {
                writeCursorPhase_ = writePhase;
                writeCursorDirection_ = direction;
                writeCursorInitialized_ = true;
            }

            const double keepGain = clampGainControl(context.bufferKeepGain);
            const double inputGain = clampGainControl(context.inputWriteGain);

            for (int w = 0; w < writeFrames; ++w) {
                const std::uint32_t writeIndex = constrainToLoopRange
                    ? wrapFrameIndexInRange(writeCursorPhase_, loopStartFrame_, loopEndFrame_)
                    : wrapFrameIndex(writeCursorPhase_, bufferFrames_);
                if (lastWriteActivitySnapshot_.writeIndexCount < lastWriteActivitySnapshot_.writeIndices.size()) {
                    lastWriteActivitySnapshot_.writeIndices[lastWriteActivitySnapshot_.writeIndexCount] = writeIndex;
                    ++lastWriteActivitySnapshot_.writeIndexCount;
                } else {
                    lastWriteActivitySnapshot_.overflowed = true;
                }
                const AudioSample mixedLeft = (bufferLeft_[writeIndex] * keepGain)
                    + (writeSamplesLeft[static_cast<std::size_t>(w)] * inputGain);
                const AudioSample mixedRight = (bufferRight_[writeIndex] * keepGain)
                    + (writeSamplesRight[static_cast<std::size_t>(w)] * inputGain);
                bufferLeft_[writeIndex] = mixedLeft;
                bufferRight_[writeIndex] = mixedRight;
                // Advance in continuous phase space; commit index is derived only
                // at write time, which avoids zipper-like write-position modulation.
                writeCursorPhase_ += direction;
            }
        }
    }
}

double CoreTransport::activeHeadPhase() const noexcept {
    return readWriteHead_.activeHeadPhase();
}

double CoreTransport::inactiveHeadPhase() const noexcept {
    return readWriteHead_.inactiveHeadPhase();
}

double CoreTransport::activeHeadRate() const noexcept {
    return readWriteHead_.activeHeadRate();
}

double CoreTransport::inactiveHeadRate() const noexcept {
    return readWriteHead_.inactiveHeadRate();
}

HeadState CoreTransport::activeHeadState() const noexcept {
    return readWriteHead_.activeHeadState();
}

HeadState CoreTransport::inactiveHeadState() const noexcept {
    return readWriteHead_.inactiveHeadState();
}

double CoreTransport::displayHeadPhase() const noexcept {
    return readWriteHead_.transportStateSnapshot().displayPhaseFrames;
}

ReadWriteHead::TransportStateSnapshot CoreTransport::transportStateSnapshot() const noexcept {
    return readWriteHead_.transportStateSnapshot();
}

const CoreTransport::WriteActivitySnapshot& CoreTransport::lastWriteActivitySnapshot() const noexcept {
    return lastWriteActivitySnapshot_;
}

}  // namespace oooo
