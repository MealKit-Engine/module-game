// Vendored copy of module-game v0.2.108; change it in that repo (tools\module.ps1 update), not here.
#pragma once

#include "mealkit/core/Types.h"

#include <string>
#include <utility>
#include <vector>

// Command line of game executables (shipping exe, --headless, <game>_headless): the parser and --help are one set.
//   Match options (MatchOptions): create/join room, player count, seed, automated test output. Headless and windowed exes use the same values,
//   and screen flow menus (create/join room) fill the same struct in code to open a session.
//   Window options (WindowOptions): window, renderer, view-side tests. Headless accepts and ignores them (so both can run with the same command line).
namespace mealkit::game {

struct MatchOptions {
    enum class Mode { Offline, Host, Join, SteamHost, SteamJoin } mode = Mode::Offline;
    u16 port = 0; // 0 = game defaults() (usually game.defaultPort in mealkit.project)
    std::string joinAddress; // or a relay room code (net/Relay.h)
    std::string relayUrl;    // --relay <ws://host:port>: host and join codes through this relay (desktop; over game.relayNativeUrl)
    std::string relayGame;   // headless: the game's name on the relay (filled from the project)
    u64 steamLobby = 0;     // SteamJoin: lobby id
    bool loopbackOnly = false; // 127.0.0.1 only (same-PC tests, no firewall prompt)
    u32 maxPlayers = 0;     // 0 = game defaults()
    u32 autoStart = 0;      // host: start when this many players gather (headless 0 = maxPlayers)
    bool dedicated = false; // --dedicated (headless host): a server that holds slot 0 without playing; --players counts clients (max 7), --auto-start is the minimum that starts the match
    u32 matchData = 0;      // match setting decided by the game (set by the host and sent to everyone. sandbox: box count, 0 = scene)
    u32 inputDelayMs = 100; // --delay <ms>: fixed if given, otherwise auto adjustment from project settings (this is the initial value)
    u32 inputDelay = 3;     // ticks (set from inputDelayMs and the tick rate after reading the project)
    bool delayGiven = false;
    u64 seed = 0;           // 0 = current time
    u32 physicsThreads = 0; // 0 = auto
    u32 exitTick = 0;       // after running this tick, write FINAL and finish (required for headless unless replaying)
    bool shadow = false;    // shadow simulation
    u32 awayAtTick = 0; // --away-at <tick>[:seconds]: stops there for that long, as a phone app in the background does (tests)
    f32 awaySeconds = 10.0f;
    u32 abortHostTick = 0;  // --abort-host-at: the first successor host quits without announcing the disconnect once past this tick (simulated crash, host migration test)
    u32 desyncTestTick = 0; // --desync-test: perturbs physics slightly at this tick to cause a desync on purpose (desync diagnostics test)
    bool anyBuild = false;  // host: also accept peers on other builds (compiler comparison tests)
    std::string userFolder; // --user-folder: saves, settings and keys are read and written there, not in the player's folder
    u32 localPlayers = 1;   // --local-players: this many play on this PC (split screen; without gamepads they stand still, bots move)
    std::string playerName; // --name: lobby name (rejoining with the same name gets the old slot, reconnect tests)
    f32 netLagMs = 0.0f, netJitterMs = 0.0f, netLossPercent = 0.0f; // network condition simulation (mealkit/net/Conditions.h)
    std::string scenePath, tuningPath;
    std::string hashLogPath, recordInputsPath;
    std::string replayInputsPath; // headless --replay-inputs (hash comparison), windowed --replay (viewing)
    std::string verifyJobPath;    // headless --verify-job: replay one upload from its inputs alone and print one VERIFY line (game/Headless.h)
    u32 verifyMaxTicks = 216000;  // --verify-max-ticks: longer recordings are rejected, not cut (one hour at 60 Hz)
    std::string testPath;         // headless --test: scenario file (game/Scenario.h)
    bool gym = false;             // --gym: headless learning-agent environment on stdin/stdout (game/Gym.h)
    u32 bots = 0;                 // --bots: headless offline match with this many scripted players (game/Headless.h runBots)
    bool vary = false;            // --vary: with --bots, every seed gives the bots another timing and other match start data
    std::string stateTracePath;   // headless --replay-inputs --state-trace <file>: every state value each stateTraceEvery ticks (game/Headless.h)
    u32 stateTraceEvery = 30;     // --state-trace-every: tick interval (the last tick is always written)
    bool finalState = false;      // --final-state: print the numbers of the state at the last tick ("STATE path value")
    bool query = false;           // --query: print one JSON line "QUERY {...}" (tick, hash, state and tuning fields) at the last tick
    std::vector<std::string> queryPaths; // --query-path <path>: only these fields or subtrees (repeatable); none = all
    bool writeKinds = false;      // --write-kinds: write build/editor/kinds.txt and systems.txt (for MkRender) and exit
    bool checkFiles = false;      // --check-files: check game.tuning, its presets, game.compose and the flow table against this build (game/DataCheck.h)
    bool bakeNavMesh = false;     // --bake-navmesh: write assets/navmesh/<scene>.navmesh from the match's static collision and exit
    bool checkNavMesh = false;    // --check-navmesh: exit 2 when that file isn't what --bake-navmesh would write now
    bool updateExpected = false;  // --update-expected: rewrite the scenario's == values with the results
};
using HeadlessOptions = MatchOptions; // old name (defaults of game headless classes)

struct WindowOptions {
    bool vsync = true;
    f64 fpsCap = 0.0;
    f64 fixedFps = 0.0; // --fixed-fps: every frame is 1/n s of game time, however long it took, so two runs draw the same frames (picture tests)
    u32 width = 1280, height = 720;
    bool vsyncGiven = false;  // --vsync given (--benchmark turns vsync off unless it is)
    bool windowGiven = false; // --size/--vsync/--fps given: for this run the command line wins over display items in player settings
    f32 renderScale = 0.0f;   // --render-scale: fixed 3D resolution scale (dynamic resolution off, 0 = per settings)
    int quality = -1;         // --quality: graphics preset level 0 Low, 1 Medium, 2 High (Renderer::setQualityLevel; -1 = per settings)
    bool debugLayer = false;
    bool bot = false;        // local player driven by scripted input (always for headless)
    bool rewindTest = false; // at the end, rewind the recording, rerun it, and print the result
    std::string capturePath;
    u32 captureTick = 0;      // if 0, the last frame of --frames (menu screen capture)
    u32 frames = 0;           // draw this many and finish (out-of-match screen tests, same as the editor's --frames)
    bool touch = false; // --touch: the mouse is a finger, as on a phone (on-screen controls, game/TouchControls.h)
    std::vector<std::pair<u32, std::string>> uiPresses; // --ui-press: press the widget with this name on this frame (screen flow tests)
    std::vector<std::pair<u32, std::string>> playInput; // --play-input: on this frame "x y" (pointer, 1920 x 1080), "click" or a key's name
    bool perfTitle = false;    // --perf-title: window title shows performance numbers in builds without the debug UI (QA, benchmarks)
    bool systemInfo = false;   // print only CPU/GPU info and finish
    bool noFocus = false;      // --no-focus: show the window without activating it and put it behind the others (captures, benchmarks run beside other work)
    bool noMods = false;       // --no-mods: don't mount the packs in the user's mods folder
    bool hidden = false;       // --hidden: never show the window (it still renders and captures; for automated runs)
    bool mute = false;         // mute sound (when opening multiple windows in automated tests)
    bool debugUi = false;      // start with the debug UI (F1) on (dev builds)
    std::string consoleRun; // --console-run <line>: opens the dev console (F2) with this command already run (captures, tests)
    bool openSettings = false; // start with the settings screen open
    std::string language;      // game text language (language in mealkit.project if empty)
    bool gpuCapture = false;   // --gpu-capture: load RenderDoc/PIX and capture the next frame with F11 (dev builds)
    u32 bugReportAt = 0;       // --bug-report-at <frame>: leave a bug report as if F9 were pressed on that frame (automated tests, no note)
    u32 crashAt = 0;           // --crash-at <frame>: crash on purpose on that frame (crash report tests, game/BugReport.h)
    u32 gpuCaptureAt = 0;      // --gpu-capture-at <frame>: capture that frame (automated tests, doesn't open the RenderDoc window)
    f64 benchmarkSeconds = 0.0; // --benchmark [seconds]: benchmark mode if not 0 (mealkit/game/Benchmark.h)
    f64 benchmarkWarmup = 3.0;  // --benchmark-warmup <seconds>: time after match start that is not measured (0: measure from the start, for load hitches)
    std::string benchmarkPath = "benchmark.txt";
    std::string makeModFolder; // --make-mod <folder>: pack a mod folder (game/ModPack.h) and exit
    std::string makeModOut;    // --mod-out <file.pak>: where (default <id>.pak)
    std::string publishMod;    // --publish-mod <file.pak>: upload a mod pack to the Steam Workshop and exit (game/ModPack.h)
    u64 workshopId = 0;        // --workshop-id <n>: update this Workshop item instead of making a new one
    std::string workshopPreview, workshopNote; // --workshop-preview <image>, --workshop-note <text>
    bool workshopPublic = false; // --workshop-public: visible to everyone (default: only the author)
    std::string newModName;    // --new-mod <name>: write a mod folder to start from (game/ModPack.h) and exit
    bool listMods = false;     // --list-mods: what the user's mods folder holds and what became of each (game/ModPack.h), then exit
    std::string extractAsset;  // --extract-asset <path|folder|all>: write the game's own files out of its pack (game/ModPack.h) and exit
    std::string extractTo;     // --extract-to <folder>: where (default ./extracted)
    bool listModdable = false; // --list-moddable: the game's files a mod can replace, then exit
    std::string cookPath; // --cook: write the shipping pack and exit (game/Cook.h)
    bool cookWeb = false; // --cook-web: cook for the browser (smaller audio and textures, game/Cook.h)
    bool cookAndroid = false; // --cook-android: ASTC textures, the project's sound codec for phones (soundCodecAndroid)
    bool cookIos = false; // --cook-ios: ASTC textures
    std::string packPath; // --pack: mount this pack instead of the *.pak next to the exe (play the cooked game in a dev build)
};

// If window is nullptr, headless: window options are accepted and ignored, Steam isn't accepted. false for unknown options/--help.
bool parseGameArgs(int argc, char** argv, MatchOptions& match, WindowOptions* window);
// --help output (name: game name, nullptr for headless)
void printGameUsage(const char* name, bool headless);

} // namespace mealkit::game
