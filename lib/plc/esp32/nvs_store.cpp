#if defined(ESP_PLATFORM)

#include "nvs_store.h"

#include <nvs.h>

namespace mplc {

size_t NvsStore::load(const char* key, void* buf, size_t len) {
    nvs_handle_t h;
    if (nvs_open(ns_, NVS_READONLY, &h) != ESP_OK) return 0;
    const esp_err_t e = nvs_get_blob(h, key, buf, &len);
    nvs_close(h);
    return e == ESP_OK ? len : 0;
}

bool NvsStore::save(const char* key, const void* data, size_t len) {
    nvs_handle_t h;
    if (nvs_open(ns_, NVS_READWRITE, &h) != ESP_OK) return false;
    const bool ok = nvs_set_blob(h, key, data, len) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

bool NvsStore::erase(const char* key) {
    nvs_handle_t h;
    if (nvs_open(ns_, NVS_READWRITE, &h) != ESP_OK) return false;
    const bool ok = nvs_erase_key(h, key) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

}  // namespace mplc

#endif
