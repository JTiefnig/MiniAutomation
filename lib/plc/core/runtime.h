// Runtime: the root of the entity tree and the scheduler.
//
// One control task per task class in use (Fast, Normal, Slow), never one per unit.
// Each task runs fixed-rate scan cycles at its base period (the GCD of its units'
// periods):
//   1. copy-in:  apply pending writes (drivers, other tasks, MQTT) to owned entities
//   2. events:   collect watched changes and triggers, coalesced per unit
//   3. units:    run due units in priority order (onEvent, then execute)
//   4. commit:   publish every owned entity's working copy in one step
// Overruns are counted and missed cycles skipped, never queued. A unit exceeding its
// maxExecTime, or a task that stops cycling (watchdog, checked by housekeeping),
// is disabled and its outputs latched at their safe values.
//
// The runtime is hardware-independent: tasks and sleeping go through a TaskPort, time
// through mplc::now(), so the whole schedule is unit-tested on a PC with a fake clock.
#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <vector>

#include "control_unit.h"
#include "registry.h"
#include "task_port.h"

namespace mplc {

class Runtime;

struct TaskClassConfig {
    Millis defaultBase;  ///< cycle period when the class only has event-driven units
    TaskSpec task;
};

class ControlTask {
public:
    ControlTask(TaskClass cls, uint8_t id) : class_(cls), id_(id) {}

    /// Runs one scan cycle now and returns the time the next one is due.
    Millis runCycle();

    TaskClass taskClass() const { return class_; }
    uint8_t id() const { return id_; }
    Millis basePeriod() const { return base_; }
    const std::vector<ControlUnit*>& units() const { return units_; }

    const ExecStats& stats() const { return stats_; }
    /// Largest lateness of a cycle start against its schedule.
    Millis maxJitter() const { return jitter_.load(std::memory_order_relaxed); }
    /// Cycles that ran past the start of the next one.
    uint32_t overruns() const { return overruns_.load(std::memory_order_relaxed); }
    /// Cycles skipped because of overruns.
    uint32_t skippedCycles() const { return skipped_.load(std::memory_order_relaxed); }

    bool hasRun() const { return hasRun_.load(std::memory_order_acquire); }
    Millis lastCycleEnd() const { return lastEnd_.load(std::memory_order_acquire); }
    bool faulted() const { return faulted_.load(std::memory_order_acquire); }

    /// Disables every unit of this task and latches their outputs safe. Any task may call it.
    void fault();

private:
    friend class Runtime;

    TaskClass class_;
    uint8_t id_;
    Millis base_ = 0;
    Millis nextWake_ = 0;
    bool started_ = false;
    std::vector<ControlUnit*> units_;  // priority order
    std::vector<EntityBase*> owned_;
    ExecStats stats_;
    std::atomic<Millis> jitter_{0};
    std::atomic<uint32_t> overruns_{0};
    std::atomic<uint32_t> skipped_{0};
    std::atomic<bool> hasRun_{false};
    std::atomic<Millis> lastEnd_{0};
    std::atomic<bool> faulted_{false};
};

/// Non-control work with its own task: hardware I/O, network, storage. May block.
class Service {
public:
    virtual ~Service() = default;
    /// From Runtime::start(), after the tree is frozen and before any task runs.
    virtual bool begin(Runtime&) { return true; }
    /// Called repeatedly from the service's task.
    virtual void poll() = 0;
    /// From Runtime::stop(), in the caller's task: drive outputs safe, save what must survive.
    virtual void onStop() {}
};

class Runtime : public Node {
public:
    static constexpr Millis kHousekeepingPeriod = 100;
    static constexpr Millis kMaxSleepSlice = 1000;  // well below the 5 s ESP32 task watchdog

    Runtime(const char* name, TaskPort& port);
    ~Runtime() override;

    // ---- configuration (before start) ----------------------------------------

    /// Runs u every period ms. The task class follows from the period:
    /// below 100 ms Fast, below 1000 ms Normal, else Slow.
    void every(ControlUnit& u, Millis period, int priority = 0);
    void every(ControlUnit& u, std::chrono::milliseconds period, int priority = 0) {
        every(u, static_cast<Millis>(period.count()), priority);
    }
    void every(ControlUnit& u, Millis period, TaskClass cls, int priority = 0);

    /// Runs u only on events (watched changes, trigger(), its timer).
    void onEvents(ControlUnit& u, TaskClass cls = TaskClass::Normal, int priority = 0);

    void configure(TaskClass cls, const TaskClassConfig& config);
    void configureHousekeeping(const TaskSpec& spec) { housekeepingSpec_ = spec; }
    /// A task that has not finished a cycle for this many base periods (plus 100 ms) is faulted.
    void setWatchdogCycles(uint32_t cycles) { watchdogCycles_ = cycles; }

    /// Runs service.poll() in its own task, pausing period ms between calls.
    void addService(Service& service, const TaskSpec& spec, Millis period);

    // ---- lifecycle ------------------------------------------------------------

    /// Freezes the tree, assigns entity owners and starts the tasks.
    bool start(FreezeError* err = nullptr);
    bool started() const { return started_; }

    /// Latches every output safe, stops the control tasks, calls each unit's shutdown()
    /// and every service's onStop(). Call it before a restart or a firmware update.
    /// Services keep running, so the I/O service still drives the outputs safe.
    void stop();
    /// Ends the service tasks too (host programs and tests; a device just restarts).
    void stopServices() { servicesStopping_.store(true, std::memory_order_release); }
    bool stopping() const { return stopping_.load(std::memory_order_acquire); }

    /// One housekeeping pass: applies pending writes to entities no task owns and
    /// supervises the control tasks. The housekeeping task calls it every 100 ms.
    void housekeeping();

    const Registry& registry() const { return registry_; }
    /// The task of a class, or nullptr if no unit uses it.
    ControlTask* task(TaskClass cls) const { return tasks_[static_cast<size_t>(cls)].get(); }

private:
    static void controlTaskMain(void* arg);
    static void housekeepingMain(void* arg);
    static void serviceMain(void* arg);
    void schedule(ControlUnit& u, Millis period, TaskClass cls, int priority);

    struct TaskArg {
        Runtime* runtime;
        ControlTask* task;
    };

    struct ServiceSlot {
        Runtime* runtime;
        Service* service;
        TaskSpec spec;
        Millis period;
    };

    TaskPort& port_;
    std::vector<ServiceSlot> services_;
    Registry registry_;
    TaskClassConfig classes_[kTaskClasses];
    TaskSpec housekeepingSpec_;
    std::vector<ControlUnit*> units_;
    std::unique_ptr<ControlTask> tasks_[kTaskClasses];
    TaskArg taskArgs_[kTaskClasses];
    std::vector<EntityBase*> unowned_;
    uint32_t watchdogCycles_ = 5;
    bool started_ = false;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> servicesStopping_{false};
};

}  // namespace mplc
