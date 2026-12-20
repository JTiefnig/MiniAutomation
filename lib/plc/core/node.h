// Naming tree. Every named thing (groups, control units, entities) is a Node.
// Children link into their parent through an intrusive list, so building the tree
// needs no heap. The tree is built at construction and must not change after start.
#pragma once

#include <cstddef>

#include "options.h"

namespace mplc {

class EntityBase;
class ControlUnit;
class HaGroup;

class Node {
public:
    /// Root node, e.g. `PLC plc{"plc"}`. The root name is the first path segment (MQTT root).
    explicit Node(const char* name);
    Node(Node& parent, const char* name);
    Node(Node* parent, const char* name);
    virtual ~Node();

    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;

    const char* name() const { return name_; }
    Node* parent() const { return parent_; }
    Node* firstChild() const { return firstChild_; }
    Node* nextSibling() const { return next_; }

    /// Non-null if this node is an entity (avoids RTTI).
    virtual EntityBase* asEntity() { return nullptr; }
    virtual const EntityBase* asEntity() const { return nullptr; }
    virtual ControlUnit* asControlUnit() { return nullptr; }
    /// Non-null if this node is a Home Assistant entity made of several entities (ha_climate.h).
    virtual const HaGroup* asHaGroup() const { return nullptr; }

    /// Writes the full path ("plc/heating/target") into buf, truncated to fit.
    /// Returns the length of the full path, like snprintf.
    size_t path(char* buf, size_t len) const;

    /// Defaults for entities below this node; explicit entity options win.
    void expose(const Exposure& e) { exposure_ = e; }
    const Exposure& exposure() const { return exposure_; }

private:
    void attachTo(Node* parent);
    void detach();

    const char* name_;
    Node* parent_ = nullptr;
    Node* firstChild_ = nullptr;
    Node* lastChild_ = nullptr;
    Node* next_ = nullptr;
    Exposure exposure_;
};

/// A pure grouping with no logic, e.g. a pump with `pump1/output` and `pump1/status`.
class Component : public Node {
public:
    using Node::Node;
};

}  // namespace mplc
