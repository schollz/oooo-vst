#pragma once

#include <array>
#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "oooo/CommonTypes.h"
#include "oooo/ReadWriteHead.h"

namespace oooo {

class CoreTransport final {
public:
    static constexpr std::size_t kMaxWriteActivityIndicesPerCall = 2048;

    struct WriteActivitySnapshot {
        std::array<std::uint32_t, kMaxWriteActivityIndicesPerCall> writeIndices {};
        std::uint32_t writeIndexCount = 0;
        bool overflowed = false;
    };

    struct ProcessContext {
        const AudioSample* inputLeft = nullptr;
        const AudioSample* inputRight = nullptr;
        AudioSample* outputLeft = nullptr;
        AudioSample* outputRight = nullptr;
        std::uint32_t numFrames = 0;
        double bufferKeepGain = 0.0;
        double inputWriteGain = 1.0;
    };

    void initialize(double sampleRate,
                    AudioSample* bufferLeft,
                    AudioSample* bufferRight,
                    std::uint32_t bufferFrames,
                    std::uint32_t loopStartFrame,
                    std::uint32_t loopEndFrame,
                    double crossfadeTimeSeconds) noexcept;

    void setPlaybackEnabled(bool playbackEnabled) noexcept;
    void forceStopAtCurrentPhase() noexcept;
    void setRecordEnabled(bool recordEnabled) noexcept;
    void setLoopEnabled(bool loopEnabled) noexcept;
    void setPlaybackRate(double playbackRate) noexcept;
    void setCrossfadeTimeSeconds(double crossfadeTimeSeconds) noexcept;
    void setLoopRegion(std::uint32_t loopStartFrame, std::uint32_t loopEndFrame) noexcept;

    void cutToPositionAndRate(double targetPhaseFrames, double newHeadPlaybackRate) noexcept;

    void processBlock(const ProcessContext& context) noexcept;

    [[nodiscard]] double activeHeadPhase() const noexcept;
    [[nodiscard]] double inactiveHeadPhase() const noexcept;
    [[nodiscard]] double activeHeadRate() const noexcept;
    [[nodiscard]] double inactiveHeadRate() const noexcept;
    [[nodiscard]] HeadState activeHeadState() const noexcept;
    [[nodiscard]] HeadState inactiveHeadState() const noexcept;
    [[nodiscard]] double displayHeadPhase() const noexcept;
    [[nodiscard]] ReadWriteHead::TransportStateSnapshot transportStateSnapshot() const noexcept;
    [[nodiscard]] const WriteActivitySnapshot& lastWriteActivitySnapshot() const noexcept;

private:
    struct WriteResampler {
        static constexpr std::size_t kInFrames = 4;
        static constexpr std::size_t kOutFrames = 8;

        void reset() noexcept {
            in = {0.0, 0.0, 0.0, 0.0};
            out = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
            inIndex = 0;
            primedCount = 0;
            phase = 0.0;
            rate = 1.0;
            invRate = 1.0;
        }

        void setRate(double newRate) noexcept {
            rate = std::max(0.0, newRate);
            invRate = rate > 1.0e-12 ? (1.0 / rate) : 0.0;
        }

        int processFrame(AudioSample sample) noexcept;
        [[nodiscard]] const AudioSample* output() const noexcept { return out.data(); }

        std::array<AudioSample, kInFrames> in {0.0, 0.0, 0.0, 0.0};
        std::array<AudioSample, kOutFrames> out {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        std::size_t inIndex = 0;
        std::uint32_t primedCount = 0;
        double phase = 0.0;
        double rate = 1.0;
        double invRate = 1.0;
    };

    // Butterworth 2nd-order SVF lowpass for write-path anti-aliasing.
    // Cutoff tracks Nyquist / abs(playbackRate) to prevent aliasing
    // when recorded content is played back at non-unity rates.
    struct AntiAliasFilter {
        struct Channel {
            double v0z = 0.0;
            double v1 = 0.0;
            double v2 = 0.0;
        };

        Channel left {};
        Channel right {};
        double g1_ = 0.0;
        double g2_ = 0.0;
        double g3_ = 0.0;
        double g4_ = 0.0;
        double sampleRate_ = 48000.0;
        double currentCutoff_ = 0.0;

        void prepare(double sampleRate) noexcept;
        void reset() noexcept;
        void setCutoff(double cutoffHz) noexcept;
        void updateCutoffForRate(double absRate) noexcept;
        AudioSample processOneLp(Channel& ch, double input) noexcept;
        void processSample(double inL, double inR, double& outL, double& outR) noexcept;
    };

    ReadWriteHead readWriteHead_ {};
    AntiAliasFilter antiAliasFilter_ {};
    AudioSample* bufferLeft_ = nullptr;
    AudioSample* bufferRight_ = nullptr;
    std::uint32_t bufferFrames_ = 0;
    std::uint32_t loopStartFrame_ = 0;
    std::uint32_t loopEndFrame_ = 1;
    double sampleRate_ = 48000.0;
    double playbackRate_ = 1.0;
    bool recordEnabled_ = false;
    bool loopEnabled_ = true;
    // Continuous write cursor state used to keep write-position evolution smooth
    // while playbackRate slews during recording.
    double writeCursorPhase_ = 0.0;
    double writeCursorDirection_ = 1.0;
    bool writeCursorInitialized_ = false;
    WriteResampler writeResamplerLeft_ {};
    WriteResampler writeResamplerRight_ {};
    WriteActivitySnapshot lastWriteActivitySnapshot_ {};
};

}  // namespace oooo
