#include "oooo/Scheduler.h"

#include <algorithm>

namespace oooo {

namespace {

constexpr VoiceId kOverflowVoiceId {};

bool commandLessThan(const ScheduledCommand& lhs, const ScheduledCommand& rhs) noexcept {
    if (lhs.targetSampleTime != rhs.targetSampleTime) {
        return lhs.targetSampleTime < rhs.targetSampleTime;
    }
    return lhs.insertionOrder < rhs.insertionOrder;
}

bool eventLessThan(const Scheduler::InternalEvent& lhs, const Scheduler::InternalEvent& rhs) noexcept {
    if (lhs.event.absoluteSampleTime != rhs.event.absoluteSampleTime) {
        return lhs.event.absoluteSampleTime < rhs.event.absoluteSampleTime;
    }
    if (lhs.event.eventType != rhs.event.eventType) {
        return static_cast<std::uint32_t>(lhs.event.eventType) < static_cast<std::uint32_t>(rhs.event.eventType);
    }
    if (lhs.event.voiceId != rhs.event.voiceId) {
        return lhs.event.voiceId < rhs.event.voiceId;
    }
    return lhs.emissionOrder < rhs.emissionOrder;
}

}  // namespace

bool Scheduler::scheduleCommand(const ScheduledCommand& command) noexcept {
    ScheduledCommand commandWithOrder = command;
    commandWithOrder.insertionOrder = nextCommandInsertionOrder_.fetch_add(1, std::memory_order_relaxed);
    return commandQueue_.tryPush(commandWithOrder);
}

bool Scheduler::scheduleCutCommand(VoiceId voiceId,
                                   std::uint64_t targetSampleTime,
                                   double targetPositionSeconds,
                                   double newHeadPlaybackRate) noexcept {
    ScheduledCommand command {};
    command.commandType = CommandType::CutToPositionAndRate;
    command.voiceId = voiceId;
    command.targetSampleTime = targetSampleTime;
    command.cutPayload.targetPositionSeconds = targetPositionSeconds;
    command.cutPayload.newHeadPlaybackRate = newHeadPlaybackRate;
    return scheduleCommand(command);
}

std::size_t Scheduler::executeScheduledCommandsForBlock(std::uint64_t blockStartSampleTime,
                                                        std::uint32_t numFrames,
                                                        CommandExecutor executor,
                                                        void* userData) noexcept {
    ingestCommandQueue();
    emitQueueOverflowEventIfNeeded(blockStartSampleTime);

    if (pendingCount_ == 0 || executor == nullptr) {
        return 0;
    }

    std::sort(pendingCommands_.begin(), pendingCommands_.begin() + pendingCount_, commandLessThan);

    const std::uint64_t blockEndSampleTime = blockStartSampleTime + static_cast<std::uint64_t>(numFrames);
    std::size_t writeIndex = 0;
    std::size_t executedCount = 0;

    for (std::size_t i = 0; i < pendingCount_; ++i) {
        const ScheduledCommand& command = pendingCommands_[i];
        if (command.targetSampleTime >= blockEndSampleTime) {
            pendingCommands_[writeIndex++] = command;
            continue;
        }

        std::uint32_t offset = 0;
        if (command.targetSampleTime > blockStartSampleTime) {
            const std::uint64_t offset64 = command.targetSampleTime - blockStartSampleTime;
            offset = static_cast<std::uint32_t>(offset64);
        }
        executor(command, offset, userData);
        ++executedCount;
    }

    pendingCount_ = writeIndex;
    return executedCount;
}

bool Scheduler::emitEvent(const EventRecord& event) noexcept {
    InternalEvent internalEvent {};
    internalEvent.event = event;
    internalEvent.emissionOrder = nextEventEmissionOrder_.fetch_add(1, std::memory_order_relaxed);
    return eventQueue_.tryPush(internalEvent);
}

std::size_t Scheduler::popEvents(EventRecord* destination, std::size_t maxEvents) noexcept {
    if (destination == nullptr || maxEvents == 0) {
        return 0;
    }

    const std::size_t cappedMaxEvents = std::min(maxEvents, kEventDrainScratchCapacity);
    std::array<InternalEvent, kEventDrainScratchCapacity> scratch {};
    std::size_t count = 0;

    InternalEvent event {};
    while (count < cappedMaxEvents && eventQueue_.tryPop(event)) {
        scratch[count++] = event;
    }

    std::sort(scratch.begin(), scratch.begin() + count, eventLessThan);
    for (std::size_t i = 0; i < count; ++i) {
        destination[i] = scratch[i].event;
    }
    return count;
}

std::uint64_t Scheduler::droppedCommandCount() const noexcept {
    return commandQueue_.droppedNewestCount();
}

std::uint64_t Scheduler::droppedEventCount() const noexcept {
    return eventQueue_.droppedNewestCount();
}

void Scheduler::ingestCommandQueue() noexcept {
    ScheduledCommand command {};
    while (commandQueue_.tryPop(command)) {
        if (pendingCount_ < pendingCommands_.size()) {
            pendingCommands_[pendingCount_++] = command;
            continue;
        }

        // Deterministic overflow policy is drop-newest.
        EventRecord overflowEvent {};
        overflowEvent.eventType = EventType::QueueOverflow;
        overflowEvent.voiceId = command.voiceId;
        overflowEvent.absoluteSampleTime = command.targetSampleTime;
        overflowEvent.sampleOffsetInBlock = 0;
        (void)emitEvent(overflowEvent);
    }
}

void Scheduler::emitQueueOverflowEventIfNeeded(std::uint64_t blockStartSampleTime) noexcept {
    const std::uint64_t commandDrops = droppedCommandCount();
    if (commandDrops > observedCommandDrops_) {
        EventRecord overflowEvent {};
        overflowEvent.eventType = EventType::QueueOverflow;
        overflowEvent.voiceId = kOverflowVoiceId;
        overflowEvent.sampleOffsetInBlock = 0;
        overflowEvent.absoluteSampleTime = blockStartSampleTime;
        (void)emitEvent(overflowEvent);
        observedCommandDrops_ = commandDrops;
    }

    const std::uint64_t eventDrops = droppedEventCount();
    if (eventDrops > observedEventDrops_) {
        observedEventDrops_ = eventDrops;
    }
}

}  // namespace oooo
