#include "console.h"

#include <cstdio>
#include <cstring>

namespace mplc {
namespace {

/// Ends the first word of s and returns the rest of the line ("" if there is none).
char* splitWord(char* s) {
    char* space = std::strchr(s, ' ');
    if (!space) return s + std::strlen(s);
    *space = '\0';
    return space + 1;
}

}  // namespace

Console::Action Console::handle(char* line, char* reply, size_t len) {
    char* args = splitWord(line);
    if (std::strcmp(line, "get") == 0) {
        get(args, reply, len);
    } else if (std::strcmp(line, "set") == 0) {
        set(args, reply, len);
    } else if (std::strcmp(line, "commission") == 0) {
        commission(args, reply, len);
    } else if (std::strcmp(line, "restart") == 0) {
        std::snprintf(reply, len, "restarting");
        return Action::Restart;
    } else if (std::strcmp(line, "factory-reset") == 0) {
        if (!persistence_.factoryReset()) {
            std::snprintf(reply, len, "error: could not erase the storage");
            return Action::None;
        }
        std::snprintf(reply, len, "settings erased, restarting");
        return Action::Restart;
    } else {
        std::snprintf(reply, len, "commands: get, set, commission, restart, factory-reset");
    }
    return Action::None;
}

void Console::get(const char* path, char* reply, size_t len) {
    const EntityBase* e = runtime_.registry().find(path);
    if (!e) {
        std::snprintf(reply, len, "error: unknown path");
        return;
    }
    char value[128];
    if (e->isSecret()) std::strcpy(value, "****");
    else if (!e->encode(value, sizeof value)) std::strcpy(value, "?");
    std::snprintf(reply, len, "%s = %s (%s)", path, value, toString(e->quality()));
}

void Console::set(char* args, char* reply, size_t len) {
    const char* value = splitWord(args);
    EntityBase* e = runtime_.registry().find(args);
    if (!e) {
        std::snprintf(reply, len, "error: unknown path");
        return;
    }
    const WriteResult r = e->submit(value);
    std::snprintf(reply, len, r == WriteResult::Ok ? "ok" : "error: %s", toString(r));
}

void Console::commission(char* args, char* reply, size_t len) {
    const char* payload = splitWord(args);
    if (std::strcmp(args, "on") == 0) {
        commissioning_.enable();
        std::snprintf(reply, len, "commissioning on for 10 minutes");
    } else if (std::strcmp(args, "off") == 0) {
        commissioning_.disable();
        std::snprintf(reply, len, "commissioning off");
    } else {
        commissioning_.handle(args, payload, reply, len);
    }
}

}  // namespace mplc
