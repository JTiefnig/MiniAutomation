// KvStore on ESP32 NVS, one namespace.
#pragma once

#if defined(ESP_PLATFORM)

#include "../core/kv_store.h"

namespace mplc {

class NvsStore : public KvStore {
public:
    explicit NvsStore(const char* nvsNamespace = "plc") : ns_(nvsNamespace) {}
    size_t load(const char* key, void* buf, size_t len) override;
    bool save(const char* key, const void* data, size_t len) override;
    bool erase(const char* key) override;

private:
    const char* ns_;
};

}  // namespace mplc

#endif
