#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "oooo/CommonTypes.h"
#include "oooo/Result.h"
#include "oooo/ScheduledCommand.h"
#include "oooo/Scheduler.h"

namespace oooo {

class LoopEditing final {
public:
    struct LoopBoundaries {
        std::uint32_t startFrame = 0;
        std::uint32_t endFrame = 0;
    };

    enum class InsufficientSourcePolicy : std::uint8_t {
        Fail = 0,
        FillWithSilence = 1
    };

    enum class OperationType : std::uint8_t {
        ExtendLoop = 0,
        CopyLoop = 1
    };

    struct CompletedOperation {
        OperationType operationType = OperationType::ExtendLoop;
        VoiceId sourceVoice {};
        VoiceId destinationVoice {};
        Status status {};
    };

    struct ExportSnapshot {
        std::vector<AudioSample> audioLeft {};
        std::vector<AudioSample> audioRight {};
        std::uint32_t exportStartFrame = 0;
        std::uint32_t exportEndFrame = 0;
        std::uint32_t loopStartFrame = 0;
        std::uint32_t loopEndFrame = 0;
        std::uint32_t recordedStartFrame = 0;
        std::uint32_t recordedEndFrame = 0;
    };

    static constexpr std::size_t kPendingRequestCapacity = 1024;
    static constexpr std::size_t kPendingJobCapacity = 1024;

    explicit LoopEditing(std::uint32_t maxVoices, Scheduler* scheduler = nullptr);

    [[nodiscard]] std::uint32_t maxVoices() const noexcept;

    Status setScheduler(Scheduler* scheduler) noexcept;

    Status setVoiceStorage(VoiceId voiceId,
                           AudioSample* bufferLeft,
                           AudioSample* bufferRight,
                           std::uint32_t bufferFrames) noexcept;

    Status setLoopRegion(VoiceId voiceId, std::uint32_t loopStartFrame, std::uint32_t loopEndFrame) noexcept;
    Status setLoopBoundaries(VoiceId voiceId, std::uint32_t loopStartFrame, std::uint32_t loopEndFrame) noexcept;
    Result<LoopBoundaries> getLoopBoundaries(VoiceId voiceId) const noexcept;
    Result<std::uint32_t> getLoopStartFrame(VoiceId voiceId) const noexcept;
    Result<std::uint32_t> getLoopEndFrame(VoiceId voiceId) const noexcept;

    Status setRecordedBounds(VoiceId voiceId, std::uint32_t recordedStartFrame, std::uint32_t recordedEndFrame) noexcept;
    Result<std::uint32_t> getRecordedStartFrame(VoiceId voiceId) const noexcept;
    Result<std::uint32_t> getRecordedEndFrame(VoiceId voiceId) const noexcept;
    Result<ExportSnapshot> captureExportSnapshot(VoiceId voiceId) const noexcept;

    Status scheduleExtendLoop(VoiceId voiceId,
                              std::uint64_t targetSampleTime,
                              std::uint32_t additionalFrames,
                              InsufficientSourcePolicy insufficientSourcePolicy) noexcept;

    Status scheduleCopyLoop(VoiceId sourceVoiceId,
                            VoiceId destinationVoiceId,
                            std::uint64_t targetSampleTime) noexcept;

    // Audio-thread entrypoint for scheduler command execution.
    Status executeScheduledCommand(const ScheduledCommand& command, std::uint32_t sampleOffsetInBlock) noexcept;

    // Non-audio-thread job worker entrypoint.
    Result<CompletedOperation> processNextPendingJob() noexcept;

    [[nodiscard]] std::size_t pendingJobCount() const noexcept;

private:
    struct VoiceState {
        AudioSample* bufferLeft = nullptr;
        AudioSample* bufferRight = nullptr;
        std::uint32_t bufferFrames = 0;
        std::uint32_t loopStartFrame = 0;
        std::uint32_t loopEndFrame = 0;
        std::uint32_t recordedStartFrame = 0;
        std::uint32_t recordedEndFrame = 0;
        bool configured = false;
    };

    struct PendingRequest {
        OperationType operationType = OperationType::ExtendLoop;
        VoiceId sourceVoice {};
        VoiceId destinationVoice {};
        std::uint64_t targetSampleTime = 0;
        std::uint64_t insertionOrder = 0;
        std::uint32_t additionalFrames = 0;
        InsufficientSourcePolicy insufficientSourcePolicy = InsufficientSourcePolicy::Fail;
        std::vector<AudioSample> copySnapshotLeft {};
        std::vector<AudioSample> copySnapshotRight {};
        std::uint32_t copySnapshotFrames = 0;
        bool armed = false;
        bool consumed = false;
    };

    struct PendingJob {
        OperationType operationType = OperationType::ExtendLoop;
        VoiceId sourceVoice {};
        VoiceId destinationVoice {};
        std::uint32_t additionalFrames = 0;
        InsufficientSourcePolicy insufficientSourcePolicy = InsufficientSourcePolicy::Fail;

        // Snapshot values captured at scheduler commit sample.
        std::uint32_t snapshotSourceBufferFrames = 0;
        std::uint32_t snapshotLoopStartFrame = 0;
        std::uint32_t snapshotLoopEndFrame = 0;
        std::uint32_t snapshotRecordedStartFrame = 0;
        std::uint32_t snapshotRecordedEndFrame = 0;
        std::vector<AudioSample> copySnapshotLeft {};
        std::vector<AudioSample> copySnapshotRight {};
        std::uint32_t copySnapshotFrames = 0;
    };

    [[nodiscard]] bool isValidVoice(VoiceId voiceId) const noexcept;
    [[nodiscard]] Status validateConfiguredVoice(VoiceId voiceId) const noexcept;
    [[nodiscard]] Status enqueueRequest(const PendingRequest& request) noexcept;
    [[nodiscard]] Status enqueueJob(PendingJob&& job) noexcept;
    [[nodiscard]] Status scheduleCommandForRequest(const PendingRequest& request) noexcept;
    PendingRequest* findRequestForScheduledCommand(const ScheduledCommand& command) noexcept;
    void compactConsumedRequests() noexcept;

    [[nodiscard]] CompletedOperation processExtendJob(const PendingJob& job) noexcept;
    [[nodiscard]] CompletedOperation processCopyJob(const PendingJob& job) noexcept;

    std::uint32_t maxVoices_ = 0;
    Scheduler* scheduler_ = nullptr;
    std::array<PendingRequest, kPendingRequestCapacity> pendingRequests_ {};
    std::size_t pendingRequestCount_ = 0;
    std::array<PendingJob, kPendingJobCapacity> pendingJobs_ {};
    std::size_t pendingJobCount_ = 0;
    std::vector<VoiceState> voices_ {};
    std::atomic<std::uint64_t> nextInsertionOrder_ {0};
};

}  // namespace oooo
