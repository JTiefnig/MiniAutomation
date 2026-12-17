// OS binding for the runtime: how to start a task, sleep and feed a watchdog.
// The ESP32 port implements it with FreeRTOS; host tests use a manual or thread port.
#pragma once

#include <cstdint>

#include "osal.h"

namespace mplc {

struct TaskSpec {
    const char* name;
    uint8_t priority;     ///< FreeRTOS priority (higher preempts lower)
    uint32_t stackBytes;
    int8_t core;          ///< CPU core, -1 for any
};

class TaskPort {
public:
    virtual ~TaskPort() = default;

    /// Starts entry(arg) as a task. Returns false if it could not be created.
    virtual bool startTask(const TaskSpec& spec, void (*entry)(void*), void* arg) = 0;

    /// Blocks the calling task until now() reaches wake (returns at once if it already has).
    virtual void sleepUntil(Millis wake) = 0;

    /// Hardware watchdog for the calling task (ESP32 task watchdog). Optional.
    virtual void watchdogSubscribe() {}
    virtual void watchdogFeed() {}
};

}  // namespace mplc
