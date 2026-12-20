// Portable PLC core: everything application code and control units need.
// Contains no framework or hardware includes, so it builds and tests on a PC.
#pragma once

#include "core/binding.h"
#include "core/codec.h"
#include "core/commissioning.h"
#include "core/console.h"
#include "core/control_unit.h"
#include "core/entity.h"
#include "core/driver.h"
#include "core/enum_names.h"
#include "core/kv_store.h"
#include "core/mqtt_bridge.h"
#include "core/node.h"
#include "core/options.h"
#include "core/osal.h"
#include "core/persistence.h"
#include "core/registry.h"
#include "core/roles.h"
#include "core/runtime.h"
#include "core/task_port.h"
#include "core/text.h"
#include "core/typed_entity.h"
