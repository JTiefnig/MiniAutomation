#if defined(ESP_PLATFORM)

#include "freertos_port.h"

#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace mplc {
namespace {

struct Start {
    void (*entry)(void*);
    void* arg;
};

// FreeRTOS tasks must not return: run the entry, then delete the task.
void trampoline(void* p) {
    const Start s = *static_cast<Start*>(p);
    delete static_cast<Start*>(p);
    s.entry(s.arg);
    esp_task_wdt_delete(nullptr);  // harmless if the task never subscribed
    vTaskDelete(nullptr);
}

}  // namespace

bool FreeRtosPort::startTask(const TaskSpec& spec, void (*entry)(void*), void* arg) {
    Start* s = new Start{entry, arg};  // tasks start before steady state; freed by the task
    const BaseType_t core = spec.core < 0 ? tskNO_AFFINITY : static_cast<BaseType_t>(spec.core);
    if (xTaskCreatePinnedToCore(trampoline, spec.name, spec.stackBytes, s, spec.priority, nullptr, core) != pdPASS) {
        delete s;
        return false;
    }
    return true;
}

void FreeRtosPort::sleepUntil(Millis wake) {
    const int32_t d = static_cast<int32_t>(wake - now());
    if (d > 0) vTaskDelay(pdMS_TO_TICKS(d) > 0 ? pdMS_TO_TICKS(d) : 1);
}

void FreeRtosPort::watchdogSubscribe() { esp_task_wdt_add(nullptr); }

void FreeRtosPort::watchdogFeed() { esp_task_wdt_reset(); }

}  // namespace mplc

#endif
