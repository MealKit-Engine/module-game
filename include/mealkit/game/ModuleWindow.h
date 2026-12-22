#pragma once

#include "mealkit/core/Reflect.h" // MEALKIT_MODULE_LOCAL
#include "mealkit/core/Types.h"

#include <cstring>
#include <string>
#include <vector>

// Editor windows a source module brings along (docs/MODULES.md "Module windows"). They live in the module's editor/ folder (or the
// game's own source/editor/), which is compiled only into the game library the editor loads, so nothing of them is in the engine, the
// shipping game or the headless build:
//
//   MEALKIT_MODULE_WINDOW(hfsm_graph, "hfsm", "Graph", "States and transitions as a graph") {
//       ImGui::Text(...);            // the inside of the window; window.game is the running game during play
//   }
//   MEALKIT_MODULE_DEMO(hfsm_demo, "hfsm", "Try a boss with phases") { ... }
//
// The editor lists them on the module's page in [Modules], in Window > Module Windows and in the command palette. A demo shows what
// the module does with its real functions and no game (mealkit/editor/ModuleDemo.h has the parts demos share).
namespace mealkit::game {

class GameInstance;

struct ModuleWindowContext {
    GameInstance* game = nullptr;    // the game being played, nullptr while editing
    const char* projectFolder = "";  // where the project's files are
    f64 dt = 0.0;                    // seconds since the last frame
    std::string status;              // set it to show a line in the editor's status bar
};

struct ModuleWindow {
    const char* module = "";  // module.txt name; "game" for the game's own windows
    const char* title = "";
    const char* summary = ""; // one line: what it is for
    bool demo = false;
    void (*draw)(ModuleWindowContext& window) = nullptr;
};

// Windows of this binary, by module and then title, the demo first: static initialization order differs between builds
inline MEALKIT_MODULE_LOCAL std::vector<ModuleWindow>& moduleWindows() {
    static std::vector<ModuleWindow> list;
    return list;
}

inline bool registerModuleWindow(const ModuleWindow& window) {
    const auto before = [](const ModuleWindow& a, const ModuleWindow& b) {
        if (const int order = std::strcmp(a.module, b.module)) return order < 0;
        return a.demo != b.demo ? a.demo : std::strcmp(a.title, b.title) < 0;
    };
    std::vector<ModuleWindow>& list = moduleWindows();
    size_t at = 0;
    while (at < list.size() && before(list[at], window)) ++at;
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(at), window);
    return true;
}

} // namespace mealkit::game

#define MEALKIT_MODULE_WINDOW_(id, module, title, summary, demo)                                                        \
    static void mealkitModuleWindow_##id(::mealkit::game::ModuleWindowContext& window);                                \
    [[maybe_unused]] static const bool mealkitModuleWindowRegistered_##id =                                            \
        ::mealkit::game::registerModuleWindow({module, title, summary, demo, &mealkitModuleWindow_##id});              \
    static void mealkitModuleWindow_##id([[maybe_unused]] ::mealkit::game::ModuleWindowContext& window)

// In a .cpp of an editor/ folder only. id is any unique identifier
#define MEALKIT_MODULE_WINDOW(id, module, title, summary) MEALKIT_MODULE_WINDOW_(id, module, title, summary, false)
#define MEALKIT_MODULE_DEMO(id, module, summary) MEALKIT_MODULE_WINDOW_(id, module, "Demo", summary, true)
