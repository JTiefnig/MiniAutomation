#include "mqtt_bridge.h"

#include <cstdio>
#include <cstring>

#include "ha_climate.h"
#include "ha_discovery.h"

namespace mplc {
namespace {

constexpr const char* kSet = "/set";
constexpr size_t kSetLen = 4;

bool join(char* out, size_t len, const char* a, const char* b) {
    const int n = std::snprintf(out, len, "%s%s", a, b);
    return n >= 0 && static_cast<size_t>(n) < len;
}

}  // namespace

bool MqttBridge::begin() {
    const Registry& reg = runtime_.registry();
    items_.resize(reg.size());
    if (!join(statusTopic_, sizeof statusTopic_, runtime_.name(), "/status")) return false;
    if (reg.find(statusTopic_)) return false;  // would collide with availability
    if (config_.discoveryPrefix &&
        !join(haStatusTopic_, sizeof haStatusTopic_, config_.discoveryPrefix, "/status")) {
        return false;
    }
    for (size_t i = 0; i < reg.size(); ++i) {
        if (reg.at(i).mqtt() && std::strlen(reg.pathAt(i)) + sizeof "/quality" > kMaxTopic) return false;
    }
    groups_.clear();
    collectGroups(runtime_);
    return true;
}

void MqttBridge::collectGroups(const Node& node) {
    if (const HaGroup* g = node.asHaGroup()) groups_.push_back(g);
    for (const Node* c = node.firstChild(); c; c = c->nextSibling()) collectGroups(*c);
}

void MqttBridge::onConnected() {
    restart_.store(true, std::memory_order_release);
    connected_.store(true, std::memory_order_release);
}

// ---- inbound ------------------------------------------------------------------

void MqttBridge::onMessage(const char* topic, size_t topicLen, const char* data, size_t dataLen, bool retained) {
    // Home Assistant restarted: it needs the discovery messages again.
    if (haStatusTopic_[0] && topicLen == std::strlen(haStatusTopic_) &&
        std::memcmp(topic, haStatusTopic_, topicLen) == 0) {
        if (!retained && dataLen == 6 && std::memcmp(data, "online", 6) == 0) {
            rediscover_.store(true, std::memory_order_release);
        }
        return;
    }
    if (retained) return;  // a stale command must not act at boot
    if (topicLen <= kSetLen || topicLen - kSetLen >= kMaxTopic || dataLen >= kMaxPayload ||
        std::memcmp(topic + topicLen - kSetLen, kSet, kSetLen) != 0) {
        return reject();
    }
    char path[kMaxTopic];
    char payload[kMaxPayload];
    std::memcpy(path, topic, topicLen - kSetLen);
    path[topicLen - kSetLen] = '\0';
    std::memcpy(payload, data, dataLen);
    payload[dataLen] = '\0';

    if (commandHandler_) {
        const size_t root = std::strlen(runtime_.name());
        const size_t prefix = std::strlen(commandPrefix_);
        if (std::strncmp(path, runtime_.name(), root) == 0 && path[root] == '/' &&
            std::strncmp(path + root + 1, commandPrefix_, prefix) == 0 && path[root + 1 + prefix] == '/') {
            const char* name = path + root + prefix + 2;
            osal::LockGuard<osal::Mutex> g(commandLock_);
            if (commandWaiting_ || std::strlen(name) >= sizeof commandName_) return reject();
            std::strcpy(commandName_, name);
            std::strcpy(commandPayload_, payload);
            commandWaiting_ = true;
            return;
        }
    }

    const Registry& reg = runtime_.registry();
    EntityBase* e = reg.find(path);
    if (!e || !e->mqtt()) return reject();
    size_t i = 0;
    while (&reg.at(i) != e) ++i;

    // 10 writes at once, then 10 per second.
    Item& item = items_[i];
    const Millis t = now();
    const Millis refill = (t - item.inboundRefill) / 100;
    if (refill > 0) {
        item.inboundTokens = static_cast<uint8_t>(refill >= 10u - item.inboundTokens ? 10 : item.inboundTokens + refill);
        item.inboundRefill = t;
    }
    if (item.inboundTokens == 0) return reject();
    --item.inboundTokens;

    if (e->submit(payload) != WriteResult::Ok) reject();
}

// ---- outbound -----------------------------------------------------------------

bool MqttBridge::takeToken() {
    const Millis t = now();
    const uint32_t cap = config_.burst * 1000u;
    const Millis dt = t - lastRefill_ > 60000 ? 60000 : t - lastRefill_;
    lastRefill_ = t;
    tokensX1000_ += dt * config_.ratePerSecond;
    if (tokensX1000_ > cap) tokensX1000_ = cap;
    if (tokensX1000_ < 1000) return false;
    tokensX1000_ -= 1000;
    return true;
}

bool MqttBridge::send(const char* topic, const char* payload, uint8_t qos, bool retain) {
    if (!transport_.publish(topic, payload, qos, retain)) return false;
    ++published_;
    return true;
}

bool MqttBridge::subscribeStep() {
    const Registry& reg = runtime_.registry();
    for (; step_ < reg.size(); ++step_) {
        const EntityBase& e = reg.at(step_);
        if (!e.mqtt() || !e.acceptsRemoteWrites()) continue;
        join(topic_, sizeof topic_, reg.pathAt(step_), kSet);
        if (!transport_.subscribe(topic_, 1)) return false;
    }
    if (step_ == reg.size()) {
        if (haStatusTopic_[0] && !transport_.subscribe(haStatusTopic_, 0)) return false;
        ++step_;
    }
    if (commandHandler_) {
        std::snprintf(topic_, sizeof topic_, "%s/%s/+/set", runtime_.name(), commandPrefix_);
        if (!transport_.subscribe(topic_, 1)) return false;
    }
    return true;
}

bool MqttBridge::publishDiscovery(size_t index) {
    const Registry& reg = runtime_.registry();
    if (index >= reg.size()) {
        const HaGroup& g = *groups_[index - reg.size()];
        if (!g.discovery(statusTopic_, config_, topic_, sizeof topic_, buffer_, sizeof buffer_)) return true;
        return takeToken() && send(topic_, buffer_, 1, true);
    }
    const EntityBase& e = reg.at(index);
    if (!e.ha()) return true;
    if (!haDiscovery(e, reg.pathAt(index), statusTopic_, config_, topic_, sizeof topic_, buffer_, sizeof buffer_)) {
        return true;  // cannot ever fit: skip it rather than block the rest
    }
    return takeToken() && send(topic_, buffer_, 1, true);
}

void MqttBridge::publishEntity(size_t index) {
    const Registry& reg = runtime_.registry();
    const EntityBase& e = reg.at(index);
    if (!e.mqtt() || e.isSecret()) return;
    Item& item = items_[index];
    const Options& o = e.options();

    const Quality q = e.quality();
    if (e.role() == Role::Sensor && (!item.qualityPublished || q != item.quality)) {
        join(topic_, sizeof topic_, reg.pathAt(index), "/quality");
        if (!takeToken() || !send(topic_, toString(q), o.qos, o.retain)) return;
        item.quality = q;
        item.qualityPublished = true;
    }
    if (e.role() == Role::Sensor && q != Quality::Good) return;  // no trustworthy value to show

    const Millis t = now();
    const uint32_t v = e.version();  // before encoding: a later change is sent next time
    const Millis age = t - item.lastPublish;
    const bool due = !item.published || (v != item.seen && age >= o.minIntervalMs) ||
                     (o.heartbeatMs != 0 && age >= o.heartbeatMs);
    if (!due) return;
    if (!e.encode(buffer_, sizeof buffer_)) return;
    if (!takeToken() || !send(reg.pathAt(index), buffer_, o.qos, o.retain)) return;
    item.seen = v;
    item.lastPublish = t;
    item.published = true;
}

void MqttBridge::runCommand() {
    char name[sizeof commandName_];
    char payload[sizeof commandPayload_];
    {
        osal::LockGuard<osal::Mutex> g(commandLock_);
        if (!commandWaiting_) return;
        std::strcpy(name, commandName_);
        std::strcpy(payload, commandPayload_);
        commandWaiting_ = false;
    }
    commandHandler_->onCommand(name, payload, buffer_, sizeof buffer_);
    std::snprintf(topic_, sizeof topic_, "%s/%s/result", runtime_.name(), commandPrefix_);
    send(topic_, buffer_, 0, false);
}

void MqttBridge::poll() {
    if (!connected()) return;
    if (restart_.exchange(false, std::memory_order_acq_rel)) {
        phase_ = Phase::Subscribe;
        step_ = 0;
        for (Item& i : items_) i.published = i.qualityPublished = false;
    }

    const size_t n = items_.size();
    switch (phase_) {
        case Phase::Subscribe:
            if (!subscribeStep()) return;
            phase_ = Phase::Online;
            // fall through
        case Phase::Online:
            if (!send(statusTopic_, "online", 1, true)) return;
            phase_ = Phase::Discovery;
            step_ = 0;
            // fall through
        case Phase::Discovery:
            if (config_.discoveryPrefix) {
                for (; step_ < n + groups_.size(); ++step_) {
                    if (!publishDiscovery(step_)) return;
                }
            }
            phase_ = Phase::Run;
            // fall through
        case Phase::Run: break;
    }
    if (rediscover_.exchange(false, std::memory_order_acq_rel)) {
        phase_ = Phase::Discovery;
        step_ = 0;
        return;
    }
    if (commandHandler_) runCommand();
    for (size_t k = 0; k < n; ++k) publishEntity((next_ + k) % n);
    if (n) next_ = (next_ + 1) % n;
}

}  // namespace mplc
