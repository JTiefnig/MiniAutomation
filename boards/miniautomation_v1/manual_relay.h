// A relay switched by hand from MQTT or Home Assistant. Off after every boot.
#pragma once

#include <plc_core.h>

class ManualRelay : public mplc::ControlUnit {
public:
    ManualRelay(mplc::Node& parent, const char* name, const char* label)
        : ControlUnit(parent, name), on{this, "switch", false, options(label)} {
        watch(on);
    }

    mplc::Setpoint<bool> on;
    mplc::Output<bool> relay{this, "relay", /*safeValue*/ false, mplc::Options{.mqtt = true}};

    void onEvent(const mplc::Events&) override { relay = on.get(); }

private:
    static mplc::Options options(const char* label) {
        mplc::Options o;
        o.label = label;
        o.ha = true;
        o.persist = false;
        return o;
    }
};
