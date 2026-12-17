#include "osal.h"

#include <atomic>

#if defined(ESP_PLATFORM)
#include <esp_timer.h>
#else
#include <chrono>
#endif

namespace mplc {
namespace {

class SystemClock final : public Clock {
public:
    Millis nowMs() const override {
#if defined(ESP_PLATFORM)
        return static_cast<Millis>(esp_timer_get_time() / 1000);
#else
        using namespace std::chrono;
        return static_cast<Millis>(
            duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
#endif
    }
};

SystemClock systemClock;
std::atomic<Clock*> currentClock{&systemClock};
thread_local uint8_t taskId = 0;  // ESP-IDF backs thread_local with per-task FreeRTOS TLS

}  // namespace

namespace osal {
uint8_t currentTaskId() { return taskId; }
void setCurrentTaskId(uint8_t id) { taskId = id; }
}  // namespace osal

Millis now() { return currentClock.load(std::memory_order_acquire)->nowMs(); }

void setClock(Clock* clock) {
    currentClock.store(clock ? clock : &systemClock, std::memory_order_release);
}

}  // namespace mplc
