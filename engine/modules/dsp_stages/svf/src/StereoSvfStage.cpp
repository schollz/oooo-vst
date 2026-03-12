#include "oooo/StereoSvfStage.h"
#include "oooo/ParameterRanges.h"

#include <algorithm>
#include <cmath>

namespace oooo {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kMaxNormalizedCutoff = 0.4;
constexpr double kSlewEpsilon = 1.0e-12;
constexpr double kHardBypassEpsilon = 1.0e-9;
}  // namespace

StereoSvfStage::StereoSvfStage() {
  dryMixSmoother_.reset(dryMix_);
  lpMixSmoother_.reset(lpMix_);
  bpMixSmoother_.reset(bpMix_);
  hpMixSmoother_.reset(hpMix_);
  brMixSmoother_.reset(brMix_);
  cutoffSmoother_.reset(cutoffHz_);
  resonanceSmoother_.reset(resonance_);
  updateCoefficients();
}

void StereoSvfStage::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  setControlSlewTime(controlSlewTimeSeconds_);
  setCutoffHz(cutoffHz_);
  updateCoefficients();
  reset();
}

void StereoSvfStage::reset() {
  left_ = SvfChannel{};
  right_ = SvfChannel{};
}

void StereoSvfStage::setDryMix(double mix) {
  dryMixSmoother_.setTarget(clamp(mix, 0.0, 1.0));
}

void StereoSvfStage::setLowpassMix(double mix) {
  lpMixSmoother_.setTarget(clamp(mix, 0.0, 1.0));
}

void StereoSvfStage::setBandpassMix(double mix) {
  bpMixSmoother_.setTarget(clamp(mix, 0.0, 1.0));
}

void StereoSvfStage::setHighpassMix(double mix) {
  hpMixSmoother_.setTarget(clamp(mix, 0.0, 1.0));
}

void StereoSvfStage::setBandrejectMix(double mix) {
  brMixSmoother_.setTarget(clamp(mix, 0.0, 1.0));
}

void StereoSvfStage::setCutoffHz(double cutoffHz) {
  const double nyquistSafeMax = sampleRate_ * kMaxNormalizedCutoff;
  const double effectiveMax = std::min(nyquistSafeMax, kFilterCutoffHzRange.maximum);
  cutoffSmoother_.setTarget(clampToRange(cutoffHz, ParameterRange {kFilterCutoffHzRange.minimum, effectiveMax}));
}

void StereoSvfStage::setResonance(double resonance) {
  resonanceSmoother_.setTarget(clampFilterResonance(resonance));
}

void StereoSvfStage::setControlSlewTime(double seconds) {
  controlSlewTimeSeconds_ = seconds > 0.0 ? seconds : 0.0;
  dryMixSmoother_.setRampSeconds(controlSlewTimeSeconds_, sampleRate_);
  lpMixSmoother_.setRampSeconds(controlSlewTimeSeconds_, sampleRate_);
  bpMixSmoother_.setRampSeconds(controlSlewTimeSeconds_, sampleRate_);
  hpMixSmoother_.setRampSeconds(controlSlewTimeSeconds_, sampleRate_);
  brMixSmoother_.setRampSeconds(controlSlewTimeSeconds_, sampleRate_);
  cutoffSmoother_.setRampSeconds(controlSlewTimeSeconds_, sampleRate_);
  resonanceSmoother_.setRampSeconds(controlSlewTimeSeconds_, sampleRate_);
}

double StereoSvfStage::getDryMix() const { return dryMixSmoother_.target(); }

double StereoSvfStage::getLowpassMix() const { return lpMixSmoother_.target(); }

double StereoSvfStage::getBandpassMix() const { return bpMixSmoother_.target(); }

double StereoSvfStage::getHighpassMix() const { return hpMixSmoother_.target(); }

double StereoSvfStage::getBandrejectMix() const { return brMixSmoother_.target(); }

double StereoSvfStage::getCutoffHz() const { return cutoffSmoother_.target(); }

double StereoSvfStage::getResonance() const { return resonanceSmoother_.target(); }

void StereoSvfStage::processSample(double inL, double inR, double& outL,
                                   double& outR) {
  dryMix_ = dryMixSmoother_.nextSample();
  lpMix_ = lpMixSmoother_.nextSample();
  bpMix_ = bpMixSmoother_.nextSample();
  hpMix_ = hpMixSmoother_.nextSample();
  brMix_ = brMixSmoother_.nextSample();

  const bool hardBypass = dryMix_ >= (1.0 - kHardBypassEpsilon)
      && lpMix_ <= kHardBypassEpsilon
      && bpMix_ <= kHardBypassEpsilon
      && hpMix_ <= kHardBypassEpsilon
      && brMix_ <= kHardBypassEpsilon;
  if (hardBypass) {
    // Keep control smoothers advancing while bypassed to preserve timing
    // when the stage is re-enabled.
    (void)cutoffSmoother_.nextSample();
    (void)resonanceSmoother_.nextSample();
    outL = inL;
    outR = inR;
    return;
  }

  const double cutoff = cutoffSmoother_.nextSample();
  const double resonance = resonanceSmoother_.nextSample();
  if (std::abs(cutoff - cutoffHz_) > kSlewEpsilon
      || std::abs(resonance - resonance_) > kSlewEpsilon) {
    cutoffHz_ = cutoff;
    resonance_ = resonance;
    updateCoefficients();
  }

  outL = processOne(left_, inL);
  outR = processOne(right_, inR);
}

void StereoSvfStage::processBlock(const double* inL, const double* inR,
                                  double* outL, double* outR,
                                  std::size_t numFrames) {
  for (std::size_t i = 0; i < numFrames; ++i) {
    processSample(inL[i], inR[i], outL[i], outR[i]);
  }
}

double StereoSvfStage::clamp(double value, double minimum, double maximum) {
  if (value < minimum) {
    return minimum;
  }
  if (value > maximum) {
    return maximum;
  }
  return value;
}

void StereoSvfStage::updateCoefficients() {
  const double g = std::tan((kPi * cutoffHz_) / sampleRate_);
  g_ = g;
  g1_ = g_ / (1.0 + g_ * (g_ + resonance_));
  g2_ = 2.0 * (g_ + resonance_) * g1_;
  g3_ = g_ * g1_;
  g4_ = 2.0 * g1_;
}

double StereoSvfStage::processOne(SvfChannel& state, double input) {
  const double v3 = input + state.v0z - (2.0 * state.v2);
  const double previousV1 = state.v1;

  state.v1 += g1_ * v3 - g2_ * previousV1;
  state.v2 += g3_ * v3 + g4_ * previousV1;
  state.v0z = input;

  state.lp = state.v2;
  state.bp = state.v1;
  state.hp = input - resonance_ * state.v1 - state.v2;
  state.br = input - resonance_ * state.v1;

  return (input * dryMix_) + (state.lp * lpMix_) + (state.bp * bpMix_) +
         (state.hp * hpMix_) + (state.br * brMix_);
}

}  // namespace oooo
