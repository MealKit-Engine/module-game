// Vendored copy of module-game v0.2.108; change it in that repo (tools\module.ps1 update), not here.
#include "mealkit/game/GameOptions.h"

#include "mealkit/game/ProjectSettings.h"

#include "mealkit/core/Modules.h"
#include "mealkit/core/Version.h"
#include "mealkit/platform/Paths.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace mealkit::game {

void printGameUsage(const char* name, bool headless) {
    if (headless) std::printf("MealKit headless (no window, renderer or audio; bot input)\n");
    else std::printf("%s (MealKit %s)\n", name, MEALKIT_VERSION);
    std::printf("Match:\n"
                "  --host [port]          host a match (default: the game's default port, game.defaultPort in mealkit.project)\n"
                "  --join <addr[:port]>   join a host (or, with a relay, a six-digit room code)\n"
                "  --relay <ws://..>      host and join rooms on a relay server (tools/relay.py; default game.relayNativeUrl)\n");
    if (!headless)
        std::printf("  --steam                host a Steam friends-only lobby (invite with I or Shift+Tab)\n"
                    "  --steam-join <lobby>   join a Steam lobby by id (invites from Steam join automatically)\n");
    std::printf("  --local                host on 127.0.0.1 only (same-PC testing)\n"
                "  --players <n>          max players when hosting (default: the game's default, max 8)\n"
                "  --local-players <n>    players on this PC, 1 to 4 (split screen; each further one plays with a gamepad)\n"
                "  --auto-start <n>       host: start when n players are in the lobby, once%s\n"
                "%s"
                "  --match-data <n>       match setting chosen by the host and sent to everyone (the game decides; alias --bodies)\n"
                "  --delay <ms>           fixed input delay in milliseconds (default: automatic from the players' ping, mealkit.project)\n"
                "  --seed <n>             world seed\n"
                "  --name <text>          player name in the lobby (rejoining with the same name takes the old slot)\n"
                "  --threads <n>          physics worker threads (default: auto)\n"
                "  --scene <file>         scene to play (default: scene in mealkit.project)\n"
                "  --tuning <file>        tuning values (default assets/game.tuning)\n"
                "Tests:\n"
                "  --exit-tick <t>        print the state hash after tick t and exit%s\n"
                "  --shadow               run a shadow simulation and compare state hashes every tick\n"
                "  --hash-log <file>      write \"<tick> <hash>\" for every tick\n"
                "  --away-at <t>[:<s>]    headless: stop at tick t for s seconds (10), as a phone app in the background does\n"
                "  --abort-host-at <t>    headless: the first peer that took over as host exits at tick t without closing the session\n"
                "  --desync-test <t>      nudge the physics before tick t to cause a desync (dumps go to build/desync)\n"
                "  --record-inputs <file> save the confirmed inputs and hashes of every tick\n"
                "  --modules              list the engine modules built into this executable, in dependency order\n",
                headless ? " (default: --players)" : "",
                headless ? "  --dedicated            host a dedicated server: it holds slot 0 without playing, --players counts clients (max 7), --auto-start is the minimum\n"
                           "                         that starts the match, one match per process (exits when the last client leaves)\n"
                         : "",
                headless ? " (required unless replaying or --dedicated)" : "");
    if (headless)
        std::printf("  --replay-inputs <file> replay a recorded match and compare every tick hash (no network)\n"
                    "  --verify-job <file>    verify one uploaded recording from its inputs alone: prints one VERIFY line, exit 0 ok, 2 recorded hashes differ,\n"
                    "                         3 rejected (file or content), 1 error; recorded hashes are never trusted (game/Headless.h)\n"
                    "  --verify-max-ticks <n> with --verify-job: reject longer recordings (default 216000)\n"
                    "  --test <file>          run a scenario test (tests/*.scenario) and check state values\n"
                    "  --update-expected      with --test: rewrite the == values in the file with the current results\n"
                    "  --write-kinds          write build/editor/kinds.txt and systems.txt (for MkRender) and exit\n"
                    "  --check-files          check game.tuning, its presets, game.compose and the flow table against this build; exit 1 on errors\n"
                    "  --bake-navmesh         bake the navigation mesh of the start scene (or --scene) into assets/navmesh/<scene>.navmesh and exit\n"
                    "  --check-navmesh        exit 2 when that file isn't what --bake-navmesh would write now (CI)\n"
                    "  --state-trace <file>   with --replay-inputs: write every state value (\"path value\", enums too) every N ticks, to compare a refactor by field name\n"
                    "  --state-trace-every <n> tick interval of --state-trace (default 30; the last tick is always written)\n"
                    "  --final-state          print the state numbers at the last tick (STATE path value)\n"
                    "                         and each finished round (ROUND n ticks t winner side) if the game reports rounds (game/Rounds.h)\n"
                    "  --bots <n>             offline: n scripted players in one match, no session (balance runs; confirmed bot commands are left out)\n"
                    "                         with --final-state also what happened how often (EVENT) and what each player started with (PICK)\n"
                    "  --vary                 with --bots: each --seed gives the bots another timing and other match start data\n"
                    "  --project <folder>     read assets/ and modules/ from this project folder instead of the one the exe was built from\n"
                    "  --query                print one JSON line at the last tick: QUERY {\"tick\",\"hash\",\"state\":{path:text},\"tuning\":{...}} (needs --exit-tick)\n"
                    "  --query-path <path>    with --query: only this field or subtree (repeatable)\n"
                    "  --gym                  learning-agent environment: JSON lines on stdin/stdout (reset/step/close, game/Gym.h)\n");
    std::printf("  --any-build            host: accept peers running a different build (compiler comparison tests)\n"
                "  --net-lag <ms>         add round-trip time to this process's connection (testing)\n"
                "  --net-jitter <ms>      vary each packet's delay by up to this much (testing)\n"
                "  --net-loss <percent>   drop this share of sent and received packets (testing)\n");
    if (headless) {
        std::printf("Window options (--bot, --vsync, --fps, --size, --debug, ...) are accepted and ignored.\n");
        return;
    }
    std::printf("Window:\n"
                "  --vsync <0|1>          vertical sync (default 1)\n"
                "  --fps <n>              frame cap when vsync is off\n"
                "  --fixed-fps <n>        every frame is 1/n s of game time: two runs draw the same frames (picture tests; vsync and background loading off)\n"
                "  --render-scale <s>     fixed 3D resolution scale 0.25-1 (dynamic resolution off)\n"
                "  --quality <0-2>        graphics preset: 0 Low, 1 Medium, 2 High (over the player setting)\n"
                "  --size <w> <h>         window size\n"
                "  --debug                enable the D3D12 debug layer\n"
                "  --gpu-capture          load RenderDoc or PIX if installed; F11 captures the next frame (development builds)\n"
                "  --bot                  drive the local player with scripted input\n"
                "  --rewind-test          record inputs and snapshots, rewind and replay at the exit tick\n"
                "  --capture <png> [tick] save a screenshot after the given tick (no tick: the last of --frames)\n"
                "  --perf-title           show performance numbers in the window title (dev builds always do)\n"
                "  --frames <n>           draw n frames and exit (screens outside a match, e.g. the title)\n"
                "  --ui-press <f:node,..> press the UI widget named node at frame f (screen flow tests)\n"
                "  --touch                the mouse is a finger, as on a phone: tries the on-screen controls (assets/ui/touch.ui)\n"
                "  --play-input <f:do,..> at frame f do `x y` (move the pointer there, on a 1920 x 1080 screen), `click`, or press a key:\n"
                "                         Space, Enter, Escape, Left, Right, Up, Down or one character (a run without a person)\n"
                "  --system-info          print CPU/GPU capabilities and exit (exit code 2 if below minimum spec)\n"
                "  --no-focus             show the window without taking focus, behind other windows (captures, benchmarks)\n"
                "  --no-mods              don't load the packs in the user's mods folder\n"
                "  --hidden               never show the window; it still renders (captures, benchmarks)\n"
                "  --mute                 start with sound off (automated tests)\n"
                "  --debug-ui             start with the debug UI shown (F1, development builds)\n"
                "  --console-run <line>   open the dev console (F2, development builds) with this command already run\n"
                "  --settings             start with the settings screen open\n"
                "  --lang <code>          language of the game text (assets/strings/<code>.txt, default: language in mealkit.project)\n"
                "  --benchmark [seconds]  fixed seed, bot input, vsync off: measure 30 s after a 3 s warm-up, write benchmark.txt, exit\n"
                "  --benchmark-warmup <s> with --benchmark: seconds after match start left out of the measurement (default 3; 0 shows load hitches)\n"
                "  --benchmark-out <txt>  benchmark report path (default benchmark.txt)\n"
                "  --project-set <k> <v>  use this value for a mealkit.project key in this run only (repeatable; game items as game.<key>)\n"
                "  --make-mod <folder>    pack a mod folder (assets/... and mod.info) into <id>.pak and exit; see docs/MODDING.md\n"
                "  --mod-out <file.pak>   with --make-mod: where to write the mod pack\n"
                "  --new-mod <name>       write <name>/mod.info and <name>/assets/ to start a mod from, and exit\n"
                "  --publish-mod <pack>   upload a mod pack (from --make-mod) to the Steam Workshop and exit; needs Steam running (docs/MODDING.md)\n"
                "  --workshop-id <n>      with --publish-mod: update this Workshop item (default: make a new, private one and print its id)\n"
                "  --workshop-preview <f> with --publish-mod: the item's image (PNG/JPG)\n"
                "  --workshop-note <text> with --publish-mod: the change note\n"
                "  --workshop-public      with --publish-mod: visible to everyone, not only the author\n"
                "  --list-mods            list the packs in the mods folder and what became of each (loaded, disabled, skipped), and exit\n"
                "  --list-moddable        list the game's files a mod can replace (simulation files marked), and exit\n"
                "  --extract-asset <path> write the game's own file, a folder of them or `all` out of its pack (to start a mod from), and exit\n"
                "  --extract-to <folder>  with --extract-asset: where to write (default ./extracted)\n"
                "  --cook <out.pak>       cook the assets the game reaches into a pack and exit (development builds; build.bat Export runs it)\n"
                "  --cook-web             with --cook: cook for the browser (ADPCM audio, webHalfTextures at half size)\n"
                "  --cook-android         with --cook: cook for Android (ASTC textures, the sound codec of soundCodecAndroid)\n"
                "  --cook-ios             with --cook: cook for iPhone and iPad (ASTC textures)\n"
                "  --pack <file.pak>      play from this pack instead of the assets folder (default: the .pak next to the exe)\n"
                "  --headless --help      run without a window (headless options, replay)\n");
}

bool parseGameArgs(int argc, char** argv, MatchOptions& o, WindowOptions* window) {
    WindowOptions ignored; // headless: window options are read and discarded
    WindowOptions& w = window ? *window : ignored;
    const bool headless = window == nullptr;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](const char*& out) {
            if (i + 1 >= argc) return false;
            out = argv[++i];
            return true;
        };
        auto hasValue = [&] { return i + 1 < argc && argv[i + 1][0] != '-'; };
        auto u32Of = [](const char* v) { return static_cast<u32>(std::atoi(v)); };
        const char* v = nullptr;
        // ---- Match
        if (a == "--host") {
            o.mode = MatchOptions::Mode::Host;
            if (hasValue()) o.port = static_cast<u16>(std::atoi(argv[++i]));
        } else if (a == "--join" && next(v)) {
            o.mode = MatchOptions::Mode::Join;
            o.joinAddress = v;
        } else if (a == "--steam" && !headless) o.mode = MatchOptions::Mode::SteamHost;
        else if ((a == "--steam-join" || a == "+connect_lobby") && !headless && next(v)) { // +connect_lobby: accepting a Steam invite
            o.mode = MatchOptions::Mode::SteamJoin;
            o.steamLobby = std::strtoull(v, nullptr, 10);
        } else if (a == "--relay" && next(v)) o.relayUrl = v;
        else if (a == "--local") o.loopbackOnly = true;
        else if (a == "--players" && next(v)) o.maxPlayers = u32Of(v);
        else if (a == "--local-players" && next(v)) o.localPlayers = u32Of(v);
        else if (a == "--auto-start" && next(v)) o.autoStart = u32Of(v);
        else if (a == "--dedicated" && headless) o.dedicated = true, o.mode = MatchOptions::Mode::Host;
        else if ((a == "--match-data" || a == "--bodies") && next(v)) o.matchData = u32Of(v);
        else if (a == "--delay" && next(v)) o.inputDelayMs = u32Of(v), o.delayGiven = true;
        else if (a == "--seed" && next(v)) o.seed = std::strtoull(v, nullptr, 10);
        else if (a == "--name" && next(v)) o.playerName = v;
        else if (a == "--threads" && next(v)) o.physicsThreads = u32Of(v);
        else if (a == "--scene" && next(v)) o.scenePath = v;
        else if (a == "--tuning" && next(v)) o.tuningPath = v;
        else if (a == "--exit-tick" && next(v)) o.exitTick = u32Of(v);
        else if (a == "--shadow") o.shadow = true;
        else if (a == "--away-at" && next(v)) {
            const std::string text = v;
            const size_t colon = text.find(':');
            o.awayAtTick = u32Of(text.substr(0, colon).c_str());
            if (colon != std::string::npos) o.awaySeconds = std::strtof(text.c_str() + colon + 1, nullptr);
        }
        else if (a == "--abort-host-at" && next(v)) o.abortHostTick = u32Of(v);
        else if (a == "--desync-test" && next(v)) o.desyncTestTick = u32Of(v);
        else if (a == "--hash-log" && next(v)) o.hashLogPath = v;
        else if (a == "--record-inputs" && next(v)) o.recordInputsPath = v;
        else if (a == "--replay-inputs" && headless && next(v)) o.replayInputsPath = v;
        else if (a == "--verify-job" && headless && next(v)) o.verifyJobPath = v;
        else if (a == "--verify-max-ticks" && headless && next(v)) o.verifyMaxTicks = u32Of(v);
        else if (a == "--replay" && !headless && next(v)) o.replayInputsPath = v;
        else if (a == "--test" && headless && next(v)) o.testPath = v;
        else if (a == "--update-expected" && headless) o.updateExpected = true;
        else if (a == "--write-kinds" && headless) o.writeKinds = true;
        else if (a == "--check-files" && headless) o.checkFiles = true;
        else if (a == "--bake-navmesh" && headless) o.bakeNavMesh = true;
        else if (a == "--check-navmesh" && headless) o.checkNavMesh = true;
        else if (a == "--state-trace" && headless && next(v)) o.stateTracePath = v;
        else if (a == "--state-trace-every" && headless && next(v)) o.stateTraceEvery = u32Of(v) ? u32Of(v) : 1u;
        else if (a == "--final-state" && headless) o.finalState = true;
        else if (a == "--query" && headless) o.query = true;
        else if (a == "--query-path" && headless && next(v)) o.queryPaths.push_back(v);
        else if (a == "--gym" && headless) o.gym = true;
        else if (a == "--bots" && headless && next(v)) o.bots = u32Of(v);
        else if (a == "--vary" && headless) o.vary = true;
        else if (a == "--project" && headless && next(v)) setProjectRoot(v);
        else if (a == "--any-build") o.anyBuild = true;
        else if (a == "--user-folder" && !headless && next(v)) o.userFolder = v;
        else if (a == "--net-lag" && next(v)) o.netLagMs = static_cast<f32>(std::atof(v));
        else if (a == "--net-jitter" && next(v)) o.netJitterMs = static_cast<f32>(std::atof(v));
        else if (a == "--net-loss" && next(v)) o.netLossPercent = static_cast<f32>(std::atof(v));
        // ---- Window
        else if (a == "--headless") continue; // the shipping exe's main already split it off
        else if (a == "--vsync" && next(v)) w.vsync = std::atoi(v) != 0, w.vsyncGiven = w.windowGiven = true;
        else if (a == "--render-scale" && next(v)) w.renderScale = static_cast<f32>(std::atof(v));
        else if (a == "--quality" && next(v)) w.quality = std::clamp(std::atoi(v), 0, 2);
        else if (a == "--fps" && next(v)) w.fpsCap = std::atof(v), w.windowGiven = true;
        else if (a == "--fixed-fps" && next(v)) {
            w.fixedFps = std::clamp(std::atof(v), 0.0, 1000.0);
            if (!w.vsyncGiven) w.vsync = false;
            w.windowGiven = true;
        } else if (a == "--size" && i + 2 < argc) {
            w.windowGiven = true;
            w.width = u32Of(argv[++i]);
            w.height = u32Of(argv[++i]);
        } else if (a == "--debug") w.debugLayer = true;
        else if (a == "--bot") w.bot = true;
        else if (a == "--perf-title") w.perfTitle = true;
        else if (a == "--rewind-test") w.rewindTest = true;
        else if (a == "--capture" && i + 1 < argc) { // <png> [tick]
            w.capturePath = argv[++i];
            if (i + 1 < argc && argv[i + 1][0] != '-') w.captureTick = u32Of(argv[++i]);
        } else if (a == "--frames" && next(v)) w.frames = u32Of(v);
        else if ((a == "--ui-press" || a == "--play-input") && next(v)) { // "frame:node,frame:node"
            auto& entries = a == "--ui-press" ? w.uiPresses : w.playInput;
            const std::string list = v;
            size_t at = 0;
            while (at < list.size()) {
                size_t end = list.find(',', at);
                if (end == std::string::npos) end = list.size();
                const std::string item = list.substr(at, end - at);
                const size_t colon = item.find(':');
                if (colon != std::string::npos)
                    entries.emplace_back(u32Of(item.substr(0, colon).c_str()), item.substr(colon + 1));
                at = end + 1;
            }
        }
        else if (a == "--system-info") w.systemInfo = true;
        else if (a == "--touch") w.touch = true;
        else if (a == "--no-focus") w.noFocus = true;
        else if (a == "--hidden") w.hidden = true;
        else if (a == "--mute") w.mute = true;
        else if (a == "--debug-ui") w.debugUi = true;
        else if (a == "--console-run" && next(v)) w.consoleRun = v;
        else if (a == "--settings") w.openSettings = true;
        else if (a == "--lang" && next(v)) w.language = v;
        else if (a == "--gpu-capture") w.gpuCapture = true;
        else if (a == "--bug-report-at" && next(v)) w.bugReportAt = u32Of(v);
        else if (a == "--crash-at" && next(v)) w.crashAt = u32Of(v);
        else if (a == "--gpu-capture-at" && next(v)) w.gpuCapture = true, w.gpuCaptureAt = u32Of(v);
        else if (a == "--no-mods") w.noMods = true;
        else if (a == "--benchmark") { // [seconds]
            w.benchmarkSeconds = 30.0;
            if (i + 1 < argc && argv[i + 1][0] != '-') w.benchmarkSeconds = std::max(1.0, std::atof(argv[++i]));
        } else if (a == "--benchmark-warmup" && next(v)) w.benchmarkWarmup = std::max(0.0, std::atof(v));
        else if (a == "--benchmark-out" && next(v)) w.benchmarkPath = v;
        else if (a == "--project-set" && i + 2 < argc) addProjectOverride(argv[i + 1], argv[i + 2]), i += 2;
        else if (a == "--make-mod" && next(v)) w.makeModFolder = v;
        else if (a == "--mod-out" && next(v)) w.makeModOut = v;
        else if (a == "--publish-mod" && next(v)) w.publishMod = v;
        else if (a == "--workshop-id" && next(v)) w.workshopId = std::strtoull(v, nullptr, 10);
        else if (a == "--workshop-preview" && next(v)) w.workshopPreview = v;
        else if (a == "--workshop-note" && next(v)) w.workshopNote = v;
        else if (a == "--workshop-public") w.workshopPublic = true;
        else if (a == "--new-mod" && next(v)) w.newModName = v;
        else if (a == "--list-mods") w.listMods = true;
        else if (a == "--list-moddable") w.listModdable = true;
        else if (a == "--extract-asset" && next(v)) w.extractAsset = v;
        else if (a == "--extract-to" && next(v)) w.extractTo = v;
        else if (a == "--cook" && next(v)) w.cookPath = v;
        else if (a == "--cook-web") w.cookWeb = true;
        else if (a == "--cook-android") w.cookAndroid = true;
        else if (a == "--cook-ios") w.cookIos = true;
        else if (a == "--pack" && next(v)) w.packPath = v;
        else if (a == "--modules") { // engine modules in this build (core/Modules.h), then exit
            logEngineModules();
            std::exit(0);
        } else if (a == "--help" || a == "-h") return false;
        else {
            std::printf("Unknown option: %s\n", a.c_str());
            return false;
        }
    }
#if defined(MEALKIT_DEBUG)
    w.debugLayer = true;
#endif
    return true;
}

} // namespace mealkit::game
