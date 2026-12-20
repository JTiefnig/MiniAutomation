#include "commissioning.h"

#include <cstring>

#include "json.h"

namespace mplc {
namespace {

void result(char* reply, size_t len, const char* command, const char* error) {
    JsonWriter w(reply, len);
    w.beginObject().string("command", command).boolean("ok", error == nullptr);
    if (error) w.string("error", error);
    w.endObject();
}

/// Copies the next space-separated word of s into out; false if none or too long.
bool word(const char*& s, char* out, size_t len) {
    while (*s == ' ') ++s;
    size_t n = 0;
    for (; *s && *s != ' '; ++s) {
        if (n + 1 >= len) return false;
        out[n++] = *s;
    }
    out[n] = '\0';
    while (*s == ' ') ++s;
    return n > 0;
}

}  // namespace

void Commissioning::enable(Millis duration) {
    until_.store(now() + duration, std::memory_order_release);
    active_.store(true, std::memory_order_release);
}

bool Commissioning::active() {
    if (!active_.load(std::memory_order_acquire)) return false;
    if (static_cast<int32_t>(now() - until_.load(std::memory_order_acquire)) < 0) return true;
    disable();
    return false;
}

void Commissioning::handle(const char* command, const char* payload, char* reply, size_t len) {
    if (!active()) return result(reply, len, command, "commissioning is off; enable it on the device");
    if (std::strcmp(command, "list") == 0) return list(payload, reply, len);
    if (std::strcmp(command, "scan") == 0) return scan(payload, reply, len);

    const char* p = payload;
    char path[96];
    if (std::strcmp(command, "unbind") == 0) {
        if (!word(p, path, sizeof path)) return result(reply, len, command, "usage: <channel>");
        const BindError e = bindings_.unbind(path);
        return result(reply, len, command, e == BindError::Ok ? nullptr : toString(e));
    }
    if (std::strcmp(command, "bind") == 0) {
        char driverId[16], addressText[24];
        if (!word(p, path, sizeof path) || !word(p, driverId, sizeof driverId) ||
            !word(p, addressText, sizeof addressText)) {
            return result(reply, len, command, "usage: <channel> <driver> <address> [label]");
        }
        const Driver* d = bindings_.driver(driverId);
        uint64_t address = 0;
        BindError e = BindError::UnknownDriver;
        if (d) {
            e = d->parseAddress(addressText, address) ? bindings_.bind(path, driverId, address, p)
                                                      : BindError::BadAddress;
        }
        return result(reply, len, command, e == BindError::Ok ? nullptr : toString(e));
    }
    result(reply, len, command, "unknown command");
}

void Commissioning::list(const char* payload, char* reply, size_t len) {
    uint64_t start = 0;
    if (*payload && !codec::decode(payload, start)) return result(reply, len, "list", "usage: [start index]");
    const size_t count = bindings_.channelCount();
    size_t end = count;
    // Shrink the page until it fits the reply buffer; "next" tells where to continue.
    for (;;) {
        JsonWriter w(reply, len);
        w.beginObject().string("command", "list").boolean("ok", true).beginArray("channels");
        for (size_t i = static_cast<size_t>(start); i < end; ++i) {
            const BindingManager::ChannelInfo c = bindings_.channel(i);
            w.beginObject().string("path", c.path).string("role", toString(c.role));
            if (c.driver) {
                char address[24] = "?";
                c.driver->formatAddress(c.address, address, sizeof address);
                w.string("driver", c.driver->id()).string("address", address).string("label", c.label.c_str());
            }
            if (c.role == Role::Sensor || !c.driver) {
                w.string("quality", c.driver ? toString(c.quality) : toString(Quality::Unconfigured));
            }
            w.endObject();
        }
        w.endArray();
        if (end < count) w.number("next", static_cast<double>(end));
        w.endObject();
        if (w.ok()) return;
        if (end <= start + 1) return result(reply, len, "list", "reply too long");
        end = static_cast<size_t>(start) + (end - static_cast<size_t>(start)) / 2;
    }
}

void Commissioning::scan(const char* payload, char* reply, size_t len) {
    char id[16];
    const char* p = payload;
    if (!word(p, id, sizeof id)) return result(reply, len, "scan", "usage: <driver>");
    const Driver* d = bindings_.driver(id);
    if (!d) return result(reply, len, "scan", toString(BindError::UnknownDriver));
    FoundDevice found[24];
    const size_t n = bindings_.scan(id, found, 24);
    JsonWriter w(reply, len);
    w.beginObject().string("command", "scan").boolean("ok", true).string("driver", id).beginArray("devices");
    for (size_t i = 0; i < n; ++i) {
        char address[24] = "?";
        d->formatAddress(found[i].address, address, sizeof address);
        w.beginObject().string("address", address);
        if (found[i].hasReading) w.number("reading", found[i].reading);
        for (size_t k = 0; k < bindings_.channelCount(); ++k) {
            const BindingManager::ChannelInfo c = bindings_.channel(k);
            if (c.driver == d && c.address == found[i].address) w.string("channel", c.path);
        }
        w.endObject();
    }
    w.endArray().endObject();
    if (!w.ok()) result(reply, len, "scan", "reply too long");
}

}  // namespace mplc
