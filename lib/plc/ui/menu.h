// Menu generated from the entity tree: every entity with `ui` shows up, Setpoints are
// editable. Nothing has to be written per entity. Portable and tested on a PC.
//
//   Overview     live values of the first ui entities; any key opens the menu
//   Menu         the tree, plus "Hardware" and "Messages"
//   Hardware     channels and what they are bound to; choose one to scan and rebind it,
//                with live sensor readings to tell identical sensors apart
//   Messages     the latest notify() texts; new ones also cover the last row for a while
//
// Edits go through submit(), so they are validated like any remote write.
// All methods except notify() belong to one task (normally UiService).
#pragma once

#include <vector>

#include "../core/binding.h"
#include "../core/runtime.h"
#include "screen.h"

namespace mplc {

class Menu {
public:
    static constexpr Millis kIdleTimeout = 60000;  ///< back to the overview, dropping an edit
    static constexpr Millis kRescan = 2000;

    Menu(Runtime& runtime, BindingManager& io, const char* title) : runtime_(runtime), io_(io), title_(title) {}

    void key(Key k);
    void render(Screen& out);

    /// Shows text for ms and keeps it in the message list. Safe from any task but not
    /// from control units: it takes a lock.
    void notify(const char* text, Millis ms = 3000);

private:
    enum class PageKind : uint8_t { Overview, Group, Edit, Channels, Devices, Number, Messages };
    enum class ItemKind : uint8_t { Back, Group, Entity, Hardware, Messages, Channel, Unbind, Device, Info };
    struct Item {
        ItemKind kind;
        Node* node;
        size_t index;  // channel, device or message
    };
    struct Page {
        PageKind kind;
        Node* node;
        size_t cursor;
        size_t channel;
    };
    struct Device {
        Driver* driver;
        FoundDevice found;
    };
    struct Message {
        Text<40> text;
        Millis at;
    };
    using Guard = osal::LockGuard<osal::Mutex>;
    static constexpr size_t kMessages = 8;

    Page& page() { return pages_.back(); }
    void open(PageKind kind, Node* node, size_t channel = 0);
    void back();
    void enter();
    void buildItems();
    void rowText(const Item& item, char* out, size_t len);
    void entityRow(const EntityBase& e, char* out, size_t len) const;
    void scanDevices();

    void startEdit(EntityBase& e);
    void step(int direction);
    void finishEdit();
    void draftText(char* out, size_t len) const;

    Runtime& runtime_;
    BindingManager& io_;
    const char* title_;

    std::vector<Page> pages_{{PageKind::Overview, nullptr, 0, 0}};
    std::vector<Item> items_;
    std::vector<Device> devices_;
    Millis lastScan_ = 0;
    Millis lastKey_ = 0;

    // Value being edited: number, enum index or 0/1.
    EntityBase* editing_ = nullptr;
    double draft_ = 0;
    Device chosen_{};  // device waiting for its label number

    osal::Mutex messageLock_;
    Message messages_[kMessages];
    size_t messageCount_ = 0;  // ever shown; the newest is at (count - 1) % kMessages
    Millis toastUntil_ = 0;
    bool toast_ = false;
};

/// Runs a menu on a display in its own task. Keys arrive from any task.
class UiService : public Service {
public:
    UiService(Menu& menu, Display& display) : menu_(menu), display_(display) {}

    bool begin(Runtime&) override {
        ok_ = display_.begin();
        return true;  // a device without its display still controls
    }
    void poll() override;
    /// Between polls only the latest key counts.
    void key(Key k) { key_.store(k, std::memory_order_release); }

private:
    Menu& menu_;
    Display& display_;
    std::atomic<Key> key_{Key::None};
    Screen shown_;
    bool ok_ = false;
    bool drawn_ = false;
};

}  // namespace mplc
