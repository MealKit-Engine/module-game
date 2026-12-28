#include "mealkit/game/DevCommands.h"

#include "mealkit/core/Log.h"

#include <cctype>
#include <cstdlib>

namespace mealkit::game {

std::string devJsonString(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') (out += '\\') += c;
        else if (c == '\n') out += "\\n";
        else if (static_cast<unsigned char>(c) < 0x20) out += ' ';
        else out += c;
    }
    return out + "\"";
}

namespace {
int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
std::string urlDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') out += ' ';
        else if (s[i] == '%' && i + 2 < s.size() && hexDigit(s[i + 1]) >= 0 && hexDigit(s[i + 2]) >= 0) {
            out += static_cast<char>(hexDigit(s[i + 1]) * 16 + hexDigit(s[i + 2]));
            i += 2;
        } else out += s[i];
    }
    return out;
}
} // namespace

std::string devFormValue(const std::string& text, const std::string& key) {
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('&', pos);
        if (end == std::string::npos) end = text.size();
        const std::string pair = text.substr(pos, end - pos);
        const size_t eq = pair.find('=');
        if (urlDecode(pair.substr(0, eq)) == key) return eq == std::string::npos ? std::string() : urlDecode(pair.substr(eq + 1));
        pos = end + 1;
    }
    return {};
}

bool devPathWanted(const std::string& path, const std::vector<std::string>& paths) {
    if (paths.empty()) return true;
    for (const std::string& p : paths)
        if (path == p || path.rfind(p + ".", 0) == 0 || path.rfind(p + "[", 0) == 0) return true;
    return false;
}

std::string devFieldsJson(const reflect::TypeInfo& type, const void* data, const std::vector<std::string>& paths) {
    reflect::TextFields fields;
    reflect::toText(type, data, fields);
    std::string out = "{";
    bool first = true;
    for (const auto& f : fields) {
        if (!devPathWanted(f.first, paths)) continue;
        if (!first) out += ',';
        first = false;
        out += devJsonString(f.first) + ":" + devJsonString(f.second);
    }
    return out + "}";
}

void DevCommandTable::add(const std::string& name, const std::string& help, Fn fn) {
    for (Command& c : m_commands)
        if (c.name == name) {
            c.help = help;
            c.fn = std::move(fn);
            return;
        }
    m_commands.push_back({name, help, std::move(fn)});
}

bool DevCommandTable::has(const std::string& name) const {
    for (const Command& c : m_commands)
        if (c.name == name) return true;
    return false;
}

DevResult DevCommandTable::run(const std::string& line) const {
    std::vector<std::string> words;
    std::string word;
    bool quoted = false, inWord = false;
    for (const char c : line) {
        if (c == '"') {
            quoted = !quoted;
            inWord = true;
        } else if (!quoted && std::isspace(static_cast<unsigned char>(c))) {
            if (inWord) words.push_back(word);
            word.clear();
            inWord = false;
        } else {
            word += c;
            inWord = true;
        }
    }
    if (inWord) words.push_back(word);
    if (words.empty()) return {false, "empty command (try: help)"};
    const std::string name = words.front();
    words.erase(words.begin());
    for (const Command& c : m_commands)
        if (c.name == name) return c.fn(words);
    return {false, "unknown command '" + name + "' (try: help)"};
}

std::string DevCommandTable::helpJson() const {
    std::string out = "{\"commands\":[";
    for (size_t i = 0; i < m_commands.size(); ++i) {
        if (i) out += ',';
        out += "{\"name\":" + devJsonString(m_commands[i].name) + ",\"help\":" + devJsonString(m_commands[i].help) + "}";
    }
    return out + "]}";
}

namespace {

DevResult fieldsResult(const reflect::View& view, const std::vector<std::string>& args, const char* missing) {
    if (!view.type || !view.data) return {false, missing};
    std::vector<std::string> paths;
    if (!args.empty()) {
        const reflect::ValueInfo* value = nullptr;
        void* data = nullptr;
        if (!reflect::resolvePath(*view.type, const_cast<void*>(view.data), args[0], value, data)) return {false, "no field '" + args[0] + "'"};
        paths.push_back(args[0]);
    }
    return {true, std::string("{\"type\":") + devJsonString(view.type->name) + ",\"fields\":" + devFieldsJson(*view.type, view.data, paths) + "}"};
}

} // namespace

void addBuiltinDevCommands(DevCommandTable& table, DevHost host) {
    table.add("help", "list the commands", [&table](const std::vector<std::string>&) { return DevResult{true, table.helpJson()}; });
    table.add("state", "state [path]: simulation state fields while a match runs", [host](const std::vector<std::string>& a) {
        if (!host.state) return DevResult{false, "not available"};
        return fieldsResult(host.state(), a, "no match is running");
    });
    table.add("tuning", "tuning [path]: game tuning values", [host](const std::vector<std::string>& a) {
        if (!host.tuning) return DevResult{false, "not available"};
        return fieldsResult(host.tuning(), a, "no tuning loaded");
    });
    table.add("tuning.set", "tuning.set <path> <value>: change a tuning value in memory (solo only, not saved)", [host](const std::vector<std::string>& a) {
        if (!host.setTuning) return DevResult{false, "not available"};
        if (a.size() != 2) return DevResult{false, "usage: tuning.set <path> <value>"};
        if (const std::string error = host.setTuning(a[0], a[1]); !error.empty()) return DevResult{false, error};
        return DevResult{true, "{\"ok\":true,\"saved\":false}"};
    });
    table.add("tuning.revert", "tuning.revert: back to the values the game started with", [host](const std::vector<std::string>&) {
        if (!host.revertTuning) return DevResult{false, "not available"};
        if (const std::string error = host.revertTuning(); !error.empty()) return DevResult{false, error};
        return DevResult{true, "{\"ok\":true}"};
    });
    table.add("reload", "reload: read the tables, game.compose and dialogue again into the running match (solo only)", [host](const std::vector<std::string>&) {
        if (!host.reloadData) return DevResult{false, "not available"};
        if (const std::string error = host.reloadData(); !error.empty()) return DevResult{false, error};
        return DevResult{true, "{\"ok\":true}"};
    });
    table.add("perf", "perf: latest performance numbers", [host](const std::vector<std::string>&) {
        if (!host.perfJson) return DevResult{false, "not available"};
        return DevResult{true, host.perfJson()};
    });
    table.add("log", "log [lines]: recent log lines (default 50, max 500)", [](const std::vector<std::string>& a) {
        size_t n = a.empty() ? 50 : static_cast<size_t>(std::strtoul(a[0].c_str(), nullptr, 10));
        if (n == 0 || n > 500) n = 50;
        const std::string all = log::recentLines();
        std::vector<std::string> lines;
        size_t pos = 0;
        while (pos < all.size()) {
            size_t end = all.find('\n', pos);
            if (end == std::string::npos) end = all.size();
            if (end > pos) lines.push_back(all.substr(pos, end - pos));
            pos = end + 1;
        }
        std::string out = "{\"lines\":[";
        for (size_t i = lines.size() > n ? lines.size() - n : 0; i < lines.size(); ++i) {
            if (out.back() != '[') out += ',';
            out += devJsonString(lines[i]);
        }
        return DevResult{true, out + "]}"};
    });
    const auto control = [host](const char* what) {
        return [host, what](const std::vector<std::string>&) {
            SimDebug* debug = host.debug ? host.debug() : nullptr;
            if (!debug) return DevResult{false, "no simulation is running (the game may be on its menu)"};
            const std::string w = what;
            if (w == "step") {
                if (!debug->timeline().paused) return DevResult{false, "pause first"};
                debug->stepOnce();
            } else debug->setPaused(w == "pause");
            const Timeline t = debug->timeline();
            return DevResult{true, std::string("{\"ok\":true,\"paused\":") + (t.paused ? "true" : "false") + ",\"live\":" + std::to_string(t.live) + "}"};
        };
    };
    table.add("pause", "pause the simulation", control("pause"));
    table.add("resume", "resume the simulation", control("resume"));
    table.add("step", "step: one tick while paused", control("step"));
    table.add("capture", "capture [name]: save the next frame as a PNG (letters, digits, _ and -)", [host](const std::vector<std::string>& a) {
        if (!host.capture) return DevResult{false, "not available"};
        const std::string name = a.empty() ? "capture" : a[0];
        for (const char c : name)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) return DevResult{false, "name may contain only letters, digits, _ and -"};
        const std::string path = host.capture(name);
        if (path.empty()) return DevResult{false, "cannot capture here"};
        return DevResult{true, "{\"ok\":true,\"path\":" + devJsonString(path) + "}"};
    });
}

} // namespace mealkit::game
