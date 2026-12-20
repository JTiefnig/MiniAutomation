#include "runtime.h"

#include <algorithm>

namespace mplc {
namespace {

/// True if a is at or after b, robust against the 32-bit millisecond wrap.
bool reached(Millis a, Millis b) { return static_cast<int32_t>(a - b) >= 0; }

Millis gcd(Millis a, Millis b) {
    while (b != 0) {
        const Millis t = a % b;
        a = b;
        b = t;
    }
    return a;
}

void storeMax(std::atomic<Millis>& slot, Millis v) {
    if (v > slot.load(std::memory_order_relaxed)) slot.store(v, std::memory_order_relaxed);
}

ControlUnit* owningUnit(const Node& n) {
    for (Node* p = n.parent(); p; p = p->parent()) {
        if (ControlUnit* u = p->asControlUnit()) return u;
    }
    return nullptr;
}

}  // namespace

const char* toString(TaskClass c) {
    switch (c) {
        case TaskClass::Fast: return "fast";
        case TaskClass::Normal: return "normal";
        case TaskClass::Slow: return "slow";
    }
    return "?";
}

// ---- ExecStats / ControlUnit ------------------------------------------------------

void ExecStats::record(Millis dt) {
    const uint32_t n = runs_.load(std::memory_order_relaxed) + 1;
    runs_.store(n, std::memory_order_relaxed);
    last_.store(dt, std::memory_order_relaxed);
    storeMax(max_, dt);
    const int32_t sample = static_cast<int32_t>(dt * 16);
    const int32_t avg = static_cast<int32_t>(avgX16_.load(std::memory_order_relaxed));
    avgX16_.store(static_cast<uint32_t>(n == 1 ? sample : avg + (sample - avg) / 8), std::memory_order_relaxed);
}

void ControlUnit::fault() {
    faulted_.store(true, std::memory_order_release);
    for (EntityBase* e : outputs_) e->latchSafe();
}

// ---- ControlTask ------------------------------------------------------------------

void ControlTask::fault() {
    faulted_.store(true, std::memory_order_release);
    for (ControlUnit* u : units_) u->fault();
}

Millis ControlTask::runCycle() {
    const Millis start = now();
    osal::setCurrentTaskId(id_);

    if (!started_) {
        started_ = true;
        nextWake_ = start;
        for (ControlUnit* u : units_) {
            u->nextDue_ = start;
            if (!u->faulted()) u->setup();
        }
    } else if (reached(start, nextWake_)) {
        storeMax(jitter_, start - nextWake_);
    }

    if (!faulted()) {
        // 1. copy-in
        for (EntityBase* e : owned_) e->applyPending();

        for (ControlUnit* u : units_) {
            if (u->faulted()) continue;

            // 2. events, coalesced: one onEvent() however many changes arrived
            Events ev;
            ev.triggered = u->triggered_.exchange(false, std::memory_order_acq_rel);
            for (ControlUnit::Watch& w : u->watches_) {
                const uint32_t v = w.entity->version();
                if (v != w.seen) {
                    w.seen = v;
                    ev.changed = true;
                }
            }

            if (u->timerOn_ && reached(start, u->timerDue_)) {
                u->timerOn_ = false;
                ev.timer = true;
            }

            bool due = false;
            if (u->period_ != 0 && reached(start, u->nextDue_)) {
                due = true;
                u->nextDue_ += u->period_;
                while (reached(start, u->nextDue_)) {  // late: skip, never catch up
                    u->nextDue_ += u->period_;
                    u->skipped_.fetch_add(1, std::memory_order_relaxed);
                }
            }
            const bool event = ev.changed || ev.triggered || ev.timer;
            if (!due && !event) continue;

            // 3. run
            const Millis t0 = now();
            if (event) u->onEvent(ev);
            if (due) u->execute();
            const Millis dt = now() - t0;
            u->stats_.record(dt);
            if (u->maxExec_ != 0 && dt > u->maxExec_) u->fault();
        }

        // 4. commit
        for (EntityBase* e : owned_) e->commit();
    }

    osal::setCurrentTaskId(0);
    const Millis end = now();
    stats_.record(end - start);
    lastEnd_.store(end, std::memory_order_release);
    hasRun_.store(true, std::memory_order_release);

    nextWake_ += base_;
    if (reached(end, nextWake_)) {
        overruns_.fetch_add(1, std::memory_order_relaxed);
        const Millis missed = (end - nextWake_) / base_ + 1;
        nextWake_ += missed * base_;
        skipped_.fetch_add(missed, std::memory_order_relaxed);
    }
    return nextWake_;
}

// ---- Runtime ----------------------------------------------------------------------

Runtime::Runtime(const char* name, TaskPort& port) : Node(name), port_(port) {
    classes_[0] = {10, {"plc_fast", 5, 4096, 1}};
    classes_[1] = {100, {"plc_normal", 4, 6144, 1}};
    classes_[2] = {1000, {"plc_slow", 3, 6144, 1}};
    housekeepingSpec_ = {"plc_house", 1, 4096, 0};
}

Runtime::~Runtime() = default;

void Runtime::configure(TaskClass cls, const TaskClassConfig& config) {
    classes_[static_cast<size_t>(cls)] = config;
}

void Runtime::every(ControlUnit& u, Millis period, int priority) {
    const TaskClass cls = period < 100 ? TaskClass::Fast : period < 1000 ? TaskClass::Normal : TaskClass::Slow;
    schedule(u, period, cls, priority);
}

void Runtime::every(ControlUnit& u, Millis period, TaskClass cls, int priority) {
    schedule(u, period, cls, priority);
}

void Runtime::onEvents(ControlUnit& u, TaskClass cls, int priority) { schedule(u, 0, cls, priority); }

void Runtime::schedule(ControlUnit& u, Millis period, TaskClass cls, int priority) {
    if (started_) return;
    u.period_ = period;
    u.class_ = cls;
    u.priority_ = priority;
    if (!u.scheduled_) units_.push_back(&u);
    u.scheduled_ = true;
}

bool Runtime::start(FreezeError* err) {
    if (started_) return false;
    if (!registry_.freeze(*this, err)) return false;

    // One task per class in use; ids 1..3 (0 means "no owner").
    for (ControlUnit* u : units_) {
        const size_t c = static_cast<size_t>(u->class_);
        if (!tasks_[c]) tasks_[c].reset(new ControlTask(u->class_, static_cast<uint8_t>(c + 1)));
        ControlTask& t = *tasks_[c];
        t.units_.push_back(u);
        if (u->period_ != 0) t.base_ = gcd(t.base_, u->period_);
    }
    for (size_t c = 0; c < kTaskClasses; ++c) {
        if (!tasks_[c]) continue;
        ControlTask& t = *tasks_[c];
        if (t.base_ == 0) t.base_ = classes_[c].defaultBase;
        std::stable_sort(t.units_.begin(), t.units_.end(),
                         [](const ControlUnit* a, const ControlUnit* b) { return a->priority_ > b->priority_; });
    }

    // Owners: an entity belongs to the task of its nearest scheduled ControlUnit.
    for (size_t i = 0; i < registry_.size(); ++i) {
        EntityBase& e = registry_.at(i);
        ControlUnit* u = owningUnit(e);
        if (!u || !u->scheduled_) {
            unowned_.push_back(&e);
            continue;
        }
        ControlTask& t = *tasks_[static_cast<size_t>(u->class_)];
        e.bindOwner(t.id_);
        t.owned_.push_back(&e);
        if (e.role() == Role::Output) u->outputs_.push_back(&e);
    }
    for (ControlUnit* u : units_) {
        for (ControlUnit::Watch& w : u->watches_) w.seen = w.entity->version();
    }

    for (ServiceSlot& s : services_) {
        if (!s.service->begin(*this)) return false;
    }

    started_ = true;
    for (ServiceSlot& s : services_) {
        if (!port_.startTask(s.spec, &Runtime::serviceMain, &s)) return false;
    }
    for (size_t c = 0; c < kTaskClasses; ++c) {
        if (!tasks_[c]) continue;
        taskArgs_[c] = {this, tasks_[c].get()};
        if (!port_.startTask(classes_[c].task, &Runtime::controlTaskMain, &taskArgs_[c])) return false;
    }
    return port_.startTask(housekeepingSpec_, &Runtime::housekeepingMain, this);
}

void Runtime::addService(Service& service, const TaskSpec& spec, Millis period) {
    if (!started_) services_.push_back({this, &service, spec, period});
}

void Runtime::serviceMain(void* arg) {
    ServiceSlot& s = *static_cast<ServiceSlot*>(arg);
    while (!s.runtime->servicesStopping_.load(std::memory_order_acquire)) {
        s.service->poll();
        s.runtime->port_.sleepUntil(now() + s.period);
    }
}

void Runtime::stop() {
    stopping_.store(true, std::memory_order_release);
    for (size_t i = 0; i < registry_.size(); ++i) registry_.at(i).latchSafe();
    for (ControlUnit* u : units_) u->shutdown();
    for (ServiceSlot& s : services_) s.service->onStop();
}

void Runtime::housekeeping() {
    for (EntityBase* e : unowned_) e->applyPending();

    const Millis t = now();
    for (auto& task : tasks_) {
        if (!task || task->faulted() || !task->hasRun()) continue;
        const Millis deadline = task->basePeriod() * watchdogCycles_ + 100;
        if (static_cast<int32_t>(t - task->lastCycleEnd()) > static_cast<int32_t>(deadline)) task->fault();
    }
}

void Runtime::controlTaskMain(void* arg) {
    TaskArg& a = *static_cast<TaskArg*>(arg);
    a.runtime->port_.watchdogSubscribe();
    TaskPort& port = a.runtime->port_;
    while (!a.runtime->stopping()) {
        const Millis next = a.task->runCycle();
        port.watchdogFeed();
        // Sleep in slices of at most kMaxSleepSlice so long periods still feed the watchdog.
        for (Millis t = now(); !reached(t, next) && !a.runtime->stopping(); t = now()) {
            port.sleepUntil(next - t > kMaxSleepSlice ? t + kMaxSleepSlice : next);
            port.watchdogFeed();
        }
    }
}

void Runtime::housekeepingMain(void* arg) {
    Runtime& rt = *static_cast<Runtime*>(arg);
    Millis next = now();
    while (!rt.stopping()) {
        rt.housekeeping();
        next += kHousekeepingPeriod;
        if (static_cast<int32_t>(now() - next) > 0) next = now();
        rt.port_.sleepUntil(next);
    }
}

}  // namespace mplc
