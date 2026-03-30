#include "oooo/ParameterRanges.h"

namespace oooo {

const ParameterRange kPlaybackRateRange {-4.0, 4.0};
const ParameterRange kGainControlRange {0.0, 1.0};
const ParameterRange kPostPanPositionRange {-1.0, 1.0};
const ParameterRange kSendReverbRange {0.0, 1.0};
const ParameterRange kSendBus1Range {0.0, 1.0};
const ParameterRange kSendBus2Range {0.0, 1.0};
const ParameterRange kSendBus3Range {0.0, 1.0};
const ParameterRange kCrossfadeTimeSecondsRange {0.0, 10.0};
const ParameterRange kPostRollDurationSecondsRange {0.0, 20.0};
const ParameterRange kFilterCutoffHzRange {20.0, 18000.0};
const ParameterRange kFilterResonanceRange {0.0, 1.0};
const ParameterRange kPhaseQuantizationIntervalSecondsRange {0.0, 10.0};
const ParameterRange kTapeBiasRange {-2.0, 2.0};
const ParameterRange kTapePregainRange {0.0, 16.0};
const ParameterRange kTapeBassFrequencyHzRange {32.70319566257483, 261.6255653005986};
const ParameterRange kTapeBassBoostDbRange {0.0, 24.0};
const ParameterRange kTapeBassQRange {0.25, 4.0};
const ParameterRange kNoteAdsrSecondsRange {0.0, 20.0};
const ParameterRange kNoteAdsrSustainRange {0.0, 1.0};
const ParameterRange kNoteStartPercentRange {0.0, 100.0};
const ParameterRange kNoteResetEverySecondsRange {0.0, 60.0};
const ParameterRange kNoteResetToPercentRange {0.0, 100.0};

double clampToRange(double value, const ParameterRange& range) {
    if (value < range.minimum) {
        return range.minimum;
    }
    if (value > range.maximum) {
        return range.maximum;
    }
    return value;
}

double clampPlaybackRate(double playbackRate) {
    return clampToRange(playbackRate, kPlaybackRateRange);
}

double clampGainControl(double gainControl) {
    return clampToRange(gainControl, kGainControlRange);
}

double clampPostPanPosition(double postPanPosition) {
    return clampToRange(postPanPosition, kPostPanPositionRange);
}

double clampSendReverb(double sendReverb) {
    return clampToRange(sendReverb, kSendReverbRange);
}

double clampSendBus1(double sendBus1) {
    return clampToRange(sendBus1, kSendBus1Range);
}

double clampSendBus2(double sendBus2) {
    return clampToRange(sendBus2, kSendBus2Range);
}

double clampSendBus3(double sendBus3) {
    return clampToRange(sendBus3, kSendBus3Range);
}

double clampCrossfadeTimeSeconds(double crossfadeTimeSeconds) {
    return clampToRange(crossfadeTimeSeconds, kCrossfadeTimeSecondsRange);
}

double clampPostRollDurationSeconds(double postRollDurationSeconds) {
    return clampToRange(postRollDurationSeconds, kPostRollDurationSecondsRange);
}

double clampFilterCutoffHz(double filterCutoffHz) {
    return clampToRange(filterCutoffHz, kFilterCutoffHzRange);
}

double clampFilterResonance(double filterResonance) {
    return clampToRange(filterResonance, kFilterResonanceRange);
}

double clampPhaseQuantizationIntervalSeconds(double phaseQuantizationIntervalSeconds) {
    return clampToRange(phaseQuantizationIntervalSeconds, kPhaseQuantizationIntervalSecondsRange);
}

double clampTapeBias(double tapeBias) {
    return clampToRange(tapeBias, kTapeBiasRange);
}

double clampTapePregain(double tapePregain) {
    return clampToRange(tapePregain, kTapePregainRange);
}

double clampTapeBassFrequencyHz(double frequencyHz) {
    return clampToRange(frequencyHz, kTapeBassFrequencyHzRange);
}

double clampTapeBassBoostDb(double boostDb) {
    return clampToRange(boostDb, kTapeBassBoostDbRange);
}

double clampTapeBassQ(double q) {
    return clampToRange(q, kTapeBassQRange);
}

double clampNoteAdsrSeconds(double seconds) {
    return clampToRange(seconds, kNoteAdsrSecondsRange);
}

double clampNoteAdsrSustain(double sustainLevel) {
    return clampToRange(sustainLevel, kNoteAdsrSustainRange);
}

double clampNoteStartPercent(double percent) {
    return clampToRange(percent, kNoteStartPercentRange);
}

double clampNoteResetEverySeconds(double seconds) {
    return clampToRange(seconds, kNoteResetEverySecondsRange);
}

double clampNoteResetToPercent(double percent) {
    return clampToRange(percent, kNoteResetToPercentRange);
}

}  // namespace oooo
