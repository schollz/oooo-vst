#pragma once

namespace oooo {

struct ParameterRange {
    double minimum;
    double maximum;
};

extern const ParameterRange kPlaybackRateRange;
extern const ParameterRange kGainControlRange;
extern const ParameterRange kPostPanPositionRange;
extern const ParameterRange kSendReverbRange;
extern const ParameterRange kSendBus1Range;
extern const ParameterRange kSendBus2Range;
extern const ParameterRange kSendBus3Range;
extern const ParameterRange kCrossfadeTimeSecondsRange;
extern const ParameterRange kPostRollDurationSecondsRange;
extern const ParameterRange kFilterCutoffHzRange;
extern const ParameterRange kFilterResonanceRange;
extern const ParameterRange kPhaseQuantizationIntervalSecondsRange;
extern const ParameterRange kTapeBiasRange;
extern const ParameterRange kTapePregainRange;
extern const ParameterRange kTapeBassFrequencyHzRange;
extern const ParameterRange kTapeBassBoostDbRange;
extern const ParameterRange kTapeBassQRange;
extern const ParameterRange kNoteAdsrSecondsRange;
extern const ParameterRange kNoteAdsrSustainRange;
extern const ParameterRange kNoteStartPercentRange;
extern const ParameterRange kNoteResetEverySecondsRange;
extern const ParameterRange kNoteResetToPercentRange;

double clampToRange(double value, const ParameterRange& range);
double clampPlaybackRate(double playbackRate);
double clampGainControl(double gainControl);
double clampPostPanPosition(double postPanPosition);
double clampSendReverb(double sendReverb);
double clampSendBus1(double sendBus1);
double clampSendBus2(double sendBus2);
double clampSendBus3(double sendBus3);
double clampCrossfadeTimeSeconds(double crossfadeTimeSeconds);
double clampPostRollDurationSeconds(double postRollDurationSeconds);
double clampFilterCutoffHz(double filterCutoffHz);
double clampFilterResonance(double filterResonance);
double clampPhaseQuantizationIntervalSeconds(double phaseQuantizationIntervalSeconds);
double clampTapeBias(double tapeBias);
double clampTapePregain(double tapePregain);
double clampTapeBassFrequencyHz(double frequencyHz);
double clampTapeBassBoostDb(double boostDb);
double clampTapeBassQ(double q);
double clampNoteAdsrSeconds(double seconds);
double clampNoteAdsrSustain(double sustainLevel);
double clampNoteStartPercent(double percent);
double clampNoteResetEverySeconds(double seconds);
double clampNoteResetToPercent(double percent);

}  // namespace oooo
