// Device entry point: the portable core plus the ESP32 port.
//
//   #include <plc.h>
//   using namespace std::chrono_literals;
//   mplc::PLC plc{"plc"};
//   Heating ctrl{plc, "heating1"};
//   void setup() { plc.every(ctrl, 500ms); plc.start(); }
#pragma once

#include "plc_core.h"

#if defined(ESP_PLATFORM)
#include "esp32/freertos_port.h"
#include "esp32/network.h"
#include "esp32/nvs_store.h"

namespace mplc {

namespace detail {
struct PortHolder {
    FreeRtosPort port;
};
}  // namespace detail

/// The runtime wired to FreeRTOS. Create one, at global scope, as the root of the tree.
class PLC : private detail::PortHolder, public Runtime {
public:
    explicit PLC(const char* name) : Runtime(name, port) {}
};

}  // namespace mplc
#endif
