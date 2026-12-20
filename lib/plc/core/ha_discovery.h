// Home Assistant MQTT discovery messages generated from entity metadata.
#pragma once

#include "entity.h"
#include "mqtt_bridge.h"

namespace mplc {

/// Writes the retained config topic and JSON payload for e. path is its state topic.
/// Returns false if a buffer is too small.
bool haDiscovery(const EntityBase& e, const char* path, const char* statusTopic, const MqttBridgeConfig& device,
                 char* topic, size_t topicLen, char* payload, size_t payloadLen);

}  // namespace mplc
