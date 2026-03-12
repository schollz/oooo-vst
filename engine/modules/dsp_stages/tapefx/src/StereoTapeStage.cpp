#include "oooo/StereoTapeStage.h"
#include "oooo/ParameterRanges.h"

#include <cmath>

namespace oooo {

namespace {
constexpr double kFollowerAttackSeconds = 0.001;
constexpr double kFollowerDecaySeconds = 0.020;
constexpr double kPi = 3.14159265358979323846;
}  // namespace

StereoTapeStage::StereoTapeStage() { prepare(sampleRate_); }

void StereoTapeStage::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  followerAttackCoeff_ = std::exp(-1.0 / (kFollowerAttackSeconds * sampleRate_));
  followerDecayCoeff_ = std::exp(-1.0 / (kFollowerDecaySeconds * sampleRate_));
  updateBassCoefficients();
  reset();
}

void StereoTapeStage::reset() {
  dcInputL_ = 0.0;
  dcOutputL_ = 0.0;
  dcInputR_ = 0.0;
  dcOutputR_ = 0.0;
  followerState_ = 0.0;
  bassX1L_ = 0.0;
  bassX2L_ = 0.0;
  bassY1L_ = 0.0;
  bassY2L_ = 0.0;
  bassX1R_ = 0.0;
  bassX2R_ = 0.0;
  bassY1R_ = 0.0;
  bassY2R_ = 0.0;
}

void StereoTapeStage::setTapeBias(double bias) {
  tapeBias_ = clampTapeBias(bias);
}

void StereoTapeStage::setTapePregain(double pregain) {
  tapePregain_ = clampTapePregain(pregain);
}

void StereoTapeStage::setTapeBassFrequency(double frequencyHz) {
  tapeBassFrequencyHz_ = clampTapeBassFrequencyHz(frequencyHz);
  updateBassCoefficients();
}

void StereoTapeStage::setTapeBassBoost(double boostDb) {
  tapeBassBoostDb_ = clampTapeBassBoostDb(boostDb);
  updateBassCoefficients();
}

void StereoTapeStage::setTapeBassQ(double q) {
  tapeBassQ_ = clampTapeBassQ(q);
  updateBassCoefficients();
}

double StereoTapeStage::getTapeBias() const { return tapeBias_; }

double StereoTapeStage::getTapePregain() const { return tapePregain_; }

double StereoTapeStage::getTapeBassFrequency() const { return tapeBassFrequencyHz_; }

double StereoTapeStage::getTapeBassBoost() const { return tapeBassBoostDb_; }

double StereoTapeStage::getTapeBassQ() const { return tapeBassQ_; }

double StereoTapeStage::getFollowerValue() const { return followerState_; }

void StereoTapeStage::processSample(double& inOutL, double& inOutR) {
  inOutL *= tapePregain_;
  inOutR *= tapePregain_;

  const double controlMagnitude =
      (std::abs(inOutL) > std::abs(inOutR)) ? std::abs(inOutL) : std::abs(inOutR);
  const double followerValue = updateFollower(controlMagnitude);

  inOutL = std::tanh(inOutL + (followerValue * tapeBias_));
  inOutR = std::tanh(inOutR + (followerValue * tapeBias_));

  const double currentL = inOutL;
  const double currentR = inOutR;

  inOutL = currentL - dcInputL_ + (dcGain_ * dcOutputL_);
  inOutR = currentR - dcInputR_ + (dcGain_ * dcOutputR_);

  dcInputL_ = currentL;
  dcInputR_ = currentR;
  dcOutputL_ = inOutL;
  dcOutputR_ = inOutR;

  inOutL = std::tanh(inOutL);
  inOutR = std::tanh(inOutR);

  inOutL = processBassSample(inOutL, bassX1L_, bassX2L_, bassY1L_, bassY2L_);
  inOutR = processBassSample(inOutR, bassX1R_, bassX2R_, bassY1R_, bassY2R_);
}

void StereoTapeStage::processBlock(double* inOutL, double* inOutR,
                                   std::size_t numFrames) {
  for (std::size_t i = 0; i < numFrames; ++i) {
    processSample(inOutL[i], inOutR[i]);
  }
}

double StereoTapeStage::updateFollower(double inputMagnitude) {
  if (inputMagnitude > followerState_) {
    followerState_ = (followerAttackCoeff_ * followerState_) +
                     ((1.0 - followerAttackCoeff_) * inputMagnitude);
  } else {
    followerState_ = (followerDecayCoeff_ * followerState_) +
                     ((1.0 - followerDecayCoeff_) * inputMagnitude);
  }
  return followerState_;
}

void StereoTapeStage::updateBassCoefficients() {
  const double clampedFrequency = clampTapeBassFrequencyHz(tapeBassFrequencyHz_);
  const double clampedBoostDb = clampTapeBassBoostDb(tapeBassBoostDb_);
  const double clampedQ = clampTapeBassQ(tapeBassQ_);

  // Avoid invalid math if sample-rate or normalized frequency are out of range.
  const double safeSampleRate = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
  const double nyquist = 0.5 * safeSampleRate;
  const double frequency = std::fmin(std::fmax(clampedFrequency, 1.0), nyquist * 0.98);

  if (clampedBoostDb <= 0.0) {
    bassB0_ = 1.0;
    bassB1_ = 0.0;
    bassB2_ = 0.0;
    bassA1_ = 0.0;
    bassA2_ = 0.0;
    return;
  }

  const double linearGain = std::pow(10.0, clampedBoostDb / 20.0);
  const double rootLinearGain = std::sqrt(linearGain);
  const double k = std::tan(kPi * (frequency / safeSampleRate));
  const double q = clampedQ;

  const double denom = 1.0 + (1.0 / q) * k + (k * k);
  if (denom <= 0.0) {
    bassB0_ = 1.0;
    bassB1_ = 0.0;
    bassB2_ = 0.0;
    bassA1_ = 0.0;
    bassA2_ = 0.0;
    return;
  }

  const double norm = 1.0 / denom;
  bassB0_ = (1.0 + (rootLinearGain / q) * k + linearGain * k * k) * norm;
  bassB1_ = (2.0 * (linearGain * k * k - 1.0)) * norm;
  bassB2_ = (1.0 - (rootLinearGain / q) * k + linearGain * k * k) * norm;
  bassA1_ = (2.0 * (k * k - 1.0)) * norm;
  bassA2_ = (1.0 - (1.0 / q) * k + k * k) * norm;
}

double StereoTapeStage::processBassSample(double input,
                                          double& x1,
                                          double& x2,
                                          double& y1,
                                          double& y2) const {
  const double output = (bassB0_ * input) + (bassB1_ * x1) + (bassB2_ * x2)
      - (bassA1_ * y1) - (bassA2_ * y2);
  x2 = x1;
  x1 = input;
  y2 = y1;
  y1 = output;
  return output;
}

}  // namespace oooo
