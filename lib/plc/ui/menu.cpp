#include "menu.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace mplc {
namespace {

/// Characters on the display: UTF-8 continuation bytes take no space.
size_t width(const char* s) {
    size_t n = 0;
    for (; *s; ++s) n += (static_cast<unsigned char>(*s) & 0xC0) != 0x80;
    return n;
}

/// Copies at most cols characters of s without splitting one.
void fit(char* out, size_t len, const char* s, size_t cols) {
    size_t n = 0, used = 0;
    while (*s && n + 4 < len) {
        if ((static_cast<unsigned char>(*s) & 0xC0) != 0x80 && used++ == cols) break;
        do out[n++] = *s++;
        while ((static_cast<unsigned char>(*s) & 0xC0) == 0x80);
    }
    out[n] = '\0';
}

/// "left      right", shortening left if there is not enough room.
void columns(char* out, size_t len, const char* left, const char* right, size_t cols) {
    char r[Screen::kBytes], l[Screen::kBytes];
    fit(r, sizeof r, right, cols);
    const size_t rw = width(r);
    fit(l, sizeof l, left, cols > rw + 1 ? cols - rw - 1 : 0);
    const size_t gap = cols - rw - width(l);
    std::snprintf(out, len, "%s%*s%s", l, static_cast<int>(gap), "", r);
}

bool visible(Node& n) {
    if (const EntityBase* e = n.asEntity()) return e->ui();
    for (Node* c = n.firstChild(); c; c = c->nextSibling()) {
        if (visible(*c)) return true;
    }
    return false;
}

void collect(Node& n, std::vector<EntityBase*>& out, size_t max) {
    for (Node* c = n.firstChild(); c && out.size() < max; c = c->nextSibling()) {
        if (EntityBase* e = c->asEntity()) {
            if (e->ui()) out.push_back(e);
        } else {
            collect(*c, out, max);
        }
    }
}

bool editable(const EntityBase& e) {
    const ValueKind k = e.kind();
    return e.acceptsRemoteWrites() && !e.isSecret() &&
           (k == ValueKind::Bool || k == ValueKind::Int || k == ValueKind::Float || k == ValueKind::Enum);
}

const char* afterRoot(const char* path) {
    const char* slash = std::strchr(path, '/');
    return slash ? slash + 1 : path;
}

}  // namespace

// ---- messages ---------------------------------------------------------------------

void Menu::notify(const char* text, Millis ms) {
    Guard g(messageLock_);
    Message& m = messages_[messageCount_++ % kMessages];
    m.text = text;
    m.at = now();
    toastUntil_ = m.at + ms;
    toast_ = true;
}

// ---- navigation -------------------------------------------------------------------

void Menu::open(PageKind kind, Node* node, size_t channel) {
    pages_.push_back({kind, node, 0, channel});
    if (kind == PageKind::Devices) scanDevices();
}

void Menu::back() {
    if (pages_.size() > 1) pages_.pop_back();
    editing_ = nullptr;
}

void Menu::key(Key k) {
    if (k == Key::None) return;
    lastKey_ = now();
    const PageKind kind = page().kind;
    if (kind == PageKind::Overview) return open(PageKind::Group, &runtime_);
    if (k == Key::Back) return back();
    if (kind == PageKind::Edit || kind == PageKind::Number) {
        if (k == Key::Enter) finishEdit();
        else step(k == Key::Up ? 1 : -1);
        return;
    }
    buildItems();
    const size_t n = items_.size();
    if (page().cursor >= n) page().cursor = n - 1;
    if (k == Key::Enter) return enter();
    page().cursor = (page().cursor + (k == Key::Down ? 1 : n - 1)) % n;
}

void Menu::enter() {
    const Item item = items_[page().cursor];
    switch (item.kind) {
        case ItemKind::Back: return back();
        case ItemKind::Group: return open(PageKind::Group, item.node);
        case ItemKind::Hardware: return open(PageKind::Channels, nullptr);
        case ItemKind::Messages: return open(PageKind::Messages, nullptr);
        case ItemKind::Channel: return open(PageKind::Devices, nullptr, item.index);
        case ItemKind::Entity:
            if (editable(*item.node->asEntity())) startEdit(*item.node->asEntity());
            return;
        case ItemKind::Unbind: {
            const BindError e = io_.unbind(io_.channel(page().channel).path);
            notify(e == BindError::Ok ? "Unassigned" : toString(e));
            return back();
        }
        case ItemKind::Device:
            chosen_ = devices_[item.index];
            draft_ = 0;
            return open(PageKind::Number, nullptr, page().channel);
        case ItemKind::Info: return;
    }
}

// ---- lists ------------------------------------------------------------------------

void Menu::buildItems() {
    items_.clear();
    items_.push_back({ItemKind::Back, nullptr, 0});
    switch (page().kind) {
        case PageKind::Group:
            for (Node* c = page().node->firstChild(); c; c = c->nextSibling()) {
                if (visible(*c)) items_.push_back({c->asEntity() ? ItemKind::Entity : ItemKind::Group, c, 0});
            }
            if (page().node == &runtime_) {
                items_.push_back({ItemKind::Hardware, nullptr, 0});
                items_.push_back({ItemKind::Messages, nullptr, 0});
            }
            break;
        case PageKind::Channels:
            for (size_t i = 0; i < io_.channelCount(); ++i) items_.push_back({ItemKind::Channel, nullptr, i});
            break;
        case PageKind::Devices:
            items_.push_back({ItemKind::Unbind, nullptr, 0});  // always, so rows never shift
            for (size_t i = 0; i < devices_.size(); ++i) items_.push_back({ItemKind::Device, nullptr, i});
            break;
        case PageKind::Messages: {
            Guard g(messageLock_);
            const size_t n = messageCount_ < kMessages ? messageCount_ : kMessages;
            for (size_t i = 0; i < n; ++i) {
                items_.push_back({ItemKind::Info, nullptr, (messageCount_ - 1 - i) % kMessages});
            }
            break;
        }
        default: break;
    }
}

void Menu::scanDevices() {
    // Keep the cursor on the same device, even if others appeared or vanished meanwhile:
    // Enter must never act on something the user did not see selected.
    buildItems();
    Device selected{};
    bool hadSelection = false;
    if (page().cursor < items_.size() && items_[page().cursor].kind == ItemKind::Device) {
        selected = devices_[items_[page().cursor].index];
        hadSelection = true;
    }

    const BindingManager::ChannelInfo c = io_.channel(page().channel);
    devices_.clear();
    for (Driver* d : io_.drivers()) {
        if (!d->supports(c.role, c.kind)) continue;
        FoundDevice found[24];
        const size_t n = io_.scan(d->id(), found, 24);
        for (size_t i = 0; i < n && i < 24; ++i) devices_.push_back({d, found[i]});
    }
    lastScan_ = now();

    if (!hadSelection) return;
    page().cursor = 0;
    buildItems();
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].kind != ItemKind::Device) continue;
        const Device& d = devices_[items_[i].index];
        if (d.driver == selected.driver && d.found.address == selected.found.address) page().cursor = i;
    }
}

void Menu::entityRow(const EntityBase& e, char* out, size_t len) const {
    char value[Screen::kBytes];
    if (e.isSecret()) {
        std::strcpy(value, "****");
    } else if (e.role() == Role::Sensor && e.quality() != Quality::Good) {
        std::snprintf(value, sizeof value, "%s", toString(e.quality()));
    } else {
        char v[Screen::kBytes - 12] = "?";
        e.encode(v, sizeof v);
        std::snprintf(value, sizeof value, "%s%.8s", v, e.options().unit ? e.options().unit : "");
    }
    columns(out, len, e.label(), value, Screen::kCols - 1);
}

void Menu::rowText(const Item& item, char* out, size_t len) {
    constexpr size_t kCols = Screen::kCols - 1;  // the first column shows the cursor
    switch (item.kind) {
        case ItemKind::Back: std::snprintf(out, len, "< back"); return;
        case ItemKind::Group: columns(out, len, item.node->name(), ">", kCols); return;
        case ItemKind::Hardware: columns(out, len, "Hardware", ">", kCols); return;
        case ItemKind::Messages: columns(out, len, "Messages", ">", kCols); return;
        case ItemKind::Unbind: std::snprintf(out, len, "unassign"); return;
        case ItemKind::Entity: entityRow(*item.node->asEntity(), out, len); return;
        case ItemKind::Channel: {
            const BindingManager::ChannelInfo c = io_.channel(item.index);
            char address[24] = "--";
            if (c.driver && !c.label.empty()) std::snprintf(address, sizeof address, "%.8s", c.label.c_str());
            else if (c.driver) c.driver->formatAddress(c.address, address, sizeof address);
            const size_t n = std::strlen(address);
            columns(out, len, afterRoot(c.path), n > 4 && c.label.empty() ? address + n - 4 : address, kCols);
            return;
        }
        case ItemKind::Device: {
            const Device& d = devices_[item.index];
            char address[24] = "?", left[40], right[12] = "";
            d.driver->formatAddress(d.found.address, address, sizeof address);
            const size_t n = std::strlen(address);
            std::snprintf(left, sizeof left, "%.8s %s", d.driver->id(), n > 4 ? address + n - 4 : address);
            if (d.found.hasReading) std::snprintf(right, sizeof right, "%.1f", static_cast<double>(d.found.reading));
            for (size_t i = 0; i < io_.channelCount(); ++i) {
                const BindingManager::ChannelInfo c = io_.channel(i);
                if (c.driver == d.driver && c.address == d.found.address) {
                    std::strncat(right, "*", sizeof right - std::strlen(right) - 1);  // in use
                }
            }
            columns(out, len, left, right, kCols);
            return;
        }
        case ItemKind::Info: {
            Guard g(messageLock_);
            const Message& m = messages_[item.index];
            char age[12];
            std::snprintf(age, sizeof age, "%um", static_cast<unsigned>((now() - m.at) / 60000));
            columns(out, len, m.text.c_str(), age, kCols);
            return;
        }
    }
}

// ---- editing ----------------------------------------------------------------------

void Menu::startEdit(EntityBase& e) {
    char text[Screen::kBytes];
    if (!e.encode(text, sizeof text)) return;
    draft_ = 0;
    if (e.kind() == ValueKind::Bool) {
        bool b = false;
        codec::decodeBool(text, b);
        draft_ = b;
    } else if (e.kind() == ValueKind::Enum) {
        size_t count = 0, index = 0;
        const char* const* names = e.enumNames(count);
        codec::decodeEnum(text, names, count, index);
        draft_ = static_cast<double>(index);
    } else {
        codec::decodeFloat(text, draft_);
    }
    open(PageKind::Edit, &e);
    editing_ = &e;
}

void Menu::step(int direction) {
    // Choices behave like a list: Down is the next one. Numbers: Up is more.
    if (page().kind == PageKind::Number) {  // label number 0 (none) to 99
        draft_ = std::fmod(draft_ - direction + 100, 100);
        return;
    }
    const Options& o = editing_->options();
    size_t count = 2;
    switch (editing_->kind()) {
        case ValueKind::Enum:
            editing_->enumNames(count);
            // fall through
        case ValueKind::Bool:
            draft_ = std::fmod(draft_ - direction + static_cast<double>(count), static_cast<double>(count));
            return;
        default: break;
    }
    const bool isFloat = editing_->kind() == ValueKind::Float;
    // Options hold floats: 0.1f is 0.100000001 as a double, so round to the step grid.
    const double s = !std::isnan(o.step) ? std::round(o.step * 1e4) / 1e4 : isFloat ? 0.1 : 1.0;
    double v = std::round((draft_ / s + direction) * 1e4) / 1e4 * s;
    v = std::round(v * 1e4) / 1e4;
    const double lo = o.min, hi = o.max;
    const double slack = s * 1e-3;
    if (!std::isnan(o.max) && v > hi + slack) v = draft_ < hi - slack || std::isnan(o.min) ? hi : lo;
    if (!std::isnan(o.min) && v < lo - slack) v = draft_ > lo + slack || std::isnan(o.max) ? lo : hi;
    draft_ = v;
}

void Menu::draftText(char* out, size_t len) const {
    switch (editing_->kind()) {
        case ValueKind::Bool: codec::encodeBool(draft_ != 0, out, len); return;
        case ValueKind::Enum: {
            size_t count = 0;
            std::snprintf(out, len, "%s", editing_->enumNames(count)[static_cast<size_t>(draft_)]);
            return;
        }
        case ValueKind::Int: std::snprintf(out, len, "%.0f", draft_); return;
        default: codec::encodeFloat(draft_, out, len); return;
    }
}

void Menu::finishEdit() {
    if (page().kind == PageKind::Number) {
        char label[8] = "";
        if (draft_ > 0) std::snprintf(label, sizeof label, "#%d", static_cast<int>(draft_));
        const BindError e = io_.bind(io_.channel(page().channel).path, chosen_.driver->id(), chosen_.found.address, label);
        notify(e == BindError::Ok ? "Assigned" : toString(e));
        back();  // number
        back();  // devices
        return;
    }
    char text[Screen::kBytes];
    draftText(text, sizeof text);
    const WriteResult r = editing_->submit(text);
    if (r != WriteResult::Ok) notify(toString(r));
    back();
}

// ---- drawing ----------------------------------------------------------------------

void Menu::render(Screen& out) {
    out = Screen();
    if (pages_.size() > 1 && now() - lastKey_ >= kIdleTimeout) {
        pages_.resize(1);
        editing_ = nullptr;
    }
    const Page& p = page();
    const auto title = [&](const char* t) { fit(out.title, sizeof out.title, t, Screen::kCols); };
    switch (p.kind) {
        case PageKind::Overview: {
            title(title_);
            std::vector<EntityBase*> first;
            collect(runtime_, first, Screen::kRows);
            for (size_t i = 0; i < first.size(); ++i) entityRow(*first[i], out.row[i], sizeof out.row[i]);
            break;
        }
        case PageKind::Edit: {
            title(editing_->label());
            char v[Screen::kBytes - 16];
            draftText(v, sizeof v);
            std::snprintf(out.row[2], sizeof out.row[2], "%s %.8s", v,
                          editing_->options().unit ? editing_->options().unit : "");
            out.selected = 2;
            break;
        }
        case PageKind::Number:
            title("Label number");
            if (draft_ > 0) std::snprintf(out.row[2], sizeof out.row[2], "#%d", static_cast<int>(draft_));
            else std::snprintf(out.row[2], sizeof out.row[2], "no label");
            out.selected = 2;
            break;
        default: {
            if (p.kind == PageKind::Devices) {
                if (now() - lastScan_ >= kRescan) scanDevices();
                title(afterRoot(io_.channel(p.channel).path));
            } else {
                title(p.kind == PageKind::Channels   ? "Hardware"
                      : p.kind == PageKind::Messages ? "Messages"
                      : p.node == &runtime_          ? "Menu"
                                                     : p.node->name());
            }
            buildItems();
            const size_t cursor = page().cursor < items_.size() ? page().cursor : items_.size() - 1;
            const size_t top = cursor >= Screen::kRows ? cursor - Screen::kRows + 1 : 0;
            for (size_t i = 0; i < Screen::kRows && top + i < items_.size(); ++i) {
                rowText(items_[top + i], out.row[i], sizeof out.row[i]);
            }
            out.selected = static_cast<int>(cursor - top);
        }
    }

    Guard g(messageLock_);
    if (toast_ && static_cast<int32_t>(now() - toastUntil_) >= 0) toast_ = false;
    if (toast_) {
        char text[Screen::kBytes];
        std::snprintf(text, sizeof text, "! %s", messages_[(messageCount_ - 1) % kMessages].text.c_str());
        fit(out.row[Screen::kRows - 1], sizeof out.row[0], text, Screen::kCols - 1);
    }
}

void UiService::poll() {
    if (!ok_) return;
    menu_.key(key_.exchange(Key::None, std::memory_order_acq_rel));
    Screen s;
    menu_.render(s);
    if (drawn_ && s == shown_) return;
    display_.draw(s);
    shown_ = s;
    drawn_ = true;
}

}  // namespace mplc
