// Commissioning commands: scan hardware and bind it to channels on the running device.
//
// Off by default, because it can reroute outputs. Only local access (button, serial, UI)
// may call enable(); it then switches itself off after a while.
//
//   list    [start index]                       paged: "next" in the reply is the next start
//   scan    <driver>
//   bind    <channel path> <driver> <address> [label ...]
//   unbind  <channel path>
//
// Replies are JSON. The same handler serves MQTT, serial and later the display menu.
#pragma once

#include <atomic>
#include <cstddef>

#include "binding.h"

namespace mplc {

class Commissioning {
public:
    static constexpr Millis kDefaultDuration = 10 * 60 * 1000;

    explicit Commissioning(BindingManager& bindings) : bindings_(bindings) {}

    void enable(Millis duration = kDefaultDuration);
    void disable() { active_.store(false, std::memory_order_release); }
    bool active();

    /// Runs one command and writes the JSON reply. Not for control tasks.
    void handle(const char* command, const char* payload, char* reply, size_t len);

private:
    void list(const char* payload, char* reply, size_t len);
    void scan(const char* payload, char* reply, size_t len);

    BindingManager& bindings_;
    std::atomic<bool> active_{false};
    std::atomic<Millis> until_{0};
};

}  // namespace mplc
