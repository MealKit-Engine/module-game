#pragma once

#include "mealkit/game/BuildInfo.h"
#include "mealkit/game/GameInstance.h"
#include "mealkit/game/Headless.h"
#include "mealkit/platform/System.h"
#include "mealkit/platform/Window.h"

#include <string_view>
#include <type_traits>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

// main of the shipping exe (docs/CODING_MODEL.md "Frame loop for running windowed games"). The game writes just one line in app/main.cpp:
//   MEALKIT_GAME_MAIN(sandbox::GameSession, sandbox::Headless)
// the engine handles the command line (--help), window/renderer, session (solo/host/join/Steam lobby), view-side services (game::Frontend), debug UI (F1),
// automated test output (FINAL, SHADOW, REWIND), and window title (string keys game.title, title.*). --headless goes to the headless entry point.
namespace mealkit::game {

struct GameMainSpec {
    const GameModule* module = nullptr;
    // (optional) defaults of the headless class: port/player count defaults (gameProject is the value of GameModule::projectSettingsType)
    void (*defaults)(MatchOptions& options, const void* gameProject) = nullptr;
    BuildInfo build; // this game build (game version/commit/simulation version, made in the game's main.cpp)
};

// What to change when something other than the shipping exe runs the same frame loop (join windows of editor multiplayer play, editor::runPlayer).
// Defaults are the shipping exe as is.
struct GameRunOptions {
    const ProjectFile* project = nullptr; // already read project settings. If nullptr, loadMatchData finds it
    std::string title;                    // first part of the window title. If empty, string key game.title + game version
    u32 captionColor = kDefaultCaptionColor;
    std::string viewTuningPath;       // view tuning file. assets/view.tuning if empty (reread when changed)
    bool playerFiles = true;          // false: don't read/write settings, rebound keys, saves in the user folder (multiple windows on the same PC)
    bool onlineService = true;        // false: don't log into the online service (Steam)
    bool exitWhenSessionEnds = false; // exit when the session ends or the game leaves the match (menu)
};

// Reads the command line and calls runGame below (--help, --system-info)
int runGame(int argc, char** argv, const GameMainSpec& spec);
// Mounts the game data packs (platform/Pack.h): explicitPack (--pack), else every *.pak next to the exe (shipping), sorted by manifest order then
// id (<pack>.pak.info); None in a dev build folder. Then, if a pack is mounted, the game's modsFolder setting is on and mods is true (--no-mods
// turns it off), every *.pak in <userFolder>/mods the same way (a bad or duplicate mod is skipped with a warning). docs/DECISIONS.md 2026-12-16
// Then, when workshop is true and the workshopMods setting is on, the packs of the Steam Workshop items the player subscribed to and that are
// installed (online/Workshop.h; the same rules, after the mods folder's own, so a local copy of an id wins). The login this needs is skipped by
// automated runs (docs/DECISIONS.md 2026-12-17 "Workshop")
void mountGamePacks(const std::string& explicitPack = {}, bool mods = true, bool workshop = true);
// Prints build.txt next to the exe (written by Export: engine version, commit, content hash) if present
void printBuildStamp();
// Window, renderer, session, Frontend, frame loop. Exit codes (0 normal, 2 desync, 3 session ended during a test, 4 rewind failure, 5 shadow desync)
int runGame(MatchOptions match, const WindowOptions& window, const GameMainSpec& spec, const GameRunOptions& run = {});

template <class GameClass, class HeadlessClass>
GameMainSpec gameMainSpec(const char* name) {
    GameMainSpec spec;
    spec.module = &gameModuleOf<GameClass>(name);
    spec.build = MEALKIT_THIS_BUILD;
    if constexpr (requires { typename HeadlessClass::ProjectSettingsType; }) {
        using Project = typename HeadlessClass::ProjectSettingsType;
        if constexpr (requires { typename GameClass::ProjectSettingsType; })
            static_assert(std::is_same_v<Project, typename GameClass::ProjectSettingsType>,
                          "GameClass and HeadlessClass must use the same ProjectSettingsType");
        if constexpr (requires(MatchOptions& o, const Project& p) { HeadlessClass::defaults(o, p); })
            spec.defaults = [](MatchOptions& o, const void* p) {
                HeadlessClass::defaults(o, *static_cast<const Project*>(p));
            };
    }
    return spec;
}

} // namespace mealkit::game

// Used once in the game's app/main.cpp. MEALKIT_GAME_NAME is the project name (exe name) passed by mealkit_add_game().
// Android has no main: the game is a library the NativeActivity loads, and platform/android/Activity.cpp calls mealkitGameMain.
// iOS has one of its own (platform/ios/App.mm), which runs mealkitGameMain on a thread beside UIKit's
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
#define MEALKIT_GAME_MAIN_NAME mealkitGameMain
#else
#define MEALKIT_GAME_MAIN_NAME main
#endif
#define MEALKIT_GAME_MAIN(GameClass, HeadlessClass)                                                                    \
    int MEALKIT_GAME_MAIN_NAME(int argc, char** argv) {                                                                \
        ::mealkit::attachParentConsole(); /* the shipping exe is a GUI program */                                                 \
        for (int i = 1; i < argc; ++i)                                                                                 \
            if (std::string_view(argv[i]) == "--headless") return mealkitHeadlessMain(argc, argv);                     \
        return ::mealkit::game::runGame(argc, argv,                                                                    \
                                        ::mealkit::game::gameMainSpec<GameClass, HeadlessClass>(MEALKIT_GAME_NAME));   \
    }
