#include "binding.h"

#include <cstring>

namespace mplc {
namespace {

constexpr const char* kKey = "#bindings";
constexpr uint8_t kVersion = 1;
// version, count, records, crc
constexpr size_t kRecordSize = 4 + 16 + 8 + 25;
constexpr size_t kMaxTable = 2 + BindingManager::kMaxBindings * kRecordSize + 4;

uint32_t hashPath(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; ++s) h = (h ^ static_cast<uint8_t>(*s)) * 16777619u;
    return h;
}

void put(uint8_t*& p, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) *p++ = static_cast<uint8_t>(v >> (8 * i));
}
uint64_t get(const uint8_t*& p, int bytes) {
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= static_cast<uint64_t>(*p++) << (8 * i);
    return v;
}
template <size_t N>
void putText(uint8_t*& p, const Text<N>& t) {
    std::memcpy(p, t.c_str(), t.size());
    std::memset(p + t.size(), 0, N + 1 - t.size());
    p += N + 1;
}
template <size_t N>
void getText(const uint8_t*& p, Text<N>& t) {
    t.assign(reinterpret_cast<const char*>(p));  // stops after N characters at the latest
    p += N + 1;
}

}  // namespace

bool BindingManager::begin(Runtime& runtime) {
    Guard g(lock_);
    const Registry& reg = runtime.registry();
    for (size_t i = 0; i < reg.size(); ++i) {
        EntityBase& e = reg.at(i);
        if (e.role() != Role::Sensor && e.role() != Role::Output) continue;
        channels_.push_back({&e, reg.pathAt(i), hashPath(reg.pathAt(i)), nullptr, 0, {}, 0, false});
    }
    orphans_.reserve(kMaxBindings);
    buffer_.resize(kMaxTable);

    bool ok = true;
    for (Driver* d : drivers_) ok = d->begin() && ok;
    if (!load()) {
        for (const Default& def : defaults_) {
            Channel* c = nullptr;
            for (Channel& k : channels_) {
                if (k.entity == def.entity) c = &k;
            }
            Driver* d = driver(def.driverId);
            if (!c || !d) return false;  // board wiring error
            uint64_t address = def.address;
            if (address == kFirstFound) {
                FoundDevice found[8];
                const size_t n = d->scan(found, 8);
                size_t i = 0;
                while (i < n && user(*d, found[i].address)) ++i;
                if (i == n) continue;  // nothing connected: stays Unconfigured
                address = found[i].address;
            }
            if (attach(*c, *d, address, Label()) != BindError::Ok) ok = false;
        }
    }
    writeOutputs();  // safe values reach the hardware before the first scan
    return ok;
}

void BindingManager::poll() {
    Guard g(lock_);
    for (Driver* d : drivers_) d->poll();
    for (Channel& c : channels_) {
        if (!c.driver || c.entity->role() != Role::Sensor) continue;
        float v = 0;
        Quality q = Quality::Good;
        if (!c.driver->read(c.address, v, q)) continue;
        if (q == Quality::Good) {
            DriverAccess::write(*c.entity, v, q);
        } else {
            DriverAccess::setQuality(*c.entity, q);  // keep the last value
        }
    }
    writeOutputs();
}

void BindingManager::applyOutputs() {
    Guard g(lock_);
    writeOutputs();
}

void BindingManager::writeOutputs() {
    for (Channel& c : channels_) {
        if (!c.driver || c.entity->role() != Role::Output) continue;
        float v = 0;
        if (!DriverAccess::readOutput(*c.entity, v)) continue;
        if (c.hasWritten && v == c.written) continue;
        if (c.driver->write(c.address, v)) {  // a failed write is retried next pass
            c.written = v;
            c.hasWritten = true;
        }
    }
}

Driver* BindingManager::driver(const char* id) const {
    for (Driver* d : drivers_) {
        if (std::strcmp(d->id(), id) == 0) return d;
    }
    return nullptr;
}

BindingManager::Channel* BindingManager::find(const char* path) {
    for (Channel& c : channels_) {
        if (std::strcmp(c.path, path) == 0) return &c;
    }
    return nullptr;
}

const BindingManager::Channel* BindingManager::user(const Driver& d, uint64_t address) const {
    for (const Channel& c : channels_) {
        if (c.driver == &d && c.address == address) return &c;
    }
    return nullptr;
}

BindError BindingManager::attach(Channel& c, Driver& d, uint64_t address, const Label& label) {
    if (!d.supports(c.entity->role(), c.entity->kind())) return BindError::WrongType;
    const Channel* u = user(d, address);
    if (u && u != &c) return BindError::AddressInUse;
    if (!u) {
        const BindError e = d.attach(address, c.entity->role());  // before letting go of the old one
        if (e != BindError::Ok) return e;
        release(c);
        c.driver = &d;
        c.address = address;
        c.hasWritten = false;
    }
    c.label = label;
    return BindError::Ok;
}

void BindingManager::release(Channel& c) {
    if (!c.driver) return;
    if (c.entity->role() == Role::Output) {
        c.driver->write(c.address, DriverAccess::safeValue(*c.entity));
    } else {
        DriverAccess::setQuality(*c.entity, Quality::Unconfigured);
    }
    c.driver->detach(c.address);
    c.driver = nullptr;
    c.address = 0;
    c.label = Label();
    c.hasWritten = false;
}

BindError BindingManager::bind(const char* path, const char* driverId, uint64_t address, const char* label) {
    Guard g(lock_);
    Channel* c = find(path);
    if (!c) return BindError::UnknownChannel;
    Driver* d = driver(driverId);
    if (!d) return BindError::UnknownDriver;
    if (!c->driver) {
        size_t n = orphans_.size();
        for (const Channel& k : channels_) n += k.driver ? 1 : 0;
        if (n >= kMaxBindings) return BindError::TableFull;
    }
    const BindError e = attach(*c, *d, address, Label(label));
    if (e != BindError::Ok) return e;
    writeOutputs();
    return save() ? BindError::Ok : BindError::StoreFailed;
}

BindError BindingManager::unbind(const char* path) {
    Guard g(lock_);
    Channel* c = find(path);
    if (!c) return BindError::UnknownChannel;
    release(*c);
    return save() ? BindError::Ok : BindError::StoreFailed;
}

size_t BindingManager::scan(const char* driverId, FoundDevice* out, size_t max) {
    Guard g(lock_);
    Driver* d = driver(driverId);
    return d ? d->scan(out, max) : 0;
}

BindingManager::ChannelInfo BindingManager::channel(size_t i) {
    Guard g(lock_);
    const Channel& c = channels_[i];
    return {c.path, c.entity->role(), c.entity->kind(), c.entity->quality(), c.driver, c.address, c.label};
}

bool BindingManager::load() {
    const size_t n = store_.load(kKey, buffer_.data(), buffer_.size());
    if (n < 6 || buffer_[0] != kVersion || buffer_[1] > kMaxBindings) return false;
    const size_t count = buffer_[1];
    if (n != 2 + count * kRecordSize + 4) return false;
    const uint8_t* crc = buffer_.data() + n - 4;
    if (get(crc, 4) != crc32(buffer_.data(), n - 4)) return false;

    const uint8_t* p = buffer_.data() + 2;
    for (size_t i = 0; i < count; ++i) {
        Record r;
        r.channel = static_cast<uint32_t>(get(p, 4));
        getText(p, r.driver);
        r.address = get(p, 8);
        getText(p, r.label);
        Channel* c = nullptr;
        for (Channel& k : channels_) {
            if (k.hash == r.channel) c = &k;
        }
        Driver* d = driver(r.driver.c_str());
        if (!c || !d || attach(*c, *d, r.address, r.label) != BindError::Ok) {
            if (!c) orphans_.push_back(r);
        }
    }
    return true;
}

bool BindingManager::save() {
    uint8_t* p = buffer_.data() + 2;
    size_t count = 0;
    const auto add = [&](const Record& r) {
        put(p, r.channel, 4);
        putText(p, r.driver);
        put(p, r.address, 8);
        putText(p, r.label);
        ++count;
    };
    for (const Channel& c : channels_) {
        if (c.driver) add({c.hash, DriverId(c.driver->id()), c.address, c.label});
    }
    for (const Record& r : orphans_) add(r);
    buffer_[0] = kVersion;
    buffer_[1] = static_cast<uint8_t>(count);
    const size_t body = 2 + count * kRecordSize;
    put(p, crc32(buffer_.data(), body), 4);
    return store_.save(kKey, buffer_.data(), body + 4);
}

}  // namespace mplc
