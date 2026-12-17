// Frozen view of the entity tree, built once before start.
//
// freeze() validates names, resolves each entity's exposure (explicit option, else the
// nearest node default, else the role default), assigns NVS keys and builds a sorted
// (path, entity) table. MQTT, Store and UI walk this table; incoming topics are
// resolved with find() instead of walking the tree. Nothing allocates after freeze().
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "entity.h"

namespace mplc {

struct FreezeError {
    enum class Code : uint8_t {
        None,
        BadName,            ///< empty, or contains characters other than A-Z a-z 0-9 _ -
        DuplicateName,      ///< two children of one node share a name
        EntityHasChildren,  ///< entities are leaves; group with Component instead
        PersistNotAllowed,  ///< only Setpoint and Variable values may be persisted
        SecretExposed,      ///< a secret cannot be published to Home Assistant
        BadKey,             ///< explicit persist key empty, too long or invalid
        DuplicateKey,       ///< two persisted entities share an NVS key
        AlreadyFrozen,
    };
    Code code = Code::None;
    const Node* node = nullptr;  ///< offending node
};

const char* toString(FreezeError::Code c);

class Registry {
public:
    static constexpr size_t kMaxKeyLength = 15;  // NVS limit

    /// Builds the table from root. Returns false and fills err on the first problem found.
    bool freeze(Node& root, FreezeError* err = nullptr);
    bool frozen() const { return frozen_; }

    size_t size() const { return entries_.size(); }
    EntityBase& at(size_t i) const { return *entries_[i].entity; }
    const char* pathAt(size_t i) const { return entries_[i].path.c_str(); }

    /// Entity with the full path (e.g. "plc/heating/target"), or nullptr.
    EntityBase* find(const char* path) const;

private:
    struct Entry {
        std::string path;
        EntityBase* entity;
    };

    bool visit(Node& node, FreezeError& err);
    bool configure(EntityBase& e, FreezeError& err);

    std::vector<Entry> entries_;
    bool frozen_ = false;
};

}  // namespace mplc
