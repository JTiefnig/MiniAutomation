// Home Assistant MQTT discovery messages generated from entity metadata.
#pragma once

#include "entity.h"
#include "json.h"
#include "mqtt_bridge.h"

namespace mplc {

/// Writes the retained config topic and JSON payload for e. path is its state topic.
/// Returns false if a buffer is too small.
bool haDiscovery(const EntityBase& e, const char* path, const char* statusTopic, const MqttBridgeConfig& device,
                 char* topic, size_t topicLen, char* payload, size_t payloadLen);

// Building blocks shared with HaGroup implementations.

/// Writes "<prefix>/<comp>/<device>/<object>/config" and the object id (path without the
/// root, '/' as '_'). False if a buffer is too small.
bool haConfigTopic(const char* comp, const char* path, const MqttBridgeConfig& device, char* topic,
                   size_t topicLen, char* object, size_t objectLen);
/// "name" from the label or, without one, from the path without the root ("heating target").
void haName(JsonWriter& w, const char* label, const char* path);
/// "unique_id": "<device>_<object>".
void haUniqueId(JsonWriter& w, const MqttBridgeConfig& device, const char* object);
/// "device" block; closes nothing.
void haDevice(JsonWriter& w, const MqttBridgeConfig& device);

}  // namespace mplc
