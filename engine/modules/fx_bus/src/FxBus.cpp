#include "oooo/FxBus.h"

#include "oooo/ParameterRanges.h"

#include <algorithm>
#include <cmath>

namespace oooo {

namespace {
constexpr double kReverbEnvelopeRampSeconds = 0.05;
constexpr double kSilenceThreshold = 1.0e-12;
constexpr Seconds kDefaultReverbParameterLagSeconds = 0.1;
constexpr double kPredelayMinMs = 0.0;
constexpr double kPredelayMaxMs = 300.0;
constexpr double kPredelayDefaultMs = 150.0;
constexpr double kInputAmountMinPercent = 0.0;
constexpr double kInputAmountMaxPercent = 100.0;
constexpr double kInputAmountDefaultPercent = 100.0;
constexpr double kInputLowpassMinHz = 1.0;
constexpr double kInputLowpassMaxHz = 20000.0;
constexpr double kInputLowpassDefaultHz = 10000.0;
constexpr double kInputHighpassMinHz = 1.0;
constexpr double kInputHighpassMaxHz = 1000.0;
constexpr double kInputHighpassDefaultHz = 100.0;
constexpr double kDampingMinHz = 10.0;
constexpr double kDampingMaxHz = 20000.0;
constexpr double kDampingDefaultHz = 5500.0;
constexpr double kModFrequencyMinHz = 0.01;
constexpr double kModFrequencyMaxHz = 4.0;
constexpr double kModFrequencyDefaultHz = 1.0;
constexpr double kModDepthMinMs = 0.0;
constexpr double kModDepthMaxMs = 10.0;
constexpr double kModDepthDefaultMs = 0.5;
}  // namespace

void FxBus::prepare(double sampleRate, std::size_t maxBlockFrames,
                    std::size_t maxVoices) {
  maxVoices_ = maxVoices;
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  sendBus1TargetByVoice_.assign(maxVoices_, 0.0);
  sendBus2TargetByVoice_.assign(maxVoices_, 0.0);
  sendBus3TargetByVoice_.assign(maxVoices_, 0.0);
  sendBus1CurrentByVoice_.assign(maxVoices_, 0.0);
  sendBus2CurrentByVoice_.assign(maxVoices_, 0.0);
  sendBus3CurrentByVoice_.assign(maxVoices_, 0.0);
  sendBus1StepByVoice_.assign(maxVoices_, 0.0);
  sendBus2StepByVoice_.assign(maxVoices_, 0.0);
  sendBus3StepByVoice_.assign(maxVoices_, 0.0);
  sendBus1ProgressByVoice_.assign(maxVoices_, 1);
  sendBus2ProgressByVoice_.assign(maxVoices_, 1);
  sendBus3ProgressByVoice_.assign(maxVoices_, 1);
  sendBus1TappedThisBlock_.assign(maxVoices_, false);

  reverb_.prepare(sampleRate, maxBlockFrames);
  reverb_.reset();

  (void)setSendSlewTime(sendSlewTimeSeconds_);

  currentBlockFrames_ = 0;
  sawReverbSendThisBlock_ = false;
  reverbProcessingEnabled_ = false;
  reverbNoSendSamples_ = 0;
  reverbIdleTimeoutSamples_ = static_cast<std::uint64_t>(std::max(1.0, sampleRate_ * 1.0));
  reverbEnvelopeRampSamples_ = static_cast<std::uint32_t>(std::max(1.0, sampleRate_ * kReverbEnvelopeRampSeconds));
  reverbEnvelopeProgress_ = reverbEnvelopeRampSamples_;
  reverbEnvelopeCurrent_ = 0.0;
  reverbEnvelopeTarget_ = 0.0;
  reverbEnvelopeStep_ = 0.0;

  reverbPredelayMs_.reset(kPredelayDefaultMs);
  reverbInputAmountPercent_.reset(kInputAmountDefaultPercent);
  reverbInputLowpassCutoffHz_.reset(kInputLowpassDefaultHz);
  reverbInputHighpassCutoffHz_.reset(kInputHighpassDefaultHz);
  reverbDampingHz_.reset(kDampingDefaultHz);
  reverbModulatorFrequencyHz_.reset(kModFrequencyDefaultHz);
  reverbModulatorDepthMs_.reset(kModDepthDefaultMs);
  setParameterLag(reverbPredelayMs_, kDefaultReverbParameterLagSeconds);
  setParameterLag(reverbInputAmountPercent_, kDefaultReverbParameterLagSeconds);
  setParameterLag(reverbInputLowpassCutoffHz_, kDefaultReverbParameterLagSeconds);
  setParameterLag(reverbInputHighpassCutoffHz_, kDefaultReverbParameterLagSeconds);
  setParameterLag(reverbDampingHz_, kDefaultReverbParameterLagSeconds);
  setParameterLag(reverbModulatorFrequencyHz_, kDefaultReverbParameterLagSeconds);
  setParameterLag(reverbModulatorDepthMs_, kDefaultReverbParameterLagSeconds);
  reverb_.setPredelayMs(kPredelayDefaultMs);
  reverb_.setInputAmountPercent(kInputAmountDefaultPercent);
  reverb_.setInputLowpassCutoffHz(kInputLowpassDefaultHz);
  reverb_.setInputHighpassCutoffHz(kInputHighpassDefaultHz);
  reverb_.setDampingHz(kDampingDefaultHz);
  reverb_.setModulatorFrequencyHz(kModFrequencyDefaultHz);
  reverb_.setModulatorDepthMs(kModDepthDefaultMs);
  ensureCapacity(maxBlockFrames);
}

void FxBus::reset() {
  reverb_.reset();
  currentBlockFrames_ = 0;
  sawReverbSendThisBlock_ = false;
  reverbProcessingEnabled_ = false;
  reverbNoSendSamples_ = 0;
  reverbEnvelopeCurrent_ = 0.0;
  reverbEnvelopeTarget_ = 0.0;
  reverbEnvelopeStep_ = 0.0;
  reverbEnvelopeProgress_ = reverbEnvelopeRampSamples_;
  std::fill(reverbInputLeft_.begin(), reverbInputLeft_.end(), 0.0);
  std::fill(reverbInputRight_.begin(), reverbInputRight_.end(), 0.0);
  std::fill(reverbReturnLeft_.begin(), reverbReturnLeft_.end(), 0.0);
  std::fill(reverbReturnRight_.begin(), reverbReturnRight_.end(), 0.0);
}

Status FxBus::setSendBus1(VoiceId voiceId, ControlValue sendBus1) noexcept {
  if (!isValidVoiceId(voiceId)) {
    return Status {StatusCode::InvalidVoiceId};
  }

  startSendRamp(sendBus1CurrentByVoice_,
                sendBus1TargetByVoice_,
                sendBus1StepByVoice_,
                sendBus1ProgressByVoice_,
                voiceId,
                clampSendBus1(sendBus1));
  return Status::okStatus();
}

Status FxBus::setSendBus2(VoiceId voiceId, ControlValue sendBus2) noexcept {
  if (!isValidVoiceId(voiceId)) {
    return Status {StatusCode::InvalidVoiceId};
  }

  startSendRamp(sendBus2CurrentByVoice_,
                sendBus2TargetByVoice_,
                sendBus2StepByVoice_,
                sendBus2ProgressByVoice_,
                voiceId,
                clampSendBus2(sendBus2));
  return Status::okStatus();
}

Status FxBus::setSendBus3(VoiceId voiceId, ControlValue sendBus3) noexcept {
  if (!isValidVoiceId(voiceId)) {
    return Status {StatusCode::InvalidVoiceId};
  }

  startSendRamp(sendBus3CurrentByVoice_,
                sendBus3TargetByVoice_,
                sendBus3StepByVoice_,
                sendBus3ProgressByVoice_,
                voiceId,
                clampSendBus3(sendBus3));
  return Status::okStatus();
}

Status FxBus::setSendSlewTime(Seconds sendSlewTimeSeconds) noexcept {
  sendSlewTimeSeconds_ = sendSlewTimeSeconds > 0.0 ? sendSlewTimeSeconds : 0.0;
  if (sendSlewTimeSeconds_ <= 0.0 || !(sampleRate_ > 0.0)) {
    sendRampSamples_ = 1;
  } else {
    sendRampSamples_ = std::max<std::uint32_t>(
        1, static_cast<std::uint32_t>(std::llround(sendSlewTimeSeconds_ * sampleRate_)));
  }

  for (std::size_t i = 0; i < maxVoices_; ++i) {
    const VoiceId voiceId {static_cast<std::uint32_t>(i)};
    startSendRamp(sendBus1CurrentByVoice_,
                  sendBus1TargetByVoice_,
                  sendBus1StepByVoice_,
                  sendBus1ProgressByVoice_,
                  voiceId,
                  sendBus1TargetByVoice_[i]);
    startSendRamp(sendBus2CurrentByVoice_,
                  sendBus2TargetByVoice_,
                  sendBus2StepByVoice_,
                  sendBus2ProgressByVoice_,
                  voiceId,
                  sendBus2TargetByVoice_[i]);
    startSendRamp(sendBus3CurrentByVoice_,
                  sendBus3TargetByVoice_,
                  sendBus3StepByVoice_,
                  sendBus3ProgressByVoice_,
                  voiceId,
                  sendBus3TargetByVoice_[i]);
  }
  return Status::okStatus();
}

Status FxBus::setReverbPredelayMs(double predelayMs) noexcept {
  if (std::isnan(predelayMs)) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterTarget(reverbPredelayMs_, std::clamp(predelayMs, kPredelayMinMs, kPredelayMaxMs));
  return Status::okStatus();
}

Status FxBus::setReverbPredelayLagTime(Seconds lagTimeSeconds) noexcept {
  if (std::isnan(lagTimeSeconds) || lagTimeSeconds < 0.0) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterLag(reverbPredelayMs_, lagTimeSeconds);
  return Status::okStatus();
}

Status FxBus::setReverbInputAmountPercent(double inputAmountPercent) noexcept {
  if (std::isnan(inputAmountPercent)) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterTarget(reverbInputAmountPercent_,
                     std::clamp(inputAmountPercent, kInputAmountMinPercent, kInputAmountMaxPercent));
  return Status::okStatus();
}

Status FxBus::setReverbInputAmountLagTime(Seconds lagTimeSeconds) noexcept {
  if (std::isnan(lagTimeSeconds) || lagTimeSeconds < 0.0) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterLag(reverbInputAmountPercent_, lagTimeSeconds);
  return Status::okStatus();
}

Status FxBus::setReverbInputLowpassCutoffHz(double cutoffHz) noexcept {
  if (std::isnan(cutoffHz)) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterTarget(reverbInputLowpassCutoffHz_, std::clamp(cutoffHz, kInputLowpassMinHz, kInputLowpassMaxHz));
  return Status::okStatus();
}

Status FxBus::setReverbInputLowpassLagTime(Seconds lagTimeSeconds) noexcept {
  if (std::isnan(lagTimeSeconds) || lagTimeSeconds < 0.0) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterLag(reverbInputLowpassCutoffHz_, lagTimeSeconds);
  return Status::okStatus();
}

Status FxBus::setReverbInputHighpassCutoffHz(double cutoffHz) noexcept {
  if (std::isnan(cutoffHz)) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterTarget(reverbInputHighpassCutoffHz_,
                     std::clamp(cutoffHz, kInputHighpassMinHz, kInputHighpassMaxHz));
  return Status::okStatus();
}

Status FxBus::setReverbInputHighpassLagTime(Seconds lagTimeSeconds) noexcept {
  if (std::isnan(lagTimeSeconds) || lagTimeSeconds < 0.0) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterLag(reverbInputHighpassCutoffHz_, lagTimeSeconds);
  return Status::okStatus();
}

Status FxBus::setReverbDampingHz(double dampingHz) noexcept {
  if (std::isnan(dampingHz)) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterTarget(reverbDampingHz_, std::clamp(dampingHz, kDampingMinHz, kDampingMaxHz));
  return Status::okStatus();
}

Status FxBus::setReverbDampingLagTime(Seconds lagTimeSeconds) noexcept {
  if (std::isnan(lagTimeSeconds) || lagTimeSeconds < 0.0) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterLag(reverbDampingHz_, lagTimeSeconds);
  return Status::okStatus();
}

Status FxBus::setReverbModulatorFrequencyHz(double frequencyHz) noexcept {
  if (std::isnan(frequencyHz)) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterTarget(reverbModulatorFrequencyHz_, std::clamp(frequencyHz, kModFrequencyMinHz, kModFrequencyMaxHz));
  return Status::okStatus();
}

Status FxBus::setReverbModulatorFrequencyLagTime(Seconds lagTimeSeconds) noexcept {
  if (std::isnan(lagTimeSeconds) || lagTimeSeconds < 0.0) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterLag(reverbModulatorFrequencyHz_, lagTimeSeconds);
  return Status::okStatus();
}

Status FxBus::setReverbModulatorDepthMs(double depthMs) noexcept {
  if (std::isnan(depthMs)) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterTarget(reverbModulatorDepthMs_, std::clamp(depthMs, kModDepthMinMs, kModDepthMaxMs));
  return Status::okStatus();
}

Status FxBus::setReverbModulatorDepthLagTime(Seconds lagTimeSeconds) noexcept {
  if (std::isnan(lagTimeSeconds) || lagTimeSeconds < 0.0) {
    return Status {StatusCode::InvalidArgument};
  }
  setParameterLag(reverbModulatorDepthMs_, lagTimeSeconds);
  return Status::okStatus();
}

Result<SendBusGains> FxBus::getSendBusGains(VoiceId voiceId) const noexcept {
  if (!isValidVoiceId(voiceId)) {
    return Result<SendBusGains>::failure(StatusCode::InvalidVoiceId);
  }

  SendBusGains gains {};
  gains.sendBus1 = sendBus1TargetByVoice_[voiceId.value];
  gains.sendBus2 = sendBus2TargetByVoice_[voiceId.value];
  gains.sendBus3 = sendBus3TargetByVoice_[voiceId.value];
  return Result<SendBusGains>::success(gains);
}

void FxBus::beginBlock(std::size_t numFrames) {
  currentBlockFrames_ = numFrames;
  ensureCapacity(numFrames);
  std::fill(sendBus1TappedThisBlock_.begin(), sendBus1TappedThisBlock_.end(), false);
  sawReverbSendThisBlock_ = false;

  std::fill(reverbInputLeft_.begin(), reverbInputLeft_.begin() + numFrames, 0.0);
  std::fill(reverbInputRight_.begin(), reverbInputRight_.begin() + numFrames, 0.0);

  for (std::size_t voice = 0; voice < maxVoices_; ++voice) {
    advanceSendByFrames(sendBus2CurrentByVoice_[voice],
                        sendBus2TargetByVoice_[voice],
                        sendBus2StepByVoice_[voice],
                        sendBus2ProgressByVoice_[voice],
                        static_cast<std::uint32_t>(numFrames));
    advanceSendByFrames(sendBus3CurrentByVoice_[voice],
                        sendBus3TargetByVoice_[voice],
                        sendBus3StepByVoice_[voice],
                        sendBus3ProgressByVoice_[voice],
                        static_cast<std::uint32_t>(numFrames));
  }
}

Status FxBus::tapPostOutput(VoiceId voiceId, const AudioSample* postOutLeft,
                            const AudioSample* postOutRight,
                            std::size_t numFrames) noexcept {
  if (!isValidVoiceId(voiceId) || postOutLeft == nullptr || postOutRight == nullptr) {
    return isValidVoiceId(voiceId) ? Status {StatusCode::NullPointer} : Status {StatusCode::InvalidVoiceId};
  }

  if (currentBlockFrames_ == 0) {
    beginBlock(numFrames);
  }

  if (numFrames != currentBlockFrames_) {
    return Status {StatusCode::InvalidArgument};
  }

  sendBus1TappedThisBlock_[voiceId.value] = true;
  ControlValue& sendCurrent = sendBus1CurrentByVoice_[voiceId.value];
  ControlValue& sendStep = sendBus1StepByVoice_[voiceId.value];
  std::uint32_t& sendProgress = sendBus1ProgressByVoice_[voiceId.value];
  const ControlValue sendTarget = sendBus1TargetByVoice_[voiceId.value];

  const bool sendSettled = sendRampSamples_ <= 1
      || sendProgress >= sendRampSamples_
      || std::abs(sendTarget - sendCurrent) <= 1.0e-12;
  if (sendSettled) {
    sendCurrent = sendTarget;
    sendProgress = sendRampSamples_;
    if (sendCurrent == 0.0) {
      return Status::okStatus();
    }

    sawReverbSendThisBlock_ = true;
    for (std::size_t i = 0; i < numFrames; ++i) {
      reverbInputLeft_[i] += postOutLeft[i] * sendCurrent;
      reverbInputRight_[i] += postOutRight[i] * sendCurrent;
    }
    return Status::okStatus();
  }

  for (std::size_t i = 0; i < numFrames; ++i) {
    sendCurrent += sendStep;
    ++sendProgress;
    if (sendProgress >= sendRampSamples_ || std::abs(sendTarget - sendCurrent) <= 1.0e-12) {
      sendCurrent = sendTarget;
      sendProgress = sendRampSamples_;
    }
    const AudioSample sendBus1 = sendCurrent;
    if (sendBus1 == 0.0) {
      continue;
    }
    sawReverbSendThisBlock_ = true;
    reverbInputLeft_[i] += postOutLeft[i] * sendBus1;
    reverbInputRight_[i] += postOutRight[i] * sendBus1;
  }

  return Status::okStatus();
}

Status FxBus::mixReverbReturnIntoOutput(AudioSample* outputLeft,
                                        AudioSample* outputRight,
                                        std::size_t numFrames) noexcept {
  if (outputLeft == nullptr || outputRight == nullptr) {
    return Status {StatusCode::NullPointer};
  }

  if (currentBlockFrames_ == 0) {
    beginBlock(numFrames);
  }

  if (numFrames != currentBlockFrames_) {
    return Status {StatusCode::InvalidArgument};
  }

  advanceUntappedSendBus1Voices();
  applyReverbParametersForBlock(static_cast<std::uint32_t>(numFrames));

  if (sawReverbSendThisBlock_) {
    reverbNoSendSamples_ = 0;
    reverbProcessingEnabled_ = true;
    beginReverbEnvelopeRamp(1.0);
  } else {
    reverbNoSendSamples_ += static_cast<std::uint64_t>(numFrames);
    if (reverbNoSendSamples_ >= reverbIdleTimeoutSamples_) {
      beginReverbEnvelopeRamp(0.0);
    }
  }

  if (reverbProcessingEnabled_ || reverbEnvelopeCurrent_ > kSilenceThreshold || reverbEnvelopeTarget_ > 0.0) {
    reverb_.processBlock(reverbInputLeft_.data(), reverbInputRight_.data(),
                         reverbReturnLeft_.data(), reverbReturnRight_.data(),
                         numFrames);

    for (std::size_t i = 0; i < numFrames; ++i) {
      const double env = advanceReverbEnvelopeSample();
      outputLeft[i] += reverbReturnLeft_[i] * env;
      outputRight[i] += reverbReturnRight_[i] * env;
    }

    if (reverbEnvelopeTarget_ <= 0.0
        && reverbEnvelopeCurrent_ <= kSilenceThreshold
        && reverbNoSendSamples_ >= reverbIdleTimeoutSamples_) {
      reverbProcessingEnabled_ = false;
      std::fill(reverbReturnLeft_.begin(), reverbReturnLeft_.begin() + numFrames, 0.0);
      std::fill(reverbReturnRight_.begin(), reverbReturnRight_.begin() + numFrames, 0.0);
    }
  }

  return Status::okStatus();
}

bool FxBus::isValidVoiceId(VoiceId voiceId) const noexcept {
  return voiceId.isValid() && static_cast<std::size_t>(voiceId.value) < maxVoices_;
}

void FxBus::ensureCapacity(std::size_t numFrames) {
  if (reverbInputLeft_.size() >= numFrames) {
    return;
  }

  reverbInputLeft_.resize(numFrames, 0.0);
  reverbInputRight_.resize(numFrames, 0.0);
  reverbReturnLeft_.resize(numFrames, 0.0);
  reverbReturnRight_.resize(numFrames, 0.0);
}

void FxBus::startSendRamp(std::vector<ControlValue>& current,
                          std::vector<ControlValue>& target,
                          std::vector<ControlValue>& step,
                          std::vector<std::uint32_t>& progress,
                          VoiceId voiceId,
                          ControlValue value) noexcept {
  target[voiceId.value] = value;
  if (sendRampSamples_ <= 1 || std::abs(target[voiceId.value] - current[voiceId.value]) <= 1.0e-12) {
    current[voiceId.value] = target[voiceId.value];
    step[voiceId.value] = 0.0;
    progress[voiceId.value] = sendRampSamples_;
    return;
  }

  progress[voiceId.value] = 0;
  step[voiceId.value] =
      (target[voiceId.value] - current[voiceId.value]) / static_cast<double>(sendRampSamples_);
}

void FxBus::advanceUntappedSendBus1Voices() noexcept {
  for (std::size_t voice = 0; voice < maxVoices_; ++voice) {
    if (sendBus1TappedThisBlock_[voice]) {
      continue;
    }
    advanceSendByFrames(sendBus1CurrentByVoice_[voice],
                        sendBus1TargetByVoice_[voice],
                        sendBus1StepByVoice_[voice],
                        sendBus1ProgressByVoice_[voice],
                        static_cast<std::uint32_t>(currentBlockFrames_));
  }
}

void FxBus::advanceSendByFrames(ControlValue& current,
                                ControlValue target,
                                ControlValue& step,
                                std::uint32_t& progress,
                                std::uint32_t frames) noexcept {
  if (frames == 0) {
    return;
  }
  if (sendRampSamples_ <= 1 || progress >= sendRampSamples_ || std::abs(target - current) <= 1.0e-12) {
    current = target;
    progress = sendRampSamples_;
    return;
  }

  const std::uint32_t remaining = sendRampSamples_ - progress;
  if (frames >= remaining) {
    current = target;
    progress = sendRampSamples_;
    return;
  }

  current += step * static_cast<double>(frames);
  progress += frames;
  if (progress >= sendRampSamples_ || std::abs(target - current) <= 1.0e-12) {
    current = target;
    progress = sendRampSamples_;
  }
}

void FxBus::beginReverbEnvelopeRamp(double target) noexcept {
  target = std::clamp(target, 0.0, 1.0);
  if (std::abs(target - reverbEnvelopeTarget_) <= 1.0e-12
      && std::abs(target - reverbEnvelopeCurrent_) <= 1.0e-12) {
    return;
  }

  reverbEnvelopeTarget_ = target;
  if (reverbEnvelopeRampSamples_ <= 1) {
    reverbEnvelopeCurrent_ = reverbEnvelopeTarget_;
    reverbEnvelopeStep_ = 0.0;
    reverbEnvelopeProgress_ = reverbEnvelopeRampSamples_;
    return;
  }

  reverbEnvelopeProgress_ = 0;
  reverbEnvelopeStep_ =
      (reverbEnvelopeTarget_ - reverbEnvelopeCurrent_) / static_cast<double>(reverbEnvelopeRampSamples_);
}

double FxBus::advanceReverbEnvelopeSample() noexcept {
  if (reverbEnvelopeProgress_ >= reverbEnvelopeRampSamples_
      || std::abs(reverbEnvelopeTarget_ - reverbEnvelopeCurrent_) <= 1.0e-12) {
    reverbEnvelopeCurrent_ = reverbEnvelopeTarget_;
    return reverbEnvelopeCurrent_;
  }

  reverbEnvelopeCurrent_ += reverbEnvelopeStep_;
  ++reverbEnvelopeProgress_;
  if (reverbEnvelopeProgress_ >= reverbEnvelopeRampSamples_
      || std::abs(reverbEnvelopeTarget_ - reverbEnvelopeCurrent_) <= 1.0e-12) {
    reverbEnvelopeCurrent_ = reverbEnvelopeTarget_;
  }
  return reverbEnvelopeCurrent_;
}

void FxBus::setParameterLag(LinearSmoother& smoother, Seconds lagTimeSeconds) noexcept {
  smoother.setRampSeconds(lagTimeSeconds > 0.0 ? lagTimeSeconds : 0.0, sampleRate_);
}

void FxBus::setParameterTarget(LinearSmoother& smoother, double value) noexcept {
  smoother.setTarget(value);
}

double FxBus::advanceParameterByFrames(LinearSmoother& smoother, std::uint32_t frames) noexcept {
  return smoother.advanceByFrames(frames);
}

void FxBus::applyReverbParametersForBlock(std::uint32_t frames) noexcept {
  reverb_.setPredelayMs(advanceParameterByFrames(reverbPredelayMs_, frames));
  reverb_.setInputAmountPercent(advanceParameterByFrames(reverbInputAmountPercent_, frames));
  reverb_.setInputLowpassCutoffHz(advanceParameterByFrames(reverbInputLowpassCutoffHz_, frames));
  reverb_.setInputHighpassCutoffHz(advanceParameterByFrames(reverbInputHighpassCutoffHz_, frames));
  reverb_.setDampingHz(advanceParameterByFrames(reverbDampingHz_, frames));
  reverb_.setModulatorFrequencyHz(advanceParameterByFrames(reverbModulatorFrequencyHz_, frames));
  reverb_.setModulatorDepthMs(advanceParameterByFrames(reverbModulatorDepthMs_, frames));
}

}  // namespace oooo
