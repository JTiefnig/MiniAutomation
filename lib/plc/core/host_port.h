// TaskPort on std::thread, for running the runtime on a PC (tests, simulations).
// Destroy it after Runtime::stop(): the destructor joins the threads.
#pragma once

#if !defined(ESP_PLATFORM)

#include <chrono>
#include <thread>
#include <vector>

#include "task_port.h"

namespace mplc {

class HostPort : public TaskPort {
public:
    ~HostPort() override {
        for (std::thread& t : threads_) t.join();
    }

    bool startTask(const TaskSpec&, void (*entry)(void*), void* arg) override {
        threads_.emplace_back(entry, arg);
        return true;
    }

    void sleepUntil(Millis wake) override {
        const int32_t d = static_cast<int32_t>(wake - now());
        if (d > 0) std::this_thread::sleep_for(std::chrono::milliseconds(d));
    }

private:
    std::vector<std::thread> threads_;
};

}  // namespace mplc

#endif
