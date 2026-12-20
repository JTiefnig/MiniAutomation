// Tiny OS abstraction for the portable core: locks and a millisecond clock.
// On ESP32 it maps to FreeRTOS primitives; on the host to the C++ standard library.
// Nothing else in lib/plc/core may include an OS or framework header.
#pragma once

#include <cstdint>

#if defined(ESP_PLATFORM)
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#else
#include <atomic>
#include <mutex>
#endif

namespace mplc {

using Millis = uint32_t;

/// Time source. The device uses the system timer; host tests install a fake.
class Clock {
public:
    virtual ~Clock() = default;
    virtual Millis nowMs() const = 0;
};

/// Milliseconds from the current clock (wraps after ~49 days; compare with subtraction).
Millis now();

/// Replace the clock, for tests. nullptr restores the system clock.
void setClock(Clock* clock);

/// Local time of day. Invalid until the device got it from a time server.
struct TimeOfDay {
    bool valid = false;
    int weekday = 0;  ///< 0 = Sunday
    int hour = 0;
    int minute = 0;
    int minuteOfDay() const { return hour * 60 + minute; }
};
TimeOfDay timeOfDay();

/// Replace the time-of-day source, for tests. nullptr restores the system's.
void setTimeOfDaySource(TimeOfDay (*source)());

namespace osal {

/// Id of the control task running on this thread, 0 outside control tasks.
/// Entities use it to decide whether a read or write comes from their owning task.
uint8_t currentTaskId();
void setCurrentTaskId(uint8_t id);

/// Busy-wait lock for very short sections over values up to 8 bytes.
/// On ESP32 this is a portMUX critical section: never block or call into the OS while held.
class SpinLock {
public:
    SpinLock() = default;
    SpinLock(const SpinLock&) = delete;
    SpinLock& operator=(const SpinLock&) = delete;

#if defined(ESP_PLATFORM)
    void lock() { portENTER_CRITICAL(&mux_); }
    void unlock() { portEXIT_CRITICAL(&mux_); }

private:
    portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
#else
    void lock() {
        while (flag_.test_and_set(std::memory_order_acquire)) {
        }
    }
    void unlock() { flag_.clear(std::memory_order_release); }

private:
    std::atomic_flag flag_ = ATOMIC_FLAG_INIT;
#endif
};

/// Sleeping lock for larger values (text, structs). Statically allocated on ESP32.
class Mutex {
public:
#if defined(ESP_PLATFORM)
    Mutex() : handle_(xSemaphoreCreateMutexStatic(&buffer_)) {}
    void lock() { xSemaphoreTake(handle_, portMAX_DELAY); }
    void unlock() { xSemaphoreGive(handle_); }
#else
    Mutex() = default;
    void lock() { mutex_.lock(); }
    void unlock() { mutex_.unlock(); }
#endif
    Mutex(const Mutex&) = delete;
    Mutex& operator=(const Mutex&) = delete;

private:
#if defined(ESP_PLATFORM)
    StaticSemaphore_t buffer_;
    SemaphoreHandle_t handle_;
#else
    std::mutex mutex_;
#endif
};

template <class L>
class LockGuard {
public:
    explicit LockGuard(L& lock) : lock_(lock) { lock_.lock(); }
    ~LockGuard() { lock_.unlock(); }
    LockGuard(const LockGuard&) = delete;
    LockGuard& operator=(const LockGuard&) = delete;

private:
    L& lock_;
};

}  // namespace osal
}  // namespace mplc
