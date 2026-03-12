#include "oooo/RecordingMixer.h"

#include "oooo/ParameterRanges.h"

namespace oooo {

StereoFrame RecordingMixer::mixFrame(AudioSample existingLeft,
                                     AudioSample existingRight,
                                     AudioSample inputLeft,
                                     AudioSample inputRight,
                                     ControlValue bufferKeepGain,
                                     ControlValue inputWriteGain) noexcept {
    const ControlValue clampedKeep = clampGainControl(bufferKeepGain);
    const ControlValue clampedInput = clampGainControl(inputWriteGain);

    StereoFrame mixed {};
    mixed.left = (existingLeft * clampedKeep) + (inputLeft * clampedInput);
    mixed.right = (existingRight * clampedKeep) + (inputRight * clampedInput);
    return mixed;
}

Status RecordingMixer::applyWriteLaw(const AudioSample* existingLeft,
                                     const AudioSample* existingRight,
                                     const AudioSample* inputLeft,
                                     const AudioSample* inputRight,
                                     const ControlValue* bufferKeepGain,
                                     const ControlValue* inputWriteGain,
                                     AudioSample* outputLeft,
                                     AudioSample* outputRight,
                                     std::uint32_t numFrames) noexcept {
    if (existingLeft == nullptr || existingRight == nullptr || inputLeft == nullptr || inputRight == nullptr
        || bufferKeepGain == nullptr || inputWriteGain == nullptr || outputLeft == nullptr || outputRight == nullptr) {
        return Status {StatusCode::NullPointer};
    }

    for (std::uint32_t index = 0; index < numFrames; ++index) {
        const StereoFrame mixed = mixFrame(existingLeft[index],
                                           existingRight[index],
                                           inputLeft[index],
                                           inputRight[index],
                                           bufferKeepGain[index],
                                           inputWriteGain[index]);
        outputLeft[index] = mixed.left;
        outputRight[index] = mixed.right;
    }

    return Status::okStatus();
}

}  // namespace oooo
