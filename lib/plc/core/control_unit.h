// ControlUnit: a Component with logic. Its entities get its path, belong to its
// control task and are snapshotted and committed around each of its cycles.
//
//   class Heating : public ControlUnit {
//   public:
//       using ControlUnit::ControlUnit;
//       Sensor<float> temperature{this, "temperature"};
//       Output<bool>  heating{this, "heating", false};
//       void execute() override { heating = temperature < 20.0f; }
//   };
//   Heating ctrl{plc, "heating1"};
//   plc.every(ctrl, 500ms);
#pragma once

#include <atomic>
#include <chrono>
#include <vector>

#include "entity.h"
#include "node.h"

namespace mplc {

/// Why onEvent() runs. Several changes before a cycle are delivered as one call.
struct Events {
    bool changed = false;    ///< at least one watched entity changed
    bool triggered = false;  ///< trigger() was called
    bool timer = false;      ///< the time given to startTimer() is over
};

/// Execution-time statistics, written by one task, readable from any.
class ExecStats {
public:
    void record(Millis dt);
    uint32_t runs() const { return runs_.load(std::memory_order_relaxed); }
    Millis last() const { return last_.load(std::memory_order_relaxed); }
    Millis max() const { return max_.load(std::memory_order_relaxed); }
    /// Exponential moving average (weight 1/8), in milliseconds.
    float average() const { return avgX16_.load(std::memory_order_relaxed) / 16.0f; }

private:
    std::atomic<uint32_t> runs_{0};
    std::atomic<Millis> last_{0};
    std::atomic<Millis> max_{0};
    std::atomic<uint32_t> avgX16_{0};
};

enum class TaskClass : uint8_t { Fast = 0, Normal = 1, Slow = 2 };
constexpr size_t kTaskClasses = 3;
const char* toString(TaskClass c);

class ControlUnit : public Component {
public:
    ControlUnit(Node& parent, const char* name) : Component(parent, name) {}
    ControlUnit(Node* parent, const char* name) : Component(parent, name) {}

    ControlUnit* asControlUnit() override { return this; }

    /// Once, in the control task, before the first execute().
    virtual void setup() {}
    /// Every period (units scheduled with Runtime::every).
    virtual void execute() {}
    /// When watched entities changed, trigger() was called or the timer ran out; runs before execute().
    virtual void onEvent(const Events&) {}
    /// Runtime::stop(); outputs are already at their safe values.
    virtual void shutdown() {}

    /// Delivers onEvent() when e changes. Call before start.
    void watch(EntityBase& e) { watches_.push_back({&e, 0}); }

    /// Requests onEvent() in the next cycle. Safe from any task.
    void trigger() { triggered_.store(true, std::memory_order_release); }

    /// Delivers one onEvent() with `timer` set after ms. Starting again restarts it.
    /// Only from this unit's own methods.
    void startTimer(Millis ms) {
        timerDue_ = now() + ms;
        timerOn_ = true;
    }
    void startTimer(std::chrono::milliseconds t) { startTimer(static_cast<Millis>(t.count())); }
    void stopTimer() { timerOn_ = false; }
    bool timerRunning() const { return timerOn_; }

    /// A run longer than this faults the unit (0 = no limit). Call before start.
    void setMaxExecTime(Millis ms) { maxExec_ = ms; }
    Millis maxExecTime() const { return maxExec_; }

    /// A faulted unit no longer runs and its outputs are latched at their safe values.
    bool faulted() const { return faulted_.load(std::memory_order_acquire); }

    const ExecStats& stats() const { return stats_; }
    Millis period() const { return period_; }
    TaskClass taskClass() const { return class_; }
    /// Runs skipped because the task was late (period elapsed more than once).
    uint32_t skippedRuns() const { return skipped_.load(std::memory_order_relaxed); }

private:
    friend class ControlTask;
    friend class Runtime;

    struct Watch {
        EntityBase* entity;
        uint32_t seen;
    };

    void fault();

    std::vector<Watch> watches_;
    std::vector<EntityBase*> outputs_;  // Outputs below this unit, latched on fault
    std::atomic<bool> triggered_{false};
    std::atomic<bool> faulted_{false};
    std::atomic<uint32_t> skipped_{0};
    ExecStats stats_;
    Millis maxExec_ = 0;
    Millis period_ = 0;  // 0 = event-driven only
    Millis nextDue_ = 0;
    Millis timerDue_ = 0;
    bool timerOn_ = false;
    int priority_ = 0;
    TaskClass class_ = TaskClass::Normal;
    bool scheduled_ = false;
};

}  // namespace mplc
