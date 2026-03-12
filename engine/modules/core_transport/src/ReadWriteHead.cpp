#include "oooo/ReadWriteHead.h"

#include "oooo/ParameterRanges.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace oooo {

namespace {

bool isHeadDebugLoggingEnabled() noexcept {
    static const bool enabled = []() {
        const char* env = std::getenv("OOOO_DEBUG_HEADS");
        return env != nullptr && env[0] != '\0' && env[0] != '0';
    }();
    return enabled;
}

const char* headStateName(HeadState state) noexcept {
    switch (state) {
        case HeadState::Stopped: return "Stopped";
        case HeadState::FadeIn: return "FadeIn";
        case HeadState::Playing: return "Playing";
        case HeadState::FadeOut: return "FadeOut";
    }
    return "Unknown";
}

}  // namespace

void ReadWriteHead::reset(std::uint32_t bufferFrames,
                          std::uint32_t loopStartFrame,
                          std::uint32_t loopEndFrame,
                          double sampleRate,
                          double crossfadeTimeSeconds) noexcept {
    bufferFrames_ = bufferFrames;
    loopStartFrame_ = loopStartFrame;
    loopEndFrame_ = std::min(loopEndFrame, bufferFrames_);
    if (loopEndFrame_ <= loopStartFrame_) {
        loopEndFrame_ = std::min(loopStartFrame_ + 1u, bufferFrames_ == 0 ? 1u : bufferFrames_);
    }

    sampleRate_ = sampleRate > 1.0 ? sampleRate : 48000.0;
    crossfadeTimeSeconds_ = clampCrossfadeTimeSeconds(crossfadeTimeSeconds);

    heads_[0].reset();
    heads_[1].reset();
    activeIndex_ = 0;
    inactiveIndex_ = 1;

    heads_[activeIndex_].setState(HeadState::Playing);
    heads_[activeIndex_].setPhase(static_cast<double>(loopStartFrame_));
    heads_[activeIndex_].setPlaybackRate(1.0);
    heads_[activeIndex_].setFadeValue(1.0);
    updateFadeIncrementFor(heads_[activeIndex_]);

    heads_[inactiveIndex_].setState(HeadState::Stopped);
    heads_[inactiveIndex_].setPhase(static_cast<double>(loopStartFrame_));
    heads_[inactiveIndex_].setPlaybackRate(1.0);
    heads_[inactiveIndex_].setFadeValue(0.0);
    updateFadeIncrementFor(heads_[inactiveIndex_]);

    playbackEnabled_ = true;
    playbackRequested_ = true;
    hasLatchedStopPhase_ = false;
    latchedStopPhaseFrames_ = 0.0;
    loopEnabled_ = true;
}

void ReadWriteHead::setPlaybackEnabled(bool playbackEnabled) noexcept {
    const bool previousRequested = playbackRequested_;
    playbackRequested_ = playbackEnabled;
    if (playbackEnabled) {
        if (!playbackEnabled_) {
            startFromStopped();
            return;
        }
        hasLatchedStopPhase_ = false;
        latchedStopPhaseFrames_ = 0.0;

        for (auto& head : heads_) {
            reverseFadeOutToFadeIn(head);
        }
        return;
    }

    if (previousRequested && !playbackEnabled) {
        hasLatchedStopPhase_ = true;
        latchedStopPhaseFrames_ = activeHeadPhase();
    }

    for (auto& head : heads_) {
        beginFadeOutFromActive(head);
    }

    if (!hasAnyActiveHead()) {
        playbackEnabled_ = false;
        applyLatchedStopPosition();
    }
}

void ReadWriteHead::forceStopAtCurrentPhase() noexcept {
    playbackRequested_ = false;
    playbackEnabled_ = false;
    hasLatchedStopPhase_ = true;
    latchedStopPhaseFrames_ = activeHeadPhase();
    applyLatchedStopPosition();
}

void ReadWriteHead::setLoopEnabled(bool loopEnabled) noexcept {
    loopEnabled_ = loopEnabled;
}

void ReadWriteHead::setPlaybackRate(double playbackRate) noexcept {
    heads_[activeIndex_].setPlaybackRate(clampPlaybackRate(playbackRate));
    updateFadeIncrementFor(heads_[activeIndex_]);
    updateFadeIncrementFor(heads_[inactiveIndex_]);
}

void ReadWriteHead::setCrossfadeTimeSeconds(double crossfadeTimeSeconds) noexcept {
    crossfadeTimeSeconds_ = clampCrossfadeTimeSeconds(crossfadeTimeSeconds);
    updateFadeIncrementFor(heads_[activeIndex_]);
    updateFadeIncrementFor(heads_[inactiveIndex_]);
}

void ReadWriteHead::setLoopRegion(std::uint32_t loopStartFrame, std::uint32_t loopEndFrame) noexcept {
    if (bufferFrames_ == 0) {
        loopStartFrame_ = 0;
        loopEndFrame_ = 1;
        return;
    }

    loopStartFrame_ = std::min(loopStartFrame, bufferFrames_ - 1u);
    loopEndFrame_ = std::min(loopEndFrame, bufferFrames_);
    if (loopEndFrame_ <= loopStartFrame_) {
        loopEndFrame_ = std::min(loopStartFrame_ + 1u, bufferFrames_);
    }
}

void ReadWriteHead::cutToPositionAndRate(double targetPhaseFrames, double newHeadPlaybackRate) noexcept {
    const double clampedRate = clampPlaybackRate(newHeadPlaybackRate);
    const bool wasAudible = playbackEnabled_;
    const double previousActivePhase = activeHeadPhase();
    const double previousActiveRate = activeHeadRate();
    const HeadState previousActiveState = activeHeadState();
    const HeadState previousInactiveState = inactiveHeadState();

    if (!playbackEnabled_) {
        // While stopped, seek should still move the paused head so playback can
        // resume from the requested position without forcing an immediate fade/cut.
        SubHead& paused = heads_[activeIndex_];
        setHeadStopped(paused, targetPhaseFrames, clampedRate, true);

        SubHead& other = heads_[inactiveIndex_];
        setHeadStopped(other, paused.phase(), clampedRate, false);
        if (isHeadDebugLoggingEnabled()) {
            std::fprintf(stderr,
                         "[HEADDBG_CUT kind=explicit audible=%d target=%.2f oldActive{phase=%.2f rate=%.4f "
                         "state=%s} newActive{phase=%.2f rate=%.4f state=%s} inactiveState=%s]\n",
                         wasAudible ? 1 : 0,
                         targetPhaseFrames,
                         previousActivePhase,
                         previousActiveRate,
                         headStateName(previousActiveState),
                         activeHeadPhase(),
                         activeHeadRate(),
                         headStateName(activeHeadState()),
                         headStateName(inactiveHeadState()));
        }
        return;
    }

    SubHead& outgoing = heads_[activeIndex_];
    SubHead& incoming = heads_[inactiveIndex_];

    forceFadeOutIfNotStopped(outgoing);

    incoming.setState(HeadState::FadeIn);
    incoming.setPhase(targetPhaseFrames);
    normalizePhase(incoming);
    incoming.setPlaybackRate(clampedRate);
    incoming.setFadeValue(0.0);
    updateFadeIncrementFor(incoming);

    std::swap(activeIndex_, inactiveIndex_);
    if (isHeadDebugLoggingEnabled()) {
        std::fprintf(stderr,
                     "[HEADDBG_CUT kind=explicit audible=%d target=%.2f oldActive{phase=%.2f rate=%.4f "
                     "state=%s} oldInactiveState=%s newActive{phase=%.2f rate=%.4f state=%s} "
                     "newInactive{phase=%.2f rate=%.4f state=%s}]\n",
                     wasAudible ? 1 : 0,
                     targetPhaseFrames,
                     previousActivePhase,
                     previousActiveRate,
                     headStateName(previousActiveState),
                     headStateName(previousInactiveState),
                     activeHeadPhase(),
                     activeHeadRate(),
                     headStateName(activeHeadState()),
                     inactiveHeadPhase(),
                     inactiveHeadRate(),
                     headStateName(inactiveHeadState()));
    }
}

ReadWriteHead::FrameResult ReadWriteHead::processFrame(const AudioSample* bufferLeft,
                                                       const AudioSample* bufferRight,
                                                       std::uint32_t bufferFrames) noexcept {
    FrameResult result {};
    if (!playbackEnabled_ || bufferLeft == nullptr || bufferRight == nullptr || bufferFrames == 0) {
        return result;
    }

    SubHead& headA = heads_[0];
    SubHead& headB = heads_[1];

    const bool headAActive = headA.state() != HeadState::Stopped;
    const bool headBActive = headB.state() != HeadState::Stopped;

    if (headAActive) {
        const double gainA = headA.equalPowerGain();
        result.outputLeft += headA.readHermite(bufferLeft, bufferFrames) * gainA;
        result.outputRight += headA.readHermite(bufferRight, bufferFrames) * gainA;
    }
    if (headBActive) {
        const double gainB = headB.equalPowerGain();
        result.outputLeft += headB.readHermite(bufferLeft, bufferFrames) * gainB;
        result.outputRight += headB.readHermite(bufferRight, bufferFrames) * gainB;
    }

    const std::uint32_t activeIndexAtFrameStart = activeIndex_;
    bool wrappedA = false;
    bool wrappedB = false;
    if (headAActive) {
        headA.advanceAndWrap(loopStartFrame_, loopEndFrame_, loopEnabled_, &wrappedA);
        headA.stepFade();
    }
    if (headBActive) {
        headB.advanceAndWrap(loopStartFrame_, loopEndFrame_, loopEnabled_, &wrappedB);
        headB.stepFade();
    }

    const bool wrappedActiveHead = activeIndexAtFrameStart == 0 ? wrappedA : wrappedB;
    result.wrapped = wrappedActiveHead;
    if (result.wrapped && loopEnabled_ && playbackRequested_) {
        triggerBoundaryWrapCut();
    }

    finalizeStoppedHeads();
    return result;
}

double ReadWriteHead::activeHeadPhase() const noexcept {
    return heads_[activeIndex_].phase();
}

double ReadWriteHead::inactiveHeadPhase() const noexcept {
    return heads_[inactiveIndex_].phase();
}

double ReadWriteHead::activeHeadRate() const noexcept {
    return heads_[activeIndex_].playbackRate();
}

double ReadWriteHead::inactiveHeadRate() const noexcept {
    return heads_[inactiveIndex_].playbackRate();
}

HeadState ReadWriteHead::activeHeadState() const noexcept {
    return heads_[activeIndex_].state();
}

HeadState ReadWriteHead::inactiveHeadState() const noexcept {
    return heads_[inactiveIndex_].state();
}

ReadWriteHead::TransportStateSnapshot ReadWriteHead::transportStateSnapshot() const noexcept {
    TransportStateSnapshot snapshot {};
    snapshot.playbackRequested = playbackRequested_;
    snapshot.playbackAudible = playbackEnabled_;
    snapshot.fullyStopped = !playbackRequested_ && !hasAnyActiveHead();
    snapshot.displayPhaseFrames = hasLatchedStopPhase_ ? latchedStopPhaseFrames_ : activeHeadPhase();
    return snapshot;
}

void ReadWriteHead::triggerBoundaryWrapCut() noexcept {
    SubHead& outgoing = heads_[activeIndex_];
    SubHead& incoming = heads_[inactiveIndex_];

    const bool forward = outgoing.playbackRate() >= 0.0;
    const double previousActivePhase = outgoing.phase();
    const double previousActiveRate = outgoing.playbackRate();
    const HeadState previousActiveState = outgoing.state();
    const HeadState previousInactiveState = incoming.state();
    const double wrapTarget = static_cast<double>(forward ? loopStartFrame_ : loopEndFrame_);

    forceFadeOutIfNotStopped(outgoing);

    incoming.setState(HeadState::FadeIn);
    incoming.setPhase(wrapTarget);
    incoming.setPlaybackRate(outgoing.playbackRate());
    incoming.setFadeValue(0.0);
    updateFadeIncrementFor(incoming);

    std::swap(activeIndex_, inactiveIndex_);
    if (isHeadDebugLoggingEnabled()) {
        std::fprintf(stderr,
                     "[HEADDBG_CUT kind=wrap audible=%d target=%.2f oldActive{phase=%.2f rate=%.4f "
                     "state=%s} oldInactiveState=%s newActive{phase=%.2f rate=%.4f state=%s} "
                     "newInactive{phase=%.2f rate=%.4f state=%s}]\n",
                     playbackEnabled_ ? 1 : 0,
                     wrapTarget,
                     previousActivePhase,
                     previousActiveRate,
                     headStateName(previousActiveState),
                     headStateName(previousInactiveState),
                     activeHeadPhase(),
                     activeHeadRate(),
                     headStateName(activeHeadState()),
                     inactiveHeadPhase(),
                     inactiveHeadRate(),
                     headStateName(inactiveHeadState()));
    }
}

void ReadWriteHead::updateFadeIncrementFor(SubHead& head) noexcept {
    const double safeSampleRate = sampleRate_ > 1.0 ? sampleRate_ : 48000.0;
    const double durationSamples = std::max(1.0, crossfadeTimeSeconds_ * safeSampleRate);
    // When stopping playback, keep fade-out duration time-based so stop always
    // completes within the configured crossfade/fade time even at very low rates
    // (e.g. tape-stop factor near 1/128).
    if (!playbackRequested_ && head.state() == HeadState::FadeOut) {
        head.setFadeIncrement(1.0 / durationSamples);
        return;
    }

    const double rateScale = std::max(0.000001, std::abs(head.playbackRate()));
    head.setFadeIncrement(rateScale / durationSamples);
}

void ReadWriteHead::reverseFadeOutToFadeIn(SubHead& head) noexcept {
    if (head.state() != HeadState::FadeOut) {
        return;
    }
    head.setState(HeadState::FadeIn);
    updateFadeIncrementFor(head);
}

void ReadWriteHead::beginFadeOutFromActive(SubHead& head) noexcept {
    if (head.state() != HeadState::Playing && head.state() != HeadState::FadeIn) {
        return;
    }
    head.setState(HeadState::FadeOut);
    head.setFadeValue(1.0);
    updateFadeIncrementFor(head);
}

void ReadWriteHead::forceFadeOutIfNotStopped(SubHead& head) noexcept {
    if (head.state() == HeadState::Stopped) {
        return;
    }
    head.setState(HeadState::FadeOut);
    head.setFadeValue(1.0);
    updateFadeIncrementFor(head);
}

void ReadWriteHead::setHeadStopped(SubHead& head,
                                   double phaseFrames,
                                   double playbackRate,
                                   bool normalize) noexcept {
    head.setPhase(phaseFrames);
    if (normalize) {
        normalizePhase(head);
    }
    head.setPlaybackRate(playbackRate);
    head.setState(HeadState::Stopped);
    head.setFadeValue(0.0);
    updateFadeIncrementFor(head);
}

void ReadWriteHead::finalizeStoppedHeads() noexcept {
    if (heads_[activeIndex_].state() == HeadState::Stopped && heads_[inactiveIndex_].state() != HeadState::Stopped) {
        std::swap(activeIndex_, inactiveIndex_);
    }

    if (heads_[inactiveIndex_].state() == HeadState::Stopped) {
        heads_[inactiveIndex_].setFadeValue(0.0);
    }

    if (!playbackRequested_ && !hasAnyActiveHead()) {
        playbackEnabled_ = false;
        applyLatchedStopPosition();
    }
}

void ReadWriteHead::normalizePhase(SubHead& head) const noexcept {
    if (bufferFrames_ == 0) {
        head.setPhase(0.0);
        return;
    }

    const double frames = static_cast<double>(bufferFrames_);
    double wrapped = std::fmod(head.phase(), frames);
    if (wrapped < 0.0) {
        wrapped += frames;
    }
    head.setPhase(wrapped);
}

bool ReadWriteHead::hasAnyActiveHead() const noexcept {
    return heads_[0].state() != HeadState::Stopped || heads_[1].state() != HeadState::Stopped;
}

void ReadWriteHead::startFromStopped() noexcept {
    SubHead& active = heads_[activeIndex_];
    SubHead& inactive = heads_[inactiveIndex_];

    hasLatchedStopPhase_ = false;

    active.setState(HeadState::FadeIn);
    if (active.fadeValue() <= 0.0) {
        active.setFadeValue(0.0);
    }
    updateFadeIncrementFor(active);

    setHeadStopped(inactive, active.phase(), active.playbackRate(), false);

    playbackEnabled_ = true;
}

void ReadWriteHead::applyLatchedStopPosition() noexcept {
    if (!hasLatchedStopPhase_) {
        return;
    }

    SubHead& active = heads_[activeIndex_];
    SubHead& inactive = heads_[inactiveIndex_];

    setHeadStopped(active, latchedStopPhaseFrames_, active.playbackRate(), true);
    setHeadStopped(inactive, active.phase(), active.playbackRate(), false);

    hasLatchedStopPhase_ = false;
}

}  // namespace oooo
