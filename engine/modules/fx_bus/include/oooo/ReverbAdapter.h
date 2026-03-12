#pragma once

#include <cstddef>
#include <memory>
#include <vector>

class FVerbDSP;

namespace oooo {

class ReverbAdapter {
 public:
  ReverbAdapter();
  ~ReverbAdapter();

  ReverbAdapter(const ReverbAdapter&) = delete;
  ReverbAdapter& operator=(const ReverbAdapter&) = delete;

  void prepare(double sampleRate, std::size_t maxBlockSize = 0);
  void reset();

  void setDecay(double decayPercent);
  void setTailDensity(double tailDensityPercent);
  void setInputDiffusion1(double inputDiffusionPercent);
  void setInputDiffusion2(double inputDiffusionPercent);
  void setPredelayMs(double predelayMs);
  void setInputAmountPercent(double inputAmountPercent);
  void setInputLowpassCutoffHz(double cutoffHz);
  void setInputHighpassCutoffHz(double cutoffHz);
  void setDampingHz(double dampingHz);
  void setModulatorFrequencyHz(double frequencyHz);
  void setModulatorDepthMs(double depthMs);

  void processBlock(const double* inL, const double* inR, double* outL,
                    double* outR, std::size_t numFrames);

 private:
  static float clampPercent(double value);
  void ensureCapacity(std::size_t numFrames);

  std::unique_ptr<FVerbDSP> dsp_ {};

  std::vector<float> inLeft_;
  std::vector<float> inRight_;
  std::vector<float> outLeft_;
  std::vector<float> outRight_;

  float* inputChannels_[2] = {nullptr, nullptr};
  float* outputChannels_[2] = {nullptr, nullptr};
};

}  // namespace oooo
