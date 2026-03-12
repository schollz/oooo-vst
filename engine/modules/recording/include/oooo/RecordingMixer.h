#pragma once

#include <cstdint>

#include "oooo/CommonTypes.h"
#include "oooo/Result.h"

namespace oooo {

struct StereoFrame {
    AudioSample left = 0.0;
    AudioSample right = 0.0;
};

class RecordingMixer final {
public:
    static StereoFrame mixFrame(AudioSample existingLeft,
                                AudioSample existingRight,
                                AudioSample inputLeft,
                                AudioSample inputRight,
                                ControlValue bufferKeepGain,
                                ControlValue inputWriteGain) noexcept;

    static Status applyWriteLaw(const AudioSample* existingLeft,
                                const AudioSample* existingRight,
                                const AudioSample* inputLeft,
                                const AudioSample* inputRight,
                                const ControlValue* bufferKeepGain,
                                const ControlValue* inputWriteGain,
                                AudioSample* outputLeft,
                                AudioSample* outputRight,
                                std::uint32_t numFrames) noexcept;
};

}  // namespace oooo
