#pragma once

#include "mealkit/core/Reflect.h"
#include "mealkit/core/Types.h"
#include "mealkit/game/SimDebug.h"

#include <functional>
#include <string>
#include <vector>

// Dev command table (docs/DECISIONS.md 2026-12-10, ROADMAP A6/E6): one list of named commands that the in-game dev console (dev builds, F2)
// and the live agent/ service of the game exe (MCP bridge) both run. A command takes the words after its name and answers one JSON text.
// Games add their own with add(). Everything runs on the main thread between frames.
namespace mealkit::game {

struct DevResult {
    bool ok = true;
    std::string text; // JSON (ok), or an error message (not ok)
};

class DevCommandTable {
public:
    using Fn = std::function<DevResult(const std::vector<std::string>& args)>;

    void add(const std::string& name, const std::string& help, Fn fn);
    // "name arg1 \"arg with spaces\"": splits the line (double quotes group words) and runs the command. Unknown names are an error
    DevResult run(const std::string& line) const;
    std::string helpJson() const; // {"commands":[{"name","help"},...]}
    bool has(const std::string& name) const;

private:
    struct Command {
        std::string name, help;
        Fn fn;
    };
    std::vector<Command> m_commands;
};

// What the built-in commands read and drive. Missing callbacks make that command answer "not available".
struct DevHost {
    std::function<reflect::View()> state;  // simulation state while a match runs
    std::function<reflect::View()> tuning; // game tuning values
    std::function<std::string(const std::string& path, const std::string& value)> setTuning; // returns why not, empty = ok (in memory only)
    std::function<std::string()> revertTuning;                                                 // back to the values the game started with
    std::function<std::string()> reloadData; // tables and game.compose from their files; returns why not, empty = ok
    std::function<std::string()> perfJson;
    std::function<SimDebug*()> debug;
    std::function<std::string(const std::string& name)> capture; // returns the PNG path, empty = not possible
};

// help, state [path], tuning [path], tuning.set <path> <value>, tuning.revert, reload, perf, log [lines], pause, resume, step, capture [name]
void addBuiltinDevCommands(DevCommandTable& table, DevHost host);

// JSON helpers (also used by --query)
std::string devJsonString(const std::string& s);
// {"type":..,"count":n,"fields":{path:text}}; with a path only that field or subtree. Empty path list = all (fieldsJson)
std::string devFieldsJson(const reflect::TypeInfo& type, const void* data, const std::vector<std::string>& paths);
// Value of key in "a=b&c=d" (query or form body), URL-decoded; empty if missing
std::string devFormValue(const std::string& text, const std::string& key);
bool devPathWanted(const std::string& path, const std::vector<std::string>& paths);

} // namespace mealkit::game
