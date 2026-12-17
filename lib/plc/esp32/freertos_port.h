// TaskPort on FreeRTOS (ESP32): pinned tasks, tick sleeps and the ESP32 task watchdog.
#pragma once

#if defined(ESP_PLATFORM)

#include "../core/task_port.h"

namespace mplc {

class FreeRtosPort : public TaskPort {
public:
    bool startTask(const TaskSpec& spec, void (*entry)(void*), void* arg) override;
    void sleepUntil(Millis wake) override;
    void watchdogSubscribe() override;
    void watchdogFeed() override;
};

}  // namespace mplc

#endif
