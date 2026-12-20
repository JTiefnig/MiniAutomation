// MQTT adapter over the frozen entity tree. Portable: the network client is behind
// MqttTransport, so publishing rules, commands and discovery are tested on a PC.
//
//   <root>/<path>          state, retained by default
//   <root>/<path>/set      command (Setpoints only); retained commands are ignored
//   <root>/<path>/quality  for Sensors: good | stale | invalid | unconfigured
//   <root>/status          online | offline (last will)
//
// Nothing is queued: each entity remembers the last version it published and the
// current value is encoded at send time, so the latest value wins and memory is bounded.
// Entities are throttled by minIntervalMs, the whole device by a token bucket.
#pragma once

#include <atomic>
#include <vector>

#include "runtime.h"

namespace mplc {

class HaGroup;

class MqttTransport {
public:
    virtual ~MqttTransport() = default;
    /// False if the message was not accepted; the bridge tries again later.
    virtual bool publish(const char* topic, const char* payload, uint8_t qos, bool retain) = 0;
    virtual bool subscribe(const char* topic, uint8_t qos) = 0;
};

/// Handler for non-entity commands below <root>/<prefix>/<name>/set; the reply is
/// published to <root>/<prefix>/result. Runs in the bridge's poll task.
class MqttCommandHandler {
public:
    virtual ~MqttCommandHandler() = default;
    virtual void onCommand(const char* name, const char* payload, char* reply, size_t len) = 0;
};

struct MqttBridgeConfig {
    const char* deviceId = "plc";      ///< unique on the broker; used in discovery ids
    const char* deviceName = "PLC";    ///< shown in Home Assistant
    const char* swVersion = "";
    const char* discoveryPrefix = "homeassistant";  ///< nullptr disables discovery
    uint16_t ratePerSecond = 20;
    uint16_t burst = 50;
};

class MqttBridge {
public:
    static constexpr size_t kMaxTopic = 160;
    static constexpr size_t kMaxPayload = 256;
    static constexpr size_t kMaxReply = 1024;

    MqttBridge(Runtime& runtime, MqttTransport& transport, const MqttBridgeConfig& config)
        : runtime_(runtime), transport_(transport), config_(config) {}

    void setCommandHandler(const char* prefix, MqttCommandHandler& handler) {
        commandPrefix_ = prefix;
        commandHandler_ = &handler;
    }

    /// After the registry is frozen. False if an entity or topic does not fit.
    bool begin();

    /// "<root>/status"; the transport registers it as last will with payload "offline".
    const char* statusTopic() const { return statusTopic_; }

    // From the MQTT client's own task.
    void onConnected();
    void onDisconnected() { connected_.store(false, std::memory_order_release); }
    void onMessage(const char* topic, size_t topicLen, const char* data, size_t dataLen, bool retained);

    /// Publishes what is due. Call regularly from the network task.
    void poll();

    bool connected() const { return connected_.load(std::memory_order_acquire); }
    uint32_t rejected() const { return rejected_.load(std::memory_order_relaxed); }
    uint32_t published() const { return published_; }

private:
    struct Item {
        uint32_t seen = 0;
        Millis lastPublish = 0;
        bool published = false;
        bool qualityPublished = false;
        Quality quality = Quality::Good;
        // Inbound limiter, touched only by the MQTT client task.
        Millis inboundRefill = 0;
        uint8_t inboundTokens = 10;
    };
    enum class Phase : uint8_t { Subscribe, Online, Discovery, Run };

    bool send(const char* topic, const char* payload, uint8_t qos, bool retain);
    bool takeToken();
    bool subscribeStep();
    bool publishDiscovery(size_t index);
    void publishEntity(size_t index);
    void runCommand();
    void collectGroups(const Node& node);
    void reject() { rejected_.fetch_add(1, std::memory_order_relaxed); }

    Runtime& runtime_;
    MqttTransport& transport_;
    MqttBridgeConfig config_;
    const char* commandPrefix_ = nullptr;
    MqttCommandHandler* commandHandler_ = nullptr;

    std::vector<Item> items_;
    std::vector<const HaGroup*> groups_;  // published after the entities' discovery
    char statusTopic_[kMaxTopic] = {};
    char haStatusTopic_[64] = {};
    char topic_[kMaxTopic] = {};  // poll task scratch
    char buffer_[kMaxReply] = {};

    std::atomic<bool> connected_{false};
    std::atomic<bool> restart_{false};      // new session: subscribe and publish everything
    std::atomic<bool> rediscover_{false};   // Home Assistant restarted
    std::atomic<uint32_t> rejected_{0};
    uint32_t published_ = 0;

    Phase phase_ = Phase::Subscribe;
    size_t step_ = 0;
    size_t next_ = 0;  // round-robin start, so no entity starves
    uint32_t tokensX1000_ = 0;
    Millis lastRefill_ = 0;

    // One command waiting for the poll task.
    osal::Mutex commandLock_;
    bool commandWaiting_ = false;
    char commandName_[24] = {};
    char commandPayload_[kMaxPayload] = {};
};

}  // namespace mplc
