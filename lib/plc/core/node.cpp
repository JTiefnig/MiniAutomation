#include "node.h"

#include <cstring>

namespace mplc {

Node::Node(const char* name) : name_(name ? name : "") {}

Node::Node(Node& parent, const char* name) : Node(&parent, name) {}

Node::Node(Node* parent, const char* name) : name_(name ? name : "") { attachTo(parent); }

Node::~Node() {
    // Orphan children that outlive us, then unlink from our parent.
    for (Node* c = firstChild_; c; c = c->next_) c->parent_ = nullptr;
    detach();
}

void Node::attachTo(Node* parent) {
    parent_ = parent;
    if (!parent) return;
    if (parent->lastChild_) {
        parent->lastChild_->next_ = this;
    } else {
        parent->firstChild_ = this;
    }
    parent->lastChild_ = this;
}

void Node::detach() {
    if (!parent_) return;
    Node* prev = nullptr;
    for (Node* c = parent_->firstChild_; c; prev = c, c = c->next_) {
        if (c != this) continue;
        if (prev) {
            prev->next_ = next_;
        } else {
            parent_->firstChild_ = next_;
        }
        if (parent_->lastChild_ == this) parent_->lastChild_ = prev;
        break;
    }
    parent_ = nullptr;
    next_ = nullptr;
}

size_t Node::path(char* buf, size_t len) const {
    size_t n = parent_ ? parent_->path(buf, len) : 0;
    if (parent_) {
        if (buf && n + 1 < len) {
            buf[n] = '/';
            buf[n + 1] = '\0';
        }
        ++n;
    }
    const size_t own = std::strlen(name_);
    if (buf && n < len) {
        const size_t room = len - n - 1;
        const size_t copy = own < room ? own : room;
        std::memcpy(buf + n, name_, copy);
        buf[n + copy] = '\0';
    }
    return n + own;
}

}  // namespace mplc
