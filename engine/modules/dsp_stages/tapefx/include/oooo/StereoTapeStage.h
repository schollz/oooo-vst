#pragma once

#include <cstddef>

namespace oooo {

class StereoTapeStage {
 public:
  StereoTapeStage();

  void prepare(double sampleRate);
  void reset();

  void setTapeBias(double bias);
  void setTapePregain(double pregain);
  void setTapeBassFrequency(double frequencyHz);
  void setTapeBassBoost(double boostDb);
  void setTapeBassQ(double q);

  double getTapeBias() const;
  double getTapePregain() const;
  double getTapeBassFrequency() const;
  double getTapeBassBoost() const;
  double getTapeBassQ() const;
  double getFollowerValue() const;

  void processSample(double& inOutL, double& inOutR);
  void processBlock(double* inOutL, double* inOutR, std::size_t numFrames);

 private:
  double updateFollower(double inputMagnitude);

  double sampleRate_ = 48000.0;

  double tapeBias_ = 0.0;
  double tapePregain_ = 1.0;
  double tapeBassFrequencyHz_ = 110.0;
  double tapeBassBoostDb_ = 0.0;
  double tapeBassQ_ = 0.7071067811865476;

  double bassB0_ = 1.0;
  double bassB1_ = 0.0;
  double bassB2_ = 0.0;
  double bassA1_ = 0.0;
  double bassA2_ = 0.0;
  double bassX1L_ = 0.0;
  double bassX2L_ = 0.0;
  double bassY1L_ = 0.0;
  double bassY2L_ = 0.0;
  double bassX1R_ = 0.0;
  double bassX2R_ = 0.0;
  double bassY1R_ = 0.0;
  double bassY2R_ = 0.0;

  double dcGain_ = 0.99;
  double dcInputL_ = 0.0;
  double dcOutputL_ = 0.0;
  double dcInputR_ = 0.0;
  double dcOutputR_ = 0.0;

  double followerAttackCoeff_ = 0.0;
  double followerDecayCoeff_ = 0.0;
  double followerState_ = 0.0;

  void updateBassCoefficients();
  double processBassSample(double input,
                           double& x1,
                           double& x2,
                           double& y1,
                           double& y2) const;
};

}  // namespace oooo
