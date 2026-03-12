#include "oooo/LoopEditing.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace oooo {

LoopEditing::LoopEditing(std::uint32_t maxVoices, Scheduler* scheduler)
    : maxVoices_(maxVoices),
      scheduler_(scheduler),
      voices_(maxVoices) {}

std::uint32_t LoopEditing::maxVoices() const noexcept {
    return maxVoices_;
}

Status LoopEditing::setScheduler(Scheduler* scheduler) noexcept {
    if (scheduler == nullptr) {
        return Status {StatusCode::NullPointer};
    }
    scheduler_ = scheduler;
    return Status::okStatus();
}

Status LoopEditing::setVoiceStorage(VoiceId voiceId,
                                    AudioSample* bufferLeft,
                                    AudioSample* bufferRight,
                                    std::uint32_t bufferFrames) noexcept {
    if (!isValidVoice(voiceId)) {
        return Status {StatusCode::InvalidVoiceId};
    }
    if (bufferLeft == nullptr || bufferRight == nullptr) {
        return Status {StatusCode::NullPointer};
    }
    if (bufferFrames == 0) {
        return Status {StatusCode::InvalidArgument};
    }

    VoiceState& state = voices_[voiceId.value];
    state.bufferLeft = bufferLeft;
    state.bufferRight = bufferRight;
    state.bufferFrames = bufferFrames;
    state.loopStartFrame = 0;
    state.loopEndFrame = bufferFrames;
    state.recordedStartFrame = 0;
    state.recordedEndFrame = bufferFrames;
    state.configured = true;
    return Status::okStatus();
}

Status LoopEditing::setLoopRegion(VoiceId voiceId, std::uint32_t loopStartFrame, std::uint32_t loopEndFrame) noexcept {
    const Status configured = validateConfiguredVoice(voiceId);
    if (!configured.ok()) {
        return configured;
    }

    VoiceState& state = voices_[voiceId.value];
    if (loopEndFrame <= loopStartFrame || loopEndFrame > state.bufferFrames) {
        return Status {StatusCode::InvalidArgument};
    }

    state.loopStartFrame = loopStartFrame;
    state.loopEndFrame = loopEndFrame;
    return Status::okStatus();
}

Status LoopEditing::setLoopBoundaries(VoiceId voiceId, std::uint32_t loopStartFrame, std::uint32_t loopEndFrame) noexcept {
    const Status configured = validateConfiguredVoice(voiceId);
    if (!configured.ok()) {
        return configured;
    }

    VoiceState& state = voices_[voiceId.value];
    if (loopEndFrame <= loopStartFrame || loopEndFrame > state.bufferFrames) {
        return Status {StatusCode::InvalidArgument};
    }

    if (loopStartFrame < state.loopStartFrame) {
        const std::uint32_t fillStart = loopStartFrame;
        const std::uint32_t fillEnd = std::min(state.loopStartFrame, state.recordedStartFrame);
        for (std::uint32_t frame = fillStart; frame < fillEnd; ++frame) {
            state.bufferLeft[frame] = 0.0;
            state.bufferRight[frame] = 0.0;
        }
    }

    if (loopEndFrame > state.loopEndFrame) {
        const std::uint32_t fillStart = std::max(state.loopEndFrame, state.recordedEndFrame);
        for (std::uint32_t frame = fillStart; frame < loopEndFrame; ++frame) {
            state.bufferLeft[frame] = 0.0;
            state.bufferRight[frame] = 0.0;
        }
    }

    state.loopStartFrame = loopStartFrame;
    state.loopEndFrame = loopEndFrame;
    state.recordedStartFrame = std::min(state.recordedStartFrame, state.loopStartFrame);
    state.recordedEndFrame = std::max(state.recordedEndFrame, state.loopEndFrame);
    return Status::okStatus();
}

Result<LoopEditing::LoopBoundaries> LoopEditing::getLoopBoundaries(VoiceId voiceId) const noexcept {
    if (!isValidVoice(voiceId) || !voices_[voiceId.value].configured) {
        return Result<LoopBoundaries>::failure(StatusCode::InvalidVoiceId);
    }
    return Result<LoopBoundaries>::success(
        LoopBoundaries {voices_[voiceId.value].loopStartFrame, voices_[voiceId.value].loopEndFrame});
}

Result<std::uint32_t> LoopEditing::getLoopStartFrame(VoiceId voiceId) const noexcept {
    if (!isValidVoice(voiceId) || !voices_[voiceId.value].configured) {
        return Result<std::uint32_t>::failure(StatusCode::InvalidVoiceId);
    }
    return Result<std::uint32_t>::success(voices_[voiceId.value].loopStartFrame);
}

Result<std::uint32_t> LoopEditing::getLoopEndFrame(VoiceId voiceId) const noexcept {
    if (!isValidVoice(voiceId) || !voices_[voiceId.value].configured) {
        return Result<std::uint32_t>::failure(StatusCode::InvalidVoiceId);
    }
    return Result<std::uint32_t>::success(voices_[voiceId.value].loopEndFrame);
}

Status LoopEditing::setRecordedBounds(VoiceId voiceId,
                                      std::uint32_t recordedStartFrame,
                                      std::uint32_t recordedEndFrame) noexcept {
    const Status configured = validateConfiguredVoice(voiceId);
    if (!configured.ok()) {
        return configured;
    }

    VoiceState& state = voices_[voiceId.value];
    if (recordedEndFrame < recordedStartFrame || recordedEndFrame > state.bufferFrames) {
        return Status {StatusCode::InvalidArgument};
    }

    state.recordedStartFrame = recordedStartFrame;
    state.recordedEndFrame = recordedEndFrame;
    return Status::okStatus();
}

Result<std::uint32_t> LoopEditing::getRecordedStartFrame(VoiceId voiceId) const noexcept {
    if (!isValidVoice(voiceId) || !voices_[voiceId.value].configured) {
        return Result<std::uint32_t>::failure(StatusCode::InvalidVoiceId);
    }
    return Result<std::uint32_t>::success(voices_[voiceId.value].recordedStartFrame);
}

Result<std::uint32_t> LoopEditing::getRecordedEndFrame(VoiceId voiceId) const noexcept {
    if (!isValidVoice(voiceId) || !voices_[voiceId.value].configured) {
        return Result<std::uint32_t>::failure(StatusCode::InvalidVoiceId);
    }
    return Result<std::uint32_t>::success(voices_[voiceId.value].recordedEndFrame);
}

Result<LoopEditing::ExportSnapshot> LoopEditing::captureExportSnapshot(VoiceId voiceId) const noexcept {
    if (!isValidVoice(voiceId) || !voices_[voiceId.value].configured) {
        return Result<ExportSnapshot>::failure(StatusCode::InvalidVoiceId);
    }

    const VoiceState& state = voices_[voiceId.value];
    if (state.recordedEndFrame < state.recordedStartFrame || state.recordedEndFrame > state.bufferFrames
        || state.loopEndFrame <= state.loopStartFrame || state.loopEndFrame > state.bufferFrames) {
        return Result<ExportSnapshot>::failure(StatusCode::InvalidState);
    }

    ExportSnapshot snapshot {};
    // Export the full loop allocation so external dumps preserve absolute
    // frame indexing (loop start/end and pre/post regions).
    snapshot.exportStartFrame = 0;
    snapshot.exportEndFrame = state.bufferFrames;
    snapshot.loopStartFrame = state.loopStartFrame;
    snapshot.loopEndFrame = state.loopEndFrame;
    snapshot.recordedStartFrame = state.recordedStartFrame;
    snapshot.recordedEndFrame = state.recordedEndFrame;

    const std::size_t exportFrames = static_cast<std::size_t>(snapshot.exportEndFrame - snapshot.exportStartFrame);
    snapshot.audioLeft.resize(exportFrames);
    snapshot.audioRight.resize(exportFrames);

    for (std::size_t i = 0; i < exportFrames; ++i) {
        const std::size_t sourceIndex = static_cast<std::size_t>(snapshot.exportStartFrame) + i;
        snapshot.audioLeft[i] = state.bufferLeft[sourceIndex];
        snapshot.audioRight[i] = state.bufferRight[sourceIndex];
    }

    return Result<ExportSnapshot>::success(snapshot);
}

Status LoopEditing::scheduleExtendLoop(VoiceId voiceId,
                                       std::uint64_t targetSampleTime,
                                       std::uint32_t additionalFrames,
                                       InsufficientSourcePolicy insufficientSourcePolicy) noexcept {
    if (additionalFrames == 0) {
        return Status {StatusCode::InvalidArgument};
    }
    const Status configured = validateConfiguredVoice(voiceId);
    if (!configured.ok()) {
        return configured;
    }

    PendingRequest request {};
    request.operationType = OperationType::ExtendLoop;
    request.sourceVoice = voiceId;
    request.destinationVoice = voiceId;
    request.targetSampleTime = targetSampleTime;
    request.additionalFrames = additionalFrames;
    request.insufficientSourcePolicy = insufficientSourcePolicy;
    request.insertionOrder = nextInsertionOrder_.fetch_add(1, std::memory_order_relaxed);

    const Status enqueueStatus = enqueueRequest(request);
    if (!enqueueStatus.ok()) {
        return enqueueStatus;
    }

    const Status scheduleStatus = scheduleCommandForRequest(request);
    if (!scheduleStatus.ok()) {
        --pendingRequestCount_;
        return scheduleStatus;
    }

    return Status::okStatus();
}

Status LoopEditing::scheduleCopyLoop(VoiceId sourceVoiceId,
                                     VoiceId destinationVoiceId,
                                     std::uint64_t targetSampleTime) noexcept {
    if (sourceVoiceId == destinationVoiceId) {
        return Status {StatusCode::InvalidArgument};
    }

    const Status sourceConfigured = validateConfiguredVoice(sourceVoiceId);
    if (!sourceConfigured.ok()) {
        return sourceConfigured;
    }
    const Status destinationConfigured = validateConfiguredVoice(destinationVoiceId);
    if (!destinationConfigured.ok()) {
        return destinationConfigured;
    }

    PendingRequest request {};
    request.operationType = OperationType::CopyLoop;
    request.sourceVoice = sourceVoiceId;
    request.destinationVoice = destinationVoiceId;
    request.targetSampleTime = targetSampleTime;
    request.insertionOrder = nextInsertionOrder_.fetch_add(1, std::memory_order_relaxed);
    request.copySnapshotFrames = voices_[sourceVoiceId.value].bufferFrames;
    request.copySnapshotLeft.resize(request.copySnapshotFrames);
    request.copySnapshotRight.resize(request.copySnapshotFrames);

    const Status enqueueStatus = enqueueRequest(request);
    if (!enqueueStatus.ok()) {
        return enqueueStatus;
    }

    const Status scheduleStatus = scheduleCommandForRequest(request);
    if (!scheduleStatus.ok()) {
        --pendingRequestCount_;
        return scheduleStatus;
    }

    return Status::okStatus();
}

Status LoopEditing::executeScheduledCommand(const ScheduledCommand& command, std::uint32_t sampleOffsetInBlock) noexcept {
    (void)sampleOffsetInBlock;

    if (command.commandType != CommandType::ExtendLoop && command.commandType != CommandType::CopyLoop) {
        return Status {StatusCode::InvalidArgument};
    }

    PendingRequest* request = findRequestForScheduledCommand(command);
    if (request == nullptr) {
        return Status {StatusCode::InvalidState};
    }

    PendingJob job {};
    job.operationType = request->operationType;
    job.sourceVoice = request->sourceVoice;
    job.destinationVoice = request->destinationVoice;
    job.additionalFrames = request->additionalFrames;
    job.insufficientSourcePolicy = request->insufficientSourcePolicy;

    const VoiceState& source = voices_[request->sourceVoice.value];
    job.snapshotSourceBufferFrames = source.bufferFrames;
    job.snapshotLoopStartFrame = source.loopStartFrame;
    job.snapshotLoopEndFrame = source.loopEndFrame;
    job.snapshotRecordedStartFrame = source.recordedStartFrame;
    job.snapshotRecordedEndFrame = source.recordedEndFrame;
    if (request->operationType == OperationType::CopyLoop) {
        if (request->copySnapshotFrames != source.bufferFrames
            || request->copySnapshotLeft.size() != source.bufferFrames
            || request->copySnapshotRight.size() != source.bufferFrames) {
            return Status {StatusCode::InvalidState};
        }

        std::memcpy(request->copySnapshotLeft.data(),
                    source.bufferLeft,
                    static_cast<std::size_t>(source.bufferFrames) * sizeof(AudioSample));
        std::memcpy(request->copySnapshotRight.data(),
                    source.bufferRight,
                    static_cast<std::size_t>(source.bufferFrames) * sizeof(AudioSample));

        job.copySnapshotFrames = request->copySnapshotFrames;
        job.copySnapshotLeft = std::move(request->copySnapshotLeft);
        job.copySnapshotRight = std::move(request->copySnapshotRight);
    }

    const Status enqueueJobStatus = enqueueJob(std::move(job));
    if (!enqueueJobStatus.ok()) {
        return enqueueJobStatus;
    }

    request->consumed = true;
    return Status::okStatus();
}

Result<LoopEditing::CompletedOperation> LoopEditing::processNextPendingJob() noexcept {
    if (pendingJobCount_ == 0) {
        return Result<CompletedOperation>::failure(StatusCode::InvalidState);
    }

    PendingJob job = std::move(pendingJobs_[0]);
    for (std::size_t i = 1; i < pendingJobCount_; ++i) {
        pendingJobs_[i - 1] = std::move(pendingJobs_[i]);
    }
    --pendingJobCount_;
    pendingJobs_[pendingJobCount_] = PendingJob {};

    CompletedOperation completed {};
    if (job.operationType == OperationType::ExtendLoop) {
        completed = processExtendJob(job);
    } else {
        completed = processCopyJob(job);
    }

    return Result<CompletedOperation>::success(completed);
}

std::size_t LoopEditing::pendingJobCount() const noexcept {
    return pendingJobCount_;
}

bool LoopEditing::isValidVoice(VoiceId voiceId) const noexcept {
    return voiceId.isValid() && voiceId.value < maxVoices_;
}

Status LoopEditing::validateConfiguredVoice(VoiceId voiceId) const noexcept {
    if (!isValidVoice(voiceId)) {
        return Status {StatusCode::InvalidVoiceId};
    }
    if (!voices_[voiceId.value].configured) {
        return Status {StatusCode::InvalidState};
    }
    return Status::okStatus();
}

Status LoopEditing::enqueueRequest(const PendingRequest& request) noexcept {
    compactConsumedRequests();
    if (pendingRequestCount_ >= pendingRequests_.size()) {
        return Status {StatusCode::CapacityExceeded};
    }
    pendingRequests_[pendingRequestCount_++] = request;
    return Status::okStatus();
}

Status LoopEditing::enqueueJob(PendingJob&& job) noexcept {
    if (pendingJobCount_ >= pendingJobs_.size()) {
        return Status {StatusCode::CapacityExceeded};
    }
    pendingJobs_[pendingJobCount_++] = std::move(job);
    return Status::okStatus();
}

Status LoopEditing::scheduleCommandForRequest(const PendingRequest& request) noexcept {
    if (scheduler_ == nullptr) {
        return Status {StatusCode::InvalidState};
    }

    ScheduledCommand command {};
    command.commandType = (request.operationType == OperationType::ExtendLoop) ? CommandType::ExtendLoop : CommandType::CopyLoop;
    command.voiceId = request.sourceVoice;
    command.targetSampleTime = request.targetSampleTime;

    if (!scheduler_->scheduleCommand(command)) {
        return Status {StatusCode::QueueOverflow};
    }

    return Status::okStatus();
}

LoopEditing::PendingRequest* LoopEditing::findRequestForScheduledCommand(const ScheduledCommand& command) noexcept {
    OperationType operationType = OperationType::ExtendLoop;
    if (command.commandType == CommandType::ExtendLoop) {
        operationType = OperationType::ExtendLoop;
    } else if (command.commandType == CommandType::CopyLoop) {
        operationType = OperationType::CopyLoop;
    }

    PendingRequest* best = nullptr;
    for (std::size_t i = 0; i < pendingRequestCount_; ++i) {
        PendingRequest& request = pendingRequests_[i];
        if (request.consumed || request.armed) {
            continue;
        }
        if (request.operationType != operationType || request.sourceVoice != command.voiceId
            || request.targetSampleTime != command.targetSampleTime) {
            continue;
        }
        if (best == nullptr || request.insertionOrder < best->insertionOrder) {
            best = &request;
        }
    }

    if (best != nullptr) {
        best->armed = true;
    }
    return best;
}

void LoopEditing::compactConsumedRequests() noexcept {
    std::size_t writeIndex = 0;
    for (std::size_t i = 0; i < pendingRequestCount_; ++i) {
        const PendingRequest& request = pendingRequests_[i];
        if (request.consumed) {
            continue;
        }
        pendingRequests_[writeIndex++] = request;
    }
    pendingRequestCount_ = writeIndex;
}

LoopEditing::CompletedOperation LoopEditing::processExtendJob(const PendingJob& job) noexcept {
    CompletedOperation completed {};
    completed.operationType = OperationType::ExtendLoop;
    completed.sourceVoice = job.sourceVoice;
    completed.destinationVoice = job.destinationVoice;

    const Status sourceStatus = validateConfiguredVoice(job.sourceVoice);
    if (!sourceStatus.ok()) {
        completed.status = sourceStatus;
        return completed;
    }

    VoiceState& state = voices_[job.sourceVoice.value];
    if (job.snapshotLoopEndFrame < job.snapshotLoopStartFrame || job.snapshotLoopEndFrame > state.bufferFrames) {
        completed.status = Status {StatusCode::InvalidState};
        return completed;
    }

    const std::uint64_t newLoopEnd64 = static_cast<std::uint64_t>(job.snapshotLoopEndFrame)
                                       + static_cast<std::uint64_t>(job.additionalFrames);
    if (newLoopEnd64 > state.bufferFrames) {
        completed.status = Status {StatusCode::CapacityExceeded};
        return completed;
    }

    const std::uint32_t newLoopEnd = static_cast<std::uint32_t>(newLoopEnd64);
    const std::uint32_t availableSourceFrames = (job.snapshotRecordedEndFrame > job.snapshotLoopEndFrame)
                                                    ? (job.snapshotRecordedEndFrame - job.snapshotLoopEndFrame)
                                                    : 0;

    if (availableSourceFrames < job.additionalFrames) {
        if (job.insufficientSourcePolicy == InsufficientSourcePolicy::Fail) {
            completed.status = Status {StatusCode::InvalidState};
            return completed;
        }

        const std::uint32_t fillBegin = job.snapshotLoopEndFrame + availableSourceFrames;
        for (std::uint32_t frame = fillBegin; frame < newLoopEnd; ++frame) {
            state.bufferLeft[frame] = 0.0;
            state.bufferRight[frame] = 0.0;
        }
    }

    state.loopStartFrame = job.snapshotLoopStartFrame;
    state.loopEndFrame = newLoopEnd;
    state.recordedStartFrame = std::min(state.recordedStartFrame, state.loopStartFrame);
    state.recordedEndFrame = std::max(state.recordedEndFrame, newLoopEnd);

    completed.status = Status::okStatus();
    return completed;
}

LoopEditing::CompletedOperation LoopEditing::processCopyJob(const PendingJob& job) noexcept {
    CompletedOperation completed {};
    completed.operationType = OperationType::CopyLoop;
    completed.sourceVoice = job.sourceVoice;
    completed.destinationVoice = job.destinationVoice;

    const Status destinationStatus = validateConfiguredVoice(job.destinationVoice);
    if (!destinationStatus.ok()) {
        completed.status = destinationStatus;
        return completed;
    }

    VoiceState& destination = voices_[job.destinationVoice.value];

    if (destination.bufferFrames < job.copySnapshotFrames) {
        completed.status = Status {StatusCode::CapacityExceeded};
        return completed;
    }
    if (job.copySnapshotLeft.size() != job.copySnapshotFrames || job.copySnapshotRight.size() != job.copySnapshotFrames) {
        completed.status = Status {StatusCode::InvalidState};
        return completed;
    }
    if (job.copySnapshotFrames < job.snapshotLoopEndFrame || job.copySnapshotFrames < job.snapshotRecordedEndFrame) {
        completed.status = Status {StatusCode::CapacityExceeded};
        return completed;
    }

    std::memcpy(destination.bufferLeft,
                job.copySnapshotLeft.data(),
                static_cast<std::size_t>(job.copySnapshotFrames) * sizeof(AudioSample));
    std::memcpy(destination.bufferRight,
                job.copySnapshotRight.data(),
                static_cast<std::size_t>(job.copySnapshotFrames) * sizeof(AudioSample));

    destination.loopStartFrame = job.snapshotLoopStartFrame;
    destination.loopEndFrame = job.snapshotLoopEndFrame;
    destination.recordedStartFrame = job.snapshotRecordedStartFrame;
    destination.recordedEndFrame = job.snapshotRecordedEndFrame;

    completed.status = Status::okStatus();
    return completed;
}

}  // namespace oooo
