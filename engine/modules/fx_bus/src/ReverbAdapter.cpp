#include "oooo/ReverbAdapter.h"

#include <algorithm>

#include "FVerbDSP.h"

namespace oooo {

ReverbAdapter::ReverbAdapter() = default;

ReverbAdapter::~ReverbAdapter() = default;

void ReverbAdapter::prepare(double sampleRate, std::size_t maxBlockSize) {
  if (!dsp_) {
    dsp_ = std::make_unique<FVerbDSP>();
  }

  const int initSampleRate = sampleRate > 0.0 ? static_cast<int>(sampleRate) : 48000;
  dsp_->init(initSampleRate);
  dsp_->SetParamValue(FVerbDSP::PREDELAY, 150.0f);

  setDecay(82.0);
  setTailDensity(80.0);
  setInputDiffusion1(70.0);
  setInputDiffusion2(75.0);

  if (maxBlockSize > 0) {
    ensureCapacity(maxBlockSize);
  }
}

void ReverbAdapter::reset() {
  if (dsp_ != nullptr) {
    dsp_->instanceClear();
  }
}

void ReverbAdapter::setDecay(double decayPercent) {
  if (dsp_ != nullptr) {
    dsp_->SetParamValue(FVerbDSP::DECAY, clampPercent(decayPercent));
  }
}

void ReverbAdapter::setTailDensity(double tailDensityPercent) {
  if (dsp_ != nullptr) {
    dsp_->SetParamValue(FVerbDSP::TAIL_DENSITY,
                        clampPercent(tailDensityPercent));
  }
}

void ReverbAdapter::setInputDiffusion1(double inputDiffusionPercent) {
  if (dsp_ != nullptr) {
    dsp_->SetParamValue(FVerbDSP::INPUT_DIFFUSION_1,
                        clampPercent(inputDiffusionPercent));
  }
}

void ReverbAdapter::setInputDiffusion2(double inputDiffusionPercent) {
  if (dsp_ != nullptr) {
    dsp_->SetParamValue(FVerbDSP::INPUT_DIFFUSION_2,
                        clampPercent(inputDiffusionPercent));
  }
}

void ReverbAdapter::setPredelayMs(double predelayMs) {
  if (dsp_ != nullptr) {
    dsp_->SetParamValue(FVerbDSP::PREDELAY, static_cast<float>(predelayMs));
  }
}

void ReverbAdapter::setInputAmountPercent(double inputAmountPercent) {
  if (dsp_ != nullptr) {
    dsp_->SetParamValue(FVerbDSP::INPUT_AMOUNT, clampPercent(inputAmountPercent));
  }
}

void ReverbAdapter::setInputLowpassCutoffHz(double cutoffHz) {
  if (dsp_ != nullptr) {
    dsp_->SetParamValue(FVerbDSP::INPUT_LOW_PASS_CUTOFF, static_cast<float>(cutoffHz));
  }
}

void ReverbAdapter::setInputHighpassCutoffHz(double cutoffHz) {
  if (dsp_ != nullptr) {
    dsp_->SetParamValue(FVerbDSP::INPUT_HIGH_PASS_CUTOFF, static_cast<float>(cutoffHz));
  }
}

void ReverbAdapter::setDampingHz(double dampingHz) {
  if (dsp_ != nullptr) {
    dsp_->SetParamValue(FVerbDSP::DAMPING, static_cast<float>(dampingHz));
  }
}

void ReverbAdapter::setModulatorFrequencyHz(double frequencyHz) {
  if (dsp_ != nullptr) {
    dsp_->SetParamValue(FVerbDSP::MODULATOR_FREQUENCY, static_cast<float>(frequencyHz));
  }
}

void ReverbAdapter::setModulatorDepthMs(double depthMs) {
  if (dsp_ != nullptr) {
    dsp_->SetParamValue(FVerbDSP::MODULATOR_DEPTH, static_cast<float>(depthMs));
  }
}

void ReverbAdapter::processBlock(const double* inL, const double* inR,
                                 double* outL, double* outR,
                                 std::size_t numFrames) {
  if (dsp_ == nullptr || numFrames == 0) {
    return;
  }

  ensureCapacity(numFrames);

  for (std::size_t i = 0; i < numFrames; ++i) {
    inLeft_[i] = static_cast<float>(inL[i]);
    inRight_[i] = static_cast<float>(inR[i]);
  }

  dsp_->compute(static_cast<int>(numFrames), inputChannels_, outputChannels_);

  for (std::size_t i = 0; i < numFrames; ++i) {
    outL[i] = static_cast<double>(outLeft_[i]);
    outR[i] = static_cast<double>(outRight_[i]);
  }
}

float ReverbAdapter::clampPercent(double value) {
  if (value < 0.0) {
    return 0.0f;
  }
  if (value > 100.0) {
    return 100.0f;
  }
  return static_cast<float>(value);
}

void ReverbAdapter::ensureCapacity(std::size_t numFrames) {
  if (inLeft_.size() >= numFrames) {
    return;
  }

  inLeft_.resize(numFrames);
  inRight_.resize(numFrames);
  outLeft_.resize(numFrames);
  outRight_.resize(numFrames);

  inputChannels_[0] = inLeft_.data();
  inputChannels_[1] = inRight_.data();
  outputChannels_[0] = outLeft_.data();
  outputChannels_[1] = outRight_.data();
}

}  // namespace oooo
