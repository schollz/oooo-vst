#pragma once

#include <cstddef>
#include <cstdint>

#include "oooo/LinearSmoother.h"

namespace oooo {

class StereoSvfStage {
 public:
  StereoSvfStage();

  void prepare(double sampleRate);
  void reset();

  void setDryMix(double mix);
  void setLowpassMix(double mix);
  void setBandpassMix(double mix);
  void setHighpassMix(double mix);
  void setBandrejectMix(double mix);

  void setCutoffHz(double cutoffHz);
  void setResonance(double resonance);
  void setControlSlewTime(double seconds);

  double getDryMix() const;
  double getLowpassMix() const;
  double getBandpassMix() const;
  double getHighpassMix() const;
  double getBandrejectMix() const;
  double getCutoffHz() const;
  double getResonance() const;

  void processSample(double inL, double inR, double& outL, double& outR);
  void processBlock(const double* inL, const double* inR, double* outL,
                    double* outR, std::size_t numFrames);

 private:
  struct SvfChannel {
    double v0z = 0.0;
    double v1 = 0.0;
    double v2 = 0.0;
    double lp = 0.0;
    double bp = 0.0;
    double hp = 0.0;
    double br = 0.0;
  };

  static double clamp(double value, double minimum, double maximum);

  void updateCoefficients();
  double processOne(SvfChannel& state, double input);

  double sampleRate_ = 48000.0;
  double cutoffHz_ = 1000.0;
  double resonance_ = 1.0;

  double dryMix_ = 1.0;
  double lpMix_ = 0.0;
  double bpMix_ = 0.0;
  double hpMix_ = 0.0;
  double brMix_ = 0.0;
  double controlSlewTimeSeconds_ = 0.0;

  double g_ = 0.0;
  double g1_ = 0.0;
  double g2_ = 0.0;
  double g3_ = 0.0;
  double g4_ = 0.0;

  SvfChannel left_;
  SvfChannel right_;
  LinearSmoother dryMixSmoother_ {};
  LinearSmoother lpMixSmoother_ {};
  LinearSmoother bpMixSmoother_ {};
  LinearSmoother hpMixSmoother_ {};
  LinearSmoother brMixSmoother_ {};
  LinearSmoother cutoffSmoother_ {};
  LinearSmoother resonanceSmoother_ {};
};

}  // namespace oooo
