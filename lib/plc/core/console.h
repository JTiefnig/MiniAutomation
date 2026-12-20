// Local text console (serial port). Local means trusted: it may enable commissioning and
// set entities that are closed to MQTT, such as credentials. Secrets are never shown.
//
//   get <path>                 value and quality
//   set <path> <value>         Setpoints; the rest of the line is the value
//   commission on | off | list | scan | bind | unbind ...     see commissioning.h
//   restart
//   factory-reset              erases settings, credentials and bindings, then restarts
#pragma once

#include "commissioning.h"
#include "persistence.h"

namespace mplc {

class Console {
public:
    enum class Action : uint8_t { None, Restart };

    Console(Runtime& runtime, Commissioning& commissioning, Persistence& persistence)
        : runtime_(runtime), commissioning_(commissioning), persistence_(persistence) {}

    /// Runs one line (modified in place) and writes the answer. The caller restarts the
    /// device if asked to, after printing it.
    Action handle(char* line, char* reply, size_t len);

private:
    void get(const char* path, char* reply, size_t len);
    void set(char* args, char* reply, size_t len);
    void commission(char* args, char* reply, size_t len);

    Runtime& runtime_;
    Commissioning& commissioning_;
    Persistence& persistence_;
};

}  // namespace mplc
