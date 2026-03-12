#pragma once

#include "oooo/CommonTypes.h"
#include "oooo/LinearSmoother.h"
#include "oooo/ReverbAdapter.h"
#include "oooo/Result.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace oooo {

struct SendBusGains {
  ControlValue sendBus1 = 0.0;
  ControlValue sendBus2 = 0.0;
  ControlValue sendBus3 = 0.0;
};

class FxBus {
 public:
  FxBus() = default;

  void prepare(double sampleRate, std::size_t maxBlockFrames, std::size_t maxVoices);
  void reset();

  Status setSendBus1(VoiceId voiceId, ControlValue sendBus1) noexcept;
  Status setSendBus2(VoiceId voiceId, ControlValue sendBus2) noexcept;
  Status setSendBus3(VoiceId voiceId, ControlValue sendBus3) noexcept;
  Status setSendSlewTime(Seconds sendSlewTimeSeconds) noexcept;
  Status setReverbPredelayMs(double predelayMs) noexcept;
  Status setReverbPredelayLagTime(Seconds lagTimeSeconds) noexcept;
  Status setReverbInputAmountPercent(double inputAmountPercent) noexcept;
  Status setReverbInputAmountLagTime(Seconds lagTimeSeconds) noexcept;
  Status setReverbInputLowpassCutoffHz(double cutoffHz) noexcept;
  Status setReverbInputLowpassLagTime(Seconds lagTimeSeconds) noexcept;
  Status setReverbInputHighpassCutoffHz(double cutoffHz) noexcept;
  Status setReverbInputHighpassLagTime(Seconds lagTimeSeconds) noexcept;
  Status setReverbDampingHz(double dampingHz) noexcept;
  Status setReverbDampingLagTime(Seconds lagTimeSeconds) noexcept;
  Status setReverbModulatorFrequencyHz(double frequencyHz) noexcept;
  Status setReverbModulatorFrequencyLagTime(Seconds lagTimeSeconds) noexcept;
  Status setReverbModulatorDepthMs(double depthMs) noexcept;
  Status setReverbModulatorDepthLagTime(Seconds lagTimeSeconds) noexcept;

  [[nodiscard]] Result<SendBusGains> getSendBusGains(VoiceId voiceId) const noexcept;

  void beginBlock(std::size_t numFrames);
  Status tapPostOutput(VoiceId voiceId, const AudioSample* postOutLeft,
                       const AudioSample* postOutRight, std::size_t numFrames) noexcept;
  Status mixReverbReturnIntoOutput(AudioSample* outputLeft, AudioSample* outputRight,
                                   std::size_t numFrames) noexcept;

  [[nodiscard]] std::size_t maxVoices() const { return maxVoices_; }

  [[nodiscard]] const std::vector<AudioSample>& currentReverbInputLeft() const {
    return reverbInputLeft_;
  }
  [[nodiscard]] const std::vector<AudioSample>& currentReverbInputRight() const {
    return reverbInputRight_;
  }
  [[nodiscard]] std::size_t currentBlockFrames() const { return currentBlockFrames_; }

 private:
  void startSendRamp(std::vector<ControlValue>& current,
                     std::vector<ControlValue>& target,
                     std::vector<ControlValue>& step,
                     std::vector<std::uint32_t>& progress,
                     VoiceId voiceId,
                     ControlValue value) noexcept;
  void advanceUntappedSendBus1Voices() noexcept;
  void advanceSendByFrames(ControlValue& current,
                           ControlValue target,
                           ControlValue& step,
                           std::uint32_t& progress,
                           std::uint32_t frames) noexcept;
  [[nodiscard]] bool isValidVoiceId(VoiceId voiceId) const noexcept;
  void ensureCapacity(std::size_t numFrames);
  void beginReverbEnvelopeRamp(double target) noexcept;
  double advanceReverbEnvelopeSample() noexcept;
  void setParameterLag(LinearSmoother& smoother, Seconds lagTimeSeconds) noexcept;
  void setParameterTarget(LinearSmoother& smoother, double value) noexcept;
  double advanceParameterByFrames(LinearSmoother& smoother, std::uint32_t frames) noexcept;
  void applyReverbParametersForBlock(std::uint32_t frames) noexcept;

  ReverbAdapter reverb_;

  std::size_t maxVoices_ = 0;
  std::size_t currentBlockFrames_ = 0;
  std::uint32_t sendRampSamples_ = 1;
  Seconds sendSlewTimeSeconds_ = 0.0;
  double sampleRate_ = 48000.0;

  std::vector<ControlValue> sendBus1TargetByVoice_;
  std::vector<ControlValue> sendBus2TargetByVoice_;
  std::vector<ControlValue> sendBus3TargetByVoice_;
  std::vector<ControlValue> sendBus1CurrentByVoice_;
  std::vector<ControlValue> sendBus2CurrentByVoice_;
  std::vector<ControlValue> sendBus3CurrentByVoice_;
  std::vector<ControlValue> sendBus1StepByVoice_;
  std::vector<ControlValue> sendBus2StepByVoice_;
  std::vector<ControlValue> sendBus3StepByVoice_;
  std::vector<std::uint32_t> sendBus1ProgressByVoice_;
  std::vector<std::uint32_t> sendBus2ProgressByVoice_;
  std::vector<std::uint32_t> sendBus3ProgressByVoice_;
  std::vector<bool> sendBus1TappedThisBlock_;

  std::vector<AudioSample> reverbInputLeft_;
  std::vector<AudioSample> reverbInputRight_;
  std::vector<AudioSample> reverbReturnLeft_;
  std::vector<AudioSample> reverbReturnRight_;

  bool sawReverbSendThisBlock_ = false;
  bool reverbProcessingEnabled_ = false;
  std::uint64_t reverbNoSendSamples_ = 0;
  std::uint64_t reverbIdleTimeoutSamples_ = 48000;
  std::uint32_t reverbEnvelopeRampSamples_ = 2400;
  std::uint32_t reverbEnvelopeProgress_ = 1;
  double reverbEnvelopeCurrent_ = 0.0;
  double reverbEnvelopeTarget_ = 0.0;
  double reverbEnvelopeStep_ = 0.0;

  LinearSmoother reverbPredelayMs_ {};
  LinearSmoother reverbInputAmountPercent_ {};
  LinearSmoother reverbInputLowpassCutoffHz_ {};
  LinearSmoother reverbInputHighpassCutoffHz_ {};
  LinearSmoother reverbDampingHz_ {};
  LinearSmoother reverbModulatorFrequencyHz_ {};
  LinearSmoother reverbModulatorDepthMs_ {};
};

}  // namespace oooo
