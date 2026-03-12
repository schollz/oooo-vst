#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "oooo/CommonTypes.h"
#include "oooo/EventTypes.h"
#include "oooo/FixedSpscQueue.h"
#include "oooo/ScheduledCommand.h"

namespace oooo {

class Scheduler final {
public:
    using CommandExecutor = void (*)(const ScheduledCommand&, std::uint32_t sampleOffsetInBlock, void* userData);

    struct InternalEvent {
        EventRecord event {};
        std::uint64_t emissionOrder = 0;
    };

    static constexpr std::size_t kCommandQueueCapacity = 1024;
    static constexpr std::size_t kPendingCommandCapacity = 2048;
    static constexpr std::size_t kEventQueueCapacity = 2048;
    static constexpr std::size_t kEventDrainScratchCapacity = 2048;

    bool scheduleCommand(const ScheduledCommand& command) noexcept;
    bool scheduleCutCommand(VoiceId voiceId,
                            std::uint64_t targetSampleTime,
                            double targetPositionSeconds,
                            double newHeadPlaybackRate) noexcept;

    std::size_t executeScheduledCommandsForBlock(std::uint64_t blockStartSampleTime,
                                                 std::uint32_t numFrames,
                                                 CommandExecutor executor,
                                                 void* userData) noexcept;

    bool emitEvent(const EventRecord& event) noexcept;
    std::size_t popEvents(EventRecord* destination, std::size_t maxEvents) noexcept;

    std::uint64_t droppedCommandCount() const noexcept;
    std::uint64_t droppedEventCount() const noexcept;

private:
    void ingestCommandQueue() noexcept;
    void emitQueueOverflowEventIfNeeded(std::uint64_t blockStartSampleTime) noexcept;

    FixedSpscQueue<ScheduledCommand, kCommandQueueCapacity> commandQueue_ {};
    FixedSpscQueue<InternalEvent, kEventQueueCapacity> eventQueue_ {};
    std::array<ScheduledCommand, kPendingCommandCapacity> pendingCommands_ {};
    std::size_t pendingCount_ = 0;

    std::atomic<std::uint64_t> nextCommandInsertionOrder_ {0};
    std::atomic<std::uint64_t> nextEventEmissionOrder_ {0};
    std::uint64_t observedCommandDrops_ = 0;
    std::uint64_t observedEventDrops_ = 0;
};

}  // namespace oooo
