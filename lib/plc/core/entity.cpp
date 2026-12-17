#include "entity.h"

namespace mplc {

const char* toString(Quality q) {
    switch (q) {
        case Quality::Good: return "good";
        case Quality::Stale: return "stale";
        case Quality::Invalid: return "invalid";
        case Quality::Unconfigured: return "unconfigured";
    }
    return "?";
}

const char* toString(Role r) {
    switch (r) {
        case Role::Variable: return "variable";
        case Role::Sensor: return "sensor";
        case Role::Setpoint: return "setpoint";
        case Role::Output: return "output";
        case Role::Status: return "status";
    }
    return "?";
}

const char* toString(WriteResult r) {
    switch (r) {
        case WriteResult::Ok: return "ok";
        case WriteResult::NotWritable: return "not writable";
        case WriteResult::ParseError: return "parse error";
        case WriteResult::OutOfRange: return "out of range";
    }
    return "?";
}

EntityBase::EntityBase(Node* parent, const char* name, Role role, ValueKind kind,
                       const Options& options, Quality initialQuality)
    : Node(parent, name),
      quality_(initialQuality),
      workingQuality_(initialQuality),
      options_(options),
      role_(role),
      kind_(kind) {}

Access EntityBase::access() const {
    if (role_ != Role::Setpoint) return Access::ReadOnly;
    return options_.secret ? Access::WriteOnly : Access::ReadWrite;
}

}  // namespace mplc
