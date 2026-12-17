#include "registry.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace mplc {
namespace {

bool validName(const char* s) {
    if (!s || !*s) return false;
    for (; *s; ++s) {
        const char c = *s;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

std::string fullPath(const Node& n) {
    const size_t len = n.path(nullptr, 0);
    std::string s(len, '\0');
    n.path(&s[0], len + 1);  // writes len chars plus the terminator std::string already has
    return s;
}

uint32_t fnv1a(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; ++s) {
        h ^= static_cast<uint8_t>(*s);
        h *= 16777619u;
    }
    return h;
}

/// Explicit entity option, else the nearest node default (if inherited), else the role default.
bool resolve(const EntityBase& e, Flag Options::*opt, Flag Exposure::*exp, bool inherit, bool roleDefault) {
    const Flag own = e.options().*opt;
    if (own.isSet()) return own.get(false);
    if (inherit) {
        for (const Node* n = e.parent(); n; n = n->parent()) {
            const Flag f = n->exposure().*exp;
            if (f.isSet()) return f.get(false);
        }
    }
    return roleDefault;
}

}  // namespace

const char* toString(FreezeError::Code c) {
    using C = FreezeError::Code;
    switch (c) {
        case C::None: return "ok";
        case C::BadName: return "invalid name";
        case C::DuplicateName: return "duplicate name";
        case C::EntityHasChildren: return "entity has children";
        case C::PersistNotAllowed: return "persist not allowed for this role";
        case C::SecretExposed: return "secret exposed to Home Assistant";
        case C::BadKey: return "invalid persist key";
        case C::DuplicateKey: return "duplicate persist key";
        case C::AlreadyFrozen: return "already frozen";
    }
    return "?";
}

bool Registry::freeze(Node& root, FreezeError* errOut) {
    FreezeError err;
    bool ok = !frozen_;
    if (!ok) {
        err = {FreezeError::Code::AlreadyFrozen, &root};
    } else {
        entries_.clear();
        ok = visit(root, err);
    }

    if (ok) {
        std::sort(entries_.begin(), entries_.end(),
                  [](const Entry& a, const Entry& b) { return a.path < b.path; });
        // Persist keys must be unique; check pairwise over the (few) persisted entities.
        for (size_t i = 0; ok && i < entries_.size(); ++i) {
            if (!entries_[i].entity->persist()) continue;
            for (size_t j = i + 1; j < entries_.size(); ++j) {
                if (entries_[j].entity->persist() &&
                    std::strcmp(entries_[i].entity->persistKey(), entries_[j].entity->persistKey()) == 0) {
                    err = {FreezeError::Code::DuplicateKey, entries_[j].entity};
                    ok = false;
                    break;
                }
            }
        }
    }

    if (!ok) {
        if (err.code != FreezeError::Code::AlreadyFrozen) entries_.clear();
        if (errOut) *errOut = err;
        return false;
    }
    entries_.shrink_to_fit();
    frozen_ = true;
    if (errOut) *errOut = {};
    return true;
}

bool Registry::visit(Node& node, FreezeError& err) {
    if (!validName(node.name())) {
        err = {FreezeError::Code::BadName, &node};
        return false;
    }
    for (Node* a = node.firstChild(); a; a = a->nextSibling()) {
        for (Node* b = a->nextSibling(); b; b = b->nextSibling()) {
            if (std::strcmp(a->name(), b->name()) == 0) {
                err = {FreezeError::Code::DuplicateName, b};
                return false;
            }
        }
    }

    if (EntityBase* e = node.asEntity()) {
        if (node.firstChild()) {
            err = {FreezeError::Code::EntityHasChildren, &node};
            return false;
        }
        if (!configure(*e, err)) return false;
        entries_.push_back({fullPath(node), e});
        return true;
    }

    for (Node* c = node.firstChild(); c; c = c->nextSibling()) {
        if (!visit(*c, err)) return false;
    }
    return true;
}

bool Registry::configure(EntityBase& e, FreezeError& err) {
    const Role role = e.role();
    // A Variable stays internal unless its own options expose it.
    const bool inherit = role != Role::Variable;
    const bool persistable = role == Role::Setpoint || role == Role::Variable;

    if (e.options().persist.get(false) && !persistable) {
        err = {FreezeError::Code::PersistNotAllowed, &e};
        return false;
    }

    e.ha_ = resolve(e, &Options::ha, &Exposure::ha, inherit, false);
    e.mqtt_ = e.ha_ || resolve(e, &Options::mqtt, &Exposure::mqtt, inherit, false);
    e.persist_ = persistable && resolve(e, &Options::persist, &Exposure::persist,
                                        role == Role::Setpoint, role == Role::Setpoint);
    e.ui_ = resolve(e, &Options::ui, &Exposure::ui, inherit, false);

    if (e.isSecret() && e.ha_) {
        err = {FreezeError::Code::SecretExposed, &e};
        return false;
    }

    e.persistKey_[0] = '\0';
    if (e.persist_) {
        if (const char* key = e.options().key) {
            if (!validName(key) || std::strlen(key) > kMaxKeyLength) {
                err = {FreezeError::Code::BadKey, &e};
                return false;
            }
            std::strcpy(e.persistKey_, key);
        } else {
            std::snprintf(e.persistKey_, sizeof(e.persistKey_), "%08lx",
                          static_cast<unsigned long>(fnv1a(fullPath(e).c_str())));
        }
    }
    return true;
}

EntityBase* Registry::find(const char* path) const {
    if (!path) return nullptr;
    auto it = std::lower_bound(entries_.begin(), entries_.end(), path,
                               [](const Entry& e, const char* p) { return std::strcmp(e.path.c_str(), p) < 0; });
    if (it == entries_.end() || std::strcmp(it->path.c_str(), path) != 0) return nullptr;
    return it->entity;
}

}  // namespace mplc
