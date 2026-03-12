#include "oooo/RoutingMatrix.h"

#include <algorithm>

#include "oooo/ParameterRanges.h"

namespace oooo {

namespace {

RoutingMatrix::StereoGain clampStereoGain(ControlValue leftGain, ControlValue rightGain) noexcept {
    RoutingMatrix::StereoGain gain {};
    gain.left = clampGainControl(leftGain);
    gain.right = clampGainControl(rightGain);
    return gain;
}

}  // namespace

RoutingMatrix::RoutingMatrix(std::uint32_t maxVoices)
    : maxVoices_(maxVoices),
      mainInputGains_(maxVoices_, StereoGain {}),
      routeGains_(static_cast<std::size_t>(maxVoices_) * static_cast<std::size_t>(maxVoices_), StereoGain {}),
      delayedSourceLeft_(maxVoices_, 0.0),
      delayedSourceRight_(maxVoices_, 0.0) {}

std::uint32_t RoutingMatrix::maxVoices() const noexcept {
    return maxVoices_;
}

bool RoutingMatrix::selfRoutingEnabled() const noexcept {
    return selfRoutingEnabled_;
}

Status RoutingMatrix::setSelfRoutingEnabled(bool enabled) noexcept {
    selfRoutingEnabled_ = enabled;
    return Status::okStatus();
}

Status RoutingMatrix::setMainInputGain(VoiceId destinationVoice, ControlValue leftGain, ControlValue rightGain) noexcept {
    if (!isValidVoice(destinationVoice)) {
        return Status {StatusCode::InvalidVoiceId};
    }

    mainInputGains_[destinationVoice.value] = clampStereoGain(leftGain, rightGain);
    return Status::okStatus();
}

Result<RoutingMatrix::StereoGain> RoutingMatrix::getMainInputGain(VoiceId destinationVoice) const noexcept {
    if (!isValidVoice(destinationVoice)) {
        return Result<StereoGain>::failure(StatusCode::InvalidVoiceId);
    }
    return Result<StereoGain>::success(mainInputGains_[destinationVoice.value]);
}

Status RoutingMatrix::clearMainInputGains() noexcept {
    std::fill(mainInputGains_.begin(), mainInputGains_.end(), StereoGain {});
    return Status::okStatus();
}

Status RoutingMatrix::setLoopRouteGain(VoiceId destinationVoice,
                                       VoiceId sourceVoice,
                                       ControlValue leftGain,
                                       ControlValue rightGain) noexcept {
    if (!isValidVoice(destinationVoice) || !isValidVoice(sourceVoice)) {
        return Status {StatusCode::InvalidVoiceId};
    }
    if (!selfRoutingEnabled_ && destinationVoice == sourceVoice) {
        return Status {StatusCode::InvalidArgument};
    }

    routeGains_[routeIndex(destinationVoice, sourceVoice)] = clampStereoGain(leftGain, rightGain);
    return Status::okStatus();
}

Result<RoutingMatrix::StereoGain> RoutingMatrix::getLoopRouteGain(VoiceId destinationVoice, VoiceId sourceVoice) const noexcept {
    if (!isValidVoice(destinationVoice) || !isValidVoice(sourceVoice)) {
        return Result<StereoGain>::failure(StatusCode::InvalidVoiceId);
    }
    if (!selfRoutingEnabled_ && destinationVoice == sourceVoice) {
        return Result<StereoGain>::success(StereoGain {});
    }
    return Result<StereoGain>::success(routeGains_[routeIndex(destinationVoice, sourceVoice)]);
}

Status RoutingMatrix::clearLoopRouteGains() noexcept {
    std::fill(routeGains_.begin(), routeGains_.end(), StereoGain {});
    return Status::okStatus();
}

Status RoutingMatrix::clearAllGains() noexcept {
    (void)clearMainInputGains();
    (void)clearLoopRouteGains();
    return Status::okStatus();
}

Status RoutingMatrix::scheduleMainInputGainChange(VoiceId destinationVoice,
                                                  std::uint64_t targetSampleTime,
                                                  ControlValue leftGain,
                                                  ControlValue rightGain) noexcept {
    if (!isValidVoice(destinationVoice)) {
        return Status {StatusCode::InvalidVoiceId};
    }

    PendingUpdate update {};
    update.type = UpdateType::MainInputGain;
    update.destinationVoice = destinationVoice;
    update.targetSampleTime = targetSampleTime;
    update.gain = clampStereoGain(leftGain, rightGain);
    update.insertionOrder = nextInsertionOrder_.fetch_add(1, std::memory_order_relaxed);
    return enqueueUpdate(update);
}

Status RoutingMatrix::scheduleLoopRouteGainChange(VoiceId destinationVoice,
                                                  VoiceId sourceVoice,
                                                  std::uint64_t targetSampleTime,
                                                  ControlValue leftGain,
                                                  ControlValue rightGain) noexcept {
    if (!isValidVoice(destinationVoice) || !isValidVoice(sourceVoice)) {
        return Status {StatusCode::InvalidVoiceId};
    }
    if (!selfRoutingEnabled_ && destinationVoice == sourceVoice) {
        return Status {StatusCode::InvalidArgument};
    }

    PendingUpdate update {};
    update.type = UpdateType::LoopRouteGain;
    update.destinationVoice = destinationVoice;
    update.sourceVoice = sourceVoice;
    update.targetSampleTime = targetSampleTime;
    update.gain = clampStereoGain(leftGain, rightGain);
    update.insertionOrder = nextInsertionOrder_.fetch_add(1, std::memory_order_relaxed);
    return enqueueUpdate(update);
}

Status RoutingMatrix::clearScheduledUpdates() noexcept {
    pendingUpdateCount_ = 0;
    nextPendingUpdateIndex_ = 0;
    return Status::okStatus();
}

Status RoutingMatrix::processBlock(std::uint64_t blockStartSampleTime,
                                   std::uint32_t numFrames,
                                   const AudioSample* mainInputLeft,
                                   const AudioSample* mainInputRight,
                                   const AudioSample* const* sourceOutputLeftByVoice,
                                   const AudioSample* const* sourceOutputRightByVoice,
                                   AudioSample* const* destinationRecordInputLeftByVoice,
                                   AudioSample* const* destinationRecordInputRightByVoice,
                                   const std::uint32_t* activeVoiceIndices,
                                   std::uint32_t activeVoiceCount) noexcept {
    if (numFrames == 0) {
        return Status::okStatus();
    }

    const Status pointerStatus = validateProcessPointers(mainInputLeft,
                                                         mainInputRight,
                                                         sourceOutputLeftByVoice,
                                                         sourceOutputRightByVoice,
                                                         destinationRecordInputLeftByVoice,
                                                         destinationRecordInputRightByVoice);
    if (!pointerStatus.ok()) {
        return pointerStatus;
    }

    const bool restrictToActiveVoices = activeVoiceIndices != nullptr;
    if (restrictToActiveVoices) {
        for (std::uint32_t i = 0; i < activeVoiceCount; ++i) {
            if (activeVoiceIndices[i] >= maxVoices_) {
                return Status {StatusCode::InvalidVoiceId};
            }
        }
    }

    ingestAndSortUpdates();

    const std::uint32_t destinationCount = restrictToActiveVoices ? activeVoiceCount : maxVoices_;
    const std::uint32_t sourceCount = restrictToActiveVoices ? activeVoiceCount : maxVoices_;

    for (std::uint32_t frame = 0; frame < numFrames; ++frame) {
        const std::uint64_t absoluteSampleTime = blockStartSampleTime + static_cast<std::uint64_t>(frame);
        applyUpdatesAtSampleTime(absoluteSampleTime);

        for (std::uint32_t destinationIndex = 0; destinationIndex < destinationCount; ++destinationIndex) {
            const std::uint32_t destination =
                restrictToActiveVoices ? activeVoiceIndices[destinationIndex] : destinationIndex;
            const StereoGain mainGain = mainInputGains_[destination];
            AudioSample sumLeft = mainInputLeft[frame] * mainGain.left;
            AudioSample sumRight = mainInputRight[frame] * mainGain.right;
            const std::size_t routeRowBase = static_cast<std::size_t>(destination) * static_cast<std::size_t>(maxVoices_);

            for (std::uint32_t sourceIndex = 0; sourceIndex < sourceCount; ++sourceIndex) {
                const std::uint32_t source = restrictToActiveVoices ? activeVoiceIndices[sourceIndex] : sourceIndex;
                if (!selfRoutingEnabled_ && source == destination) {
                    continue;
                }

                const StereoGain routeGain = routeGains_[routeRowBase + source];
                if (routeGain.left == 0.0 && routeGain.right == 0.0) {
                    continue;
                }

                AudioSample delayedLeft = delayedSourceLeft_[source];
                AudioSample delayedRight = delayedSourceRight_[source];
                if (previousSourceFrameCount_ > 0) {
                    const std::uint32_t sourceFrame = frame < previousSourceFrameCount_
                                                          ? frame
                                                          : (previousSourceFrameCount_ - 1);
                    delayedLeft = sourceOutputLeftByVoice[source][sourceFrame];
                    delayedRight = sourceOutputRightByVoice[source][sourceFrame];
                }
                sumLeft += delayedLeft * routeGain.left;
                sumRight += delayedRight * routeGain.right;
            }

            destinationRecordInputLeftByVoice[destination][frame] = sumLeft;
            destinationRecordInputRightByVoice[destination][frame] = sumRight;
        }
    }

    return Status::okStatus();
}

void RoutingMatrix::saveDelayedSources(const AudioSample* const* sourceOutputLeftByVoice,
                                       const AudioSample* const* sourceOutputRightByVoice,
                                       std::uint32_t numFrames) noexcept {
    if (numFrames == 0) {
        previousSourceFrameCount_ = 0;
        return;
    }
    const std::uint32_t lastFrame = numFrames - 1;
    for (std::uint32_t source = 0; source < maxVoices_; ++source) {
        delayedSourceLeft_[source] = sourceOutputLeftByVoice[source][lastFrame];
        delayedSourceRight_[source] = sourceOutputRightByVoice[source][lastFrame];
    }
    previousSourceFrameCount_ = numFrames;
}

bool RoutingMatrix::isValidVoice(VoiceId voice) const noexcept {
    return voice.isValid() && voice.value < maxVoices_;
}

std::size_t RoutingMatrix::routeIndex(VoiceId destinationVoice, VoiceId sourceVoice) const noexcept {
    return static_cast<std::size_t>(destinationVoice.value) * static_cast<std::size_t>(maxVoices_) + sourceVoice.value;
}

Status RoutingMatrix::validateProcessPointers(const AudioSample* mainInputLeft,
                                              const AudioSample* mainInputRight,
                                              const AudioSample* const* sourceOutputLeftByVoice,
                                              const AudioSample* const* sourceOutputRightByVoice,
                                              AudioSample* const* destinationRecordInputLeftByVoice,
                                              AudioSample* const* destinationRecordInputRightByVoice) const noexcept {
    if (mainInputLeft == nullptr || mainInputRight == nullptr || sourceOutputLeftByVoice == nullptr
        || sourceOutputRightByVoice == nullptr || destinationRecordInputLeftByVoice == nullptr
        || destinationRecordInputRightByVoice == nullptr) {
        return Status {StatusCode::NullPointer};
    }

    for (std::uint32_t voice = 0; voice < maxVoices_; ++voice) {
        if (sourceOutputLeftByVoice[voice] == nullptr || sourceOutputRightByVoice[voice] == nullptr
            || destinationRecordInputLeftByVoice[voice] == nullptr || destinationRecordInputRightByVoice[voice] == nullptr) {
            return Status {StatusCode::NullPointer};
        }
    }

    return Status::okStatus();
}

void RoutingMatrix::ingestAndSortUpdates() noexcept {
    if (pendingUpdateCount_ == 0) {
        return;
    }
    std::sort(pendingUpdates_.begin(),
              pendingUpdates_.begin() + pendingUpdateCount_,
              [](const PendingUpdate& lhs, const PendingUpdate& rhs) noexcept {
                  if (lhs.targetSampleTime != rhs.targetSampleTime) {
                      return lhs.targetSampleTime < rhs.targetSampleTime;
                  }
                  if (lhs.type != rhs.type) {
                      return static_cast<std::uint8_t>(lhs.type) < static_cast<std::uint8_t>(rhs.type);
                  }
                  return lhs.insertionOrder < rhs.insertionOrder;
              });
}

void RoutingMatrix::applyUpdatesAtSampleTime(std::uint64_t sampleTime) noexcept {
    while (nextPendingUpdateIndex_ < pendingUpdateCount_) {
        const PendingUpdate& update = pendingUpdates_[nextPendingUpdateIndex_];
        if (update.targetSampleTime > sampleTime) {
            return;
        }

        if (update.type == UpdateType::MainInputGain) {
            mainInputGains_[update.destinationVoice.value] = update.gain;
        } else if (selfRoutingEnabled_ || update.destinationVoice != update.sourceVoice) {
            routeGains_[routeIndex(update.destinationVoice, update.sourceVoice)] = update.gain;
        }
        ++nextPendingUpdateIndex_;
    }

    if (nextPendingUpdateIndex_ == pendingUpdateCount_) {
        pendingUpdateCount_ = 0;
        nextPendingUpdateIndex_ = 0;
    }
}

Status RoutingMatrix::enqueueUpdate(const PendingUpdate& update) noexcept {
    if (pendingUpdateCount_ >= pendingUpdates_.size()) {
        return Status {StatusCode::CapacityExceeded};
    }
    pendingUpdates_[pendingUpdateCount_++] = update;
    return Status::okStatus();
}

}  // namespace oooo
