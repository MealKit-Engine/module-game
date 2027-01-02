// Vendored copy of module-game v0.2.108; change it in that repo (tools\module.ps1 update), not here.
// main of the shipping exe (mealkit/game/GameMain.h). The game's app/main.cpp calls it via MEALKIT_GAME_MAIN.
//
//   <game>.exe                         games with menus start at the title (GameInstance::menus), otherwise solo play
//   <game>.exe --host [port]           create a room (starts at the lobby. Games without menus start with Enter)
//   <game>.exe --join 127.0.0.1[:port] join
//   <game>.exe --scene my.scene        play a different scene (all players must have the same file)
//   <game>.exe --headless ...          simulation only without a window (the game's app/Headless.cpp, same as <game>_headless.exe)
//
// The start scene comes from mealkit.project; default port/player count from the game headless class's defaults() (usually game.* items in mealkit.project).
// Engine keys: V vsync, F12 screenshot, F1 debug UI (dev builds), Esc quit (games without menus only), I invite friends (online lobby)

#include "mealkit/game/GameMain.h"

#include "mealkit/asset/ModelCache.h"
#include "mealkit/game/EffectWorld.h"
#include "mealkit/render/ModelDraw.h"
#if MEALKIT_DEBUG_UI
#include "mealkit/debug/DebugDrawRender.h"
#endif
#if MEALKIT_HAS_AUDIO
#include "mealkit/audio/Audio.h"
#endif
#include "mealkit/core/Clock.h"
#include "mealkit/core/Log.h"
#include "mealkit/core/Memory.h"
#include "mealkit/core/Profile.h"
#include "mealkit/core/Version.h"
#include "mealkit/platform/Pack.h"
#include "mealkit/feedback/Feedback.h"
#include "mealkit/game/Benchmark.h"
#include "mealkit/game/BugReport.h"
#include "mealkit/game/Cook.h"
#include "mealkit/game/ModPack.h"
#include "mealkit/game/DevCommands.h"
#include "mealkit/game/FrameStats.h"
#include "mealkit/game/DesyncDump.h"
#include "mealkit/game/Frontend.h"
#include "mealkit/game/Views.h"
#include "mealkit/game/GameData.h"
#include "mealkit/game/GameOptions.h"
#include "mealkit/game/InputRecord.h"
#include "mealkit/game/MatchService.h"
#include "mealkit/game/ProjectSettings.h"
#include "mealkit/game/RenderStyle.h"
#include "mealkit/live/Server.h"
#include "mealkit/session/Session.h"
#include "mealkit/platform/Socket.h"
#if MEALKIT_HAS_NET
#include "mealkit/online/Online.h"
#include "mealkit/online/Workshop.h"
#include "mealkit/platform/WebSocket.h"
#endif
#include "mealkit/platform/Paths.h"
#include "mealkit/platform/Process.h"
#include "mealkit/platform/System.h"
#include "mealkit/platform/Window.h"
#include "mealkit/render/DrawList.h"
#include "mealkit/rhi/GpuCapture.h"
#include "mealkit/render/Renderer.h"
#include "mealkit/render/SceneDecals.h"
#include "mealkit/render/SceneWater.h"
#include "mealkit/render/Sprites.h"
#include "mealkit/scene/Scene.h"

#if MEALKIT_DEBUG_UI
#include "mealkit/core/AllocCount.h"
#include "mealkit/debug/ImGuiLayer.h"

#include <functional>
#include <imgui.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <ctime>
#include <string>
#include <utility>

namespace mealkit::game {
namespace {
// Window::setSuspendHandler (engine 0.9.129 on)
template <class SomeWindow, class Handler>
void onSuspend(SomeWindow& window, Handler&& handler) {
    if constexpr (requires { window.setSuspendHandler(handler); }) window.setSuspendHandler(handler);
}


// Prints min-spec hardware measurement results in a shape that's easy to copy into the CHANGELOG.
int printSystemInfo() {
    std::printf("CPU: %s\n", cpuName().c_str());
    render::GpuInfo gpu;
    std::string error;
    if (!render::queryGpu(gpu, &error)) {
        std::printf("GPU: none (%s)\n", error.c_str());
        return 2;
    }
    std::printf("Graphics API: %s (Feature level, Shader Model and binding tier are Direct3D 12 only)\n", gpu.api.c_str());
    std::printf("GPU: %s (vendor 0x%04X, device 0x%04X)\n"
                "Driver: %s\n"
                "Memory: %llu MB dedicated, %llu MB shared, %s\n"
                "Feature level: %u_%u\n"
                "Shader Model: %u.%u\n"
                "Resource binding tier: %u\n"
                "Wave lanes: %u-%u\n"
                "Mesh shader tier: %u\n",
                gpu.adapter.c_str(), gpu.vendorId, gpu.deviceId,
                gpu.driverVersion.empty() ? "unknown" : gpu.driverVersion.c_str(),
                static_cast<unsigned long long>(gpu.dedicatedVideoMemory >> 20),
                static_cast<unsigned long long>(gpu.sharedSystemMemory >> 20), gpu.uma ? "UMA" : "discrete",
                gpu.featureLevel >> 12, (gpu.featureLevel >> 8) & 0xF, gpu.shaderModel >> 4, gpu.shaderModel & 0xF,
                gpu.resourceBindingTier, gpu.waveLaneCountMin, gpu.waveLaneCountMax, gpu.meshShaderTier);
    const std::string below = render::gpuMinimumError(gpu);
    std::printf("Minimum spec: %s\n", below.empty() ? "OK" : below.c_str());
    return below.empty() ? 0 : 2;
}

// When --benchmark finishes: the report file and the BENCHMARK line read by automated tests
bool writeBenchmark(const Benchmark& bench, const ProjectSettings& project, const GameMainSpec& spec,
                    const render::Renderer& renderer, const MatchOptions& match, const std::string& path, f64 loadSeconds) {
    BenchmarkInfo info;
    info.game = project.name.empty() ? spec.module->name : project.name;
    info.gameVersion = spec.build.gameVersion;
    info.commit = spec.build.commit;
    char sim[24];
    std::snprintf(sim, sizeof(sim), "%016llx", static_cast<unsigned long long>(spec.build.simVersion));
    info.simVersion = sim;
    info.determinismGroup = session::determinismGroup();
    info.cpu = cpuName();
    info.gpu = renderer.gpu();
    info.width = renderer.width();
    info.height = renderer.height();
    info.vsync = renderer.vsync();
    info.seed = match.seed;
    info.loadSeconds = loadSeconds;
    info.lightsSubmitted = renderer.lightStats().submitted;
    info.lightsUsed = renderer.lightStats().used;
    info.lightClusters = renderer.forwardPlusActive();
    info.scene = match.scenePath.empty() ? project.scene : match.scenePath;
    // In render::GpuPass order, then the spare slot
    const f32 budgets[] = {project.gpuBudgetOpaqueMs, project.gpuBudgetShadowMs,    project.gpuBudgetPostMs, project.gpuBudgetVfxMs,
                           project.gpuBudgetUiMs,     project.gpuBudgetLightCullMs, project.gpuBudgetSpareMs};
    static_assert(std::size(budgets) == std::size(info.gpuBudgetMs), "one budget per GPU pass + spare");
    std::copy(std::begin(budgets), std::end(budgets), std::begin(info.gpuBudgetMs));

    const BenchmarkResult result = bench.result();
    const std::string text = Benchmark::report(info, result);
    std::printf("%s\n", Benchmark::summaryLine(result, loadSeconds).c_str());
    std::fflush(stdout);
    if (!writeTextFile(path, text)) {
        MEALKIT_ERROR("Cannot write the benchmark report: %s", path.c_str());
        return false;
    }
    if (!writeTextFile(path + ".frames", bench.framesText())) MEALKIT_WARN("Cannot write the frame times: %s.frames", path.c_str());
#if MEALKIT_HAS_ZONE_TIMING
    if (const std::string zones = bench.zonesText(&profile::zoneName); !zones.empty() && !writeTextFile(path + ".zones", zones))
        MEALKIT_WARN("Cannot write the zone times: %s.zones", path.c_str());
#endif
    MEALKIT_INFO("Benchmark report: %s", path.c_str());
    return true;
}

// --play-input: puts this frame's scripted entries into the input as if the devices had sent them. A press lasts three frames
void playInput(Window& window, const std::vector<std::pair<u32, std::string>>& script, u32 frame) {
    static const std::pair<const char*, u8> kNames[] = {{"Space", key::Space}, {"Enter", key::Enter}, {"Escape", key::Escape},
                                                        {"Left", key::Left},   {"Right", key::Right}, {"Up", key::Up},       {"Down", key::Down}};
    Input& input = window.input();
    for (const auto& [at, what] : script) {
        const bool down = at == frame;
        if (!down && at + 3 != frame) continue;
        f32 x = 0.0f, y = 0.0f;
        const auto named = std::find_if(std::begin(kNames), std::end(kNames), [&](const auto& n) { return what == n.first; });
        if (what == "click") input.setMouse(MouseButton::Left, down);
        else if (named != std::end(kNames)) input.setKey(named->second, down);
        else if (what.size() == 1) input.setKey(static_cast<u8>(std::toupper(static_cast<unsigned char>(what[0]))), down);
        else if (std::sscanf(what.c_str(), "%f %f", &x, &y) == 2) {
            if (down) input.setMousePosition(x * static_cast<f32>(window.width()) / 1920.0f, y * static_cast<f32>(window.height()) / 1080.0f);
        } else if (down) MEALKIT_WARN("--play-input: '%s' at frame %u is not a position, click or a key", what.c_str(), at);
    }
}

// When --exit-tick is reached: writes the lines read by automated tests (FINAL, SHADOW, REWIND) and returns the exit code
int reportFinish(GameInstance& game, const session::Session& session, const MatchOptions& match,
                 const WindowOptions& win) {
    std::printf("FINAL tick=%u hash=%016llx desync=%d\n", game.nextTick() - 1,
                static_cast<unsigned long long>(game.stateHash()), session.desynced() ? 1 : 0);
    int exitCode = session.desynced() ? 2 : 0;
    if (SimDebug* debug = game.debug(); debug && (match.shadow || win.rewindTest)) {
        if (match.shadow) {
            const ShadowStatus& shadow = debug->shadow();
            std::printf("SHADOW %s tick=%u\n", shadow.desynced ? "DESYNC" : "ok", shadow.tick);
            if (shadow.desynced) exitCode = 5;
        }
        if (win.rewindTest) { // rewinds the whole recorded range bit by bit, reruns, returns to the present, and checks the hashes match
            const u64 liveHash = game.stateHash();
            debug->setPaused(true);
            const Timeline t = debug->timeline();
            for (u32 tick = t.first; tick < t.live; tick += 37) debug->seek(tick);
            debug->setPaused(false);
            const bool ok = debug->replayError().empty() && game.stateHash() == liveHash;
            std::printf("REWIND %s ticks=%u..%u memory=%.1fMB %s\n", ok ? "ok" : "FAIL", t.first, t.live,
                        static_cast<f64>(t.memoryBytes) / (1024.0 * 1024.0), debug->replayError().c_str());
            if (!ok) exitCode = 4;
        }
    }
    std::fflush(stdout);
    return exitCode;
}

// Status written in the window title when no match is in progress (title.* keys in the game string table). Empty string if in progress or in a menu
std::string lobbyStatus(const MatchService& match, const loc::Strings& strings) {
    const session::Session& session = match.session();
    const auto num = [](u32 v) { return std::to_string(v); };
    switch (match.phase()) {
    case MatchPhase::Opening:
#if MEALKIT_HAS_NET
        if (match.usesRelay() || online::Service::lobbyCodes()) return strings.format("title.connecting", {{"count", num(0)}});
        return strings.get(match.config().online && match.config().online->lobbyState() == online::LobbyState::Creating
                               ? "title.steamCreating"
                               : "title.steamJoining");
#else
        return {};
#endif
    case MatchPhase::Connecting: return strings.format("title.connecting", {{"count", num(session.lobbyPlayerCount())}});
    case MatchPhase::Lobby:
        if (session.isOffline()) return {};
        {
            const std::string code = match.roomCode() ? " #" + std::to_string(match.roomCode()) : std::string();
            if (session.isHost())
                return strings.format(match.hasInviteWindow() ? "title.lobbyHostSteam" : "title.lobbyHost",
                                      {{"count", num(session.lobbyPlayerCount())}, {"max", num(session.maxPlayers())}}) + code;
            return strings.format("title.waiting", {{"count", num(session.lobbyPlayerCount())}}) + code;
        }
    case MatchPhase::Ended: return strings.format("title.ended", {{"reason", match.error()}});
    default: return {};
    }
}

#if MEALKIT_HAS_NET
// The relay server (net/Relay.h): a browser uses game.relayUrl (a page from this computer: a relay on this computer),
// desktop builds --relay or game.relayNativeUrl
std::string relayAddress(const MatchOptions& options, const ProjectSettings& settings) {
#ifdef __EMSCRIPTEN__
    (void)options;
    if (!settings.relayUrl.empty()) return settings.relayUrl;
    return net::pageIsLocal() ? "ws://127.0.0.1:27020" : std::string();
#else
    return options.relayUrl.empty() ? settings.relayNativeUrl : options.relayUrl;
#endif
}
#endif

} // namespace

void printBuildStamp() {
    std::string stamp;
    if (readTextFile(executableDirectory() + "/build.txt", stamp)) std::printf("\nThis build (build.txt):\n%s", stamp.c_str());
}

// Mounts files sorted by manifest order then id. The game's own packs must work (fatal); a mod that doesn't (bad manifest, needs a newer engine,
// an id already mounted, can't be read) is skipped with a warning
void mountSortedPacks(const std::vector<std::string>& files, bool isMod, const std::vector<std::string>& disabled = {}) {
    std::vector<std::pair<PackManifest, std::string>> sorted;
    for (const std::string& f : files) {
        PackManifest m;
        std::string error;
        if (readPackManifest(f, m, error)) sorted.emplace_back(std::move(m), f);
        else if (isMod) {
            MEALKIT_WARN("Mod skipped: %s", error.c_str());
            ModStatus st;
            st.file = f;
            st.id = f.substr(f.find_last_of('/') + 1);
            st.reason = error;
            modStatuses().push_back(std::move(st));
        } else MEALKIT_FATAL("Cannot read the game data: %s", error.c_str());
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first.order != b.first.order ? a.first.order < b.first.order : a.first.id < b.first.id; });
    if (isMod) { // switched-off mods drop out, then the dependencies (needs) decide what mounts and in what order
        const auto skipListed = [&](const PackManifest& m, const std::string& file, bool off, const std::string& why) {
            ModStatus st;
            st.file = file;
            st.id = m.id;
            st.version = m.version;
            st.title = m.title;
            st.order = m.order;
            st.disabled = off;
            st.reason = why;
            if (!off) MEALKIT_WARN("Mod skipped: %s: %s", m.id.c_str(), why.c_str());
            modStatuses().push_back(std::move(st));
        };
        std::vector<ModCandidate> candidates;
        for (auto& [m, file] : sorted) {
            if (std::find(disabled.begin(), disabled.end(), m.id) != disabled.end()) {
                MEALKIT_INFO("Mod disabled: %s (listed in mods/disabled.txt)", m.id.c_str());
                skipListed(m, file, true, "listed in mods/disabled.txt");
            } else candidates.push_back({m, file});
        }
        const ModPlan plan = planMods(candidates, mountedPackManifests(), disabled);
        for (const ModRejected& r : plan.rejected) skipListed(r.mod.manifest, r.mod.file, false, r.reason);
        sorted.clear();
        for (const ModCandidate& c : plan.order) sorted.emplace_back(c.manifest, c.file);
    }
    for (const auto& [m, file] : sorted) {
        ModStatus st;
        if (isMod) {
            st.file = file;
            st.id = m.id;
            st.version = m.version;
            st.title = m.title;
            st.order = m.order;
        }
        const auto skip = [&](const std::string& why) {
            MEALKIT_WARN("Mod skipped: %s", why.c_str());
            st.reason = why;
            modStatuses().push_back(st);
        };
        bool duplicate = false;
        for (const PackManifest& mounted : mountedPackManifests()) duplicate = duplicate || mounted.id == m.id;
        if (duplicate && isMod) {
            skip(file + " has the id " + m.id + " of a pack already mounted");
            continue;
        }
        std::string error;
        if (mountPack(file, error, isMod ? "assets/" : "")) {
            MEALKIT_INFO("Pack: %s (id %s %s, order %d, content %016llx)", file.c_str(), m.id.c_str(), m.version.c_str(), m.order,
                         static_cast<unsigned long long>(mountedPackHash()));
            if (isMod) {
                st.mounted = true;
                modStatuses().push_back(st);
            }
        } else if (isMod) skip(error);
        else MEALKIT_FATAL("Cannot read the game data: %s", error.c_str());
    }
}

static std::string g_modsFolder; // the mods folder in use, empty when none is read

void mountGamePacks(const std::string& explicitPack, bool mods, bool workshop) {
    modStatuses().clear();
    g_modsFolder.clear();
    std::vector<std::string> packs;
    if (!explicitPack.empty()) packs.push_back(explicitPack);
    else
        for (const std::string& f : listFiles(executableDirectory(), ".pak")) packs.push_back(executableDirectory() + "/" + f);
    mountSortedPacks(packs, false);
    const size_t gamePacks = mountedPackManifests().size();
    describeMods(gamePacks); // also tells --list-moddable which packs are the game's
    if (!mods || !packsMounted()) return; // a dev folder has no pack: its assets come from the disk, and a mod pack would take over the root
    ProjectFile project;
    const std::string projectFile = findAsset(kProjectFileName);
    if (projectFile.empty() || !loadProjectFile(projectFile, project) || !project.settings.modsFolder) return;
    const std::string dir = userFolder(project.settings) + "/mods";
    g_modsFolder = dir;
    std::vector<std::string> files;
    for (const std::string& f : listFiles(dir, ".pak")) files.push_back(dir + "/" + f);
    std::map<std::string, u64> workshopFiles; // pack file -> Workshop item
    std::vector<ModStatus> notReady;          // subscribed items that haven't arrived
#if MEALKIT_HAS_NET
    if (workshop && project.settings.workshopMods) {
        for (const online::WorkshopItem& item : online::workshopSubscribed()) {
            const std::string name = item.title.empty() ? "item " + std::to_string(item.id) : item.title;
            if (item.state != online::WorkshopState::Installed) {
                MEALKIT_INFO("Workshop: %s is %s; it mounts on the next start", name.c_str(),
                             item.state == online::WorkshopState::Downloading ? "still downloading" : "waiting for its update");
                ModStatus st;
                st.id = "workshop-" + std::to_string(item.id);
                st.title = item.title;
                st.source = "workshop";
                st.workshopId = item.id;
                st.reason = item.state == online::WorkshopState::Downloading ? "Workshop item is still downloading (it mounts on the next start)"
                                                                              : "Workshop item is waiting for its update (it mounts on the next start)";
                notReady.push_back(std::move(st));
                continue;
            }
            const std::vector<std::string> packs = listFiles(item.folder, ".pak");
            if (packs.empty()) MEALKIT_WARN("Workshop: %s has no .pak in %s (a mod is uploaded with --publish-mod)", name.c_str(), item.folder.c_str());
            for (const std::string& f : packs) {
                files.push_back(item.folder + "/" + f);
                workshopFiles[item.folder + "/" + f] = item.id;
            }
        }
    }
#else
    (void)workshop;
#endif
    if (!files.empty()) mountSortedPacks(files, true, readDisabledMods(dir));
    for (ModStatus& st : modStatuses())
        if (const auto it = workshopFiles.find(st.file); it != workshopFiles.end()) {
            st.source = "workshop";
            st.workshopId = it->second;
        }
    for (ModStatus& st : notReady) modStatuses().push_back(std::move(st));
    describeMods(gamePacks);
}

int runGame(int argc, char** argv, const GameMainSpec& spec) {
    useBuildProjectDirectory(spec.build);
    MatchOptions opt;
    WindowOptions win;
    if (!parseGameArgs(argc, argv, opt, &win)) {
        printGameUsage(spec.module->name, false);
        printBuildStamp();
        return 1;
    }
    if (!win.makeModFolder.empty()) return runMakeMod(win.makeModFolder, win.makeModOut);
    if (!win.newModName.empty()) return runNewMod(win.newModName);
    if (!win.publishMod.empty()) return runPublishMod({win.publishMod, win.workshopId, win.workshopPreview, win.workshopNote, win.workshopPublic});
    if (!win.cookPath.empty()) return cookGame(win.cookPath, win.cookWeb ? CookTarget::Web : win.cookAndroid ? CookTarget::Android : win.cookIos ? CookTarget::Ios : CookTarget::Desktop) ? 0 : 1;
    if (std::string error; win.packPath.empty() && !downloadGamePack(spec.module->name, error))
        MEALKIT_FATAL("Cannot download the game data: %s", error.c_str()); // browser only
    // An extraction wants the game's own version of a file. Automated runs (tests, captures, benchmarks) don't log into Steam for the Workshop
    const bool automatedRun = opt.exitTick > 0 || win.frames > 0 || win.benchmarkSeconds > 0.0;
    mountGamePacks(win.packPath, !win.noMods && win.extractAsset.empty(), !automatedRun || win.listMods);
    if (!win.extractAsset.empty()) return runExtractAsset(win.extractAsset, win.extractTo);
    if (win.listMods) return runListMods(g_modsFolder);
    if (win.listModdable) return runListModdable();
    if (win.systemInfo) return printSystemInfo();
    if (win.benchmarkSeconds > 0.0) { // benchmark: the same match every time (fixed seed + bots), no display sync, no sound
        if (opt.mode != MatchOptions::Mode::Offline) {
            std::printf("--benchmark runs offline only (no --host/--join)\n");
            return 1;
        }
        win.bot = true;
        win.mute = true;
        if (!win.vsyncGiven) win.vsync = false;
        if (opt.seed == 0) opt.seed = 1;
    }
    return runGame(std::move(opt), win, spec);
}

int runGame(MatchOptions opt, const WindowOptions& win, const GameMainSpec& spec, const GameRunOptions& run) {
    const GameModule& module = *spec.module;
    const bool benchmark = win.benchmarkSeconds > 0.0;
    const bool automated = opt.exitTick > 0 || win.frames > 0 || benchmark;
    if (automated) log::setDialogs(false);

    MEALKIT_INFO("CPU: %s", cpuName().c_str()); // for recording determinism on other PCs
    MEALKIT_INFO("Build: version %s, commit %s, simulation %016llx, %s", spec.build.gameVersion, spec.build.commit,
                 static_cast<unsigned long long>(spec.build.simVersion), session::determinismGroup());
    Window window;
    if (!window.create({run.title.empty() ? module.name : run.title.c_str(), win.width, win.height, run.captionColor,
                        win.hidden ? WindowShow::Hidden : win.noFocus ? WindowShow::NoFocus : WindowShow::Normal}))
        return 1;

    render::Renderer renderer;
    // Pipeline cache in the per-game user data folder (project settings aren't loaded yet; the module name is the game's)
    bool rendererReady = false;
    window.whileAnswering([&] {
        rendererReady = renderer.init({window.nativeHandle(), window.width(), window.height(), win.vsync, win.debugLayer, win.gpuCapture,
                                       userDataDirectory() + "/" + module.name + "/cache"});
    });
    if (!rendererReady)
        MEALKIT_FATAL("Renderer initialization failed.\n%s", renderer.initError());
    asset::ModelCache models;
    render::ModelUploader modelUploader(renderer);
    models.setGpu(&modelUploader);

    // Match data (same function as headless/editor play): project settings (next to the exe for shipping, the project folder's mealkit.project during development),
    // scene, tuning, content hash. The executable + this hash must match to connect
    MatchData data;
    MatchDataOptions dataOptions;
    dataOptions.scenePath = opt.scenePath;
    dataOptions.tuningPath = opt.tuningPath;
    dataOptions.project = run.project;
    if (!loadMatchData(gameTypes(module), dataOptions, models, data))
        MEALKIT_FATAL("Cannot load the match data (see log)");
    const ProjectFile& project = data.project;
    const bool background = win.fixedFps == 0.0; // a picture test doesn't show what hasn't arrived yet
    models.setStreaming(project.settings.modelStreaming && background);
    RenderStyleState renderStyle;
    applyRenderStyle(project.settings, renderer, renderStyle); // lighting model/toon ramp (renderer.init already built the pipelines)
    if (spec.defaults && data.gameProject.data()) spec.defaults(opt, data.gameProject.data()); // same defaults as headless (port/player count)
    opt.inputDelay = msToTicks(opt.inputDelayMs); // after the tick rate (project setting) is known
    const scene::Scene& scene = data.scene;

#if MEALKIT_LIVE
    // Live connection (contract between tools, mealkit/live/Server.h): dev builds only. Connection info is in the project's build/live/game-<pid>.json
    live::Server liveServer;
    {
        live::ServerConfig c;
        c.kind = "game";
        const std::string projectFile = findAsset(kProjectFileName);
        c.projectDir = projectFile.empty() ? std::string() : parentDirectory(projectFile);
        c.projectName = project.settings.name.empty() ? module.name : project.settings.name;
        liveServer.start(c);
        liveServer.addTopic("stats"); // game::FrameStats::json, every report period
    }
#endif

#if MEALKIT_HAS_NET
    // Online services (Steam/EOS): if included in the build, logs in at startup (menu [Play online], accepting friend invites). Only a start that
    // goes straight into an online room waits for it: else a PC without internet would show nothing for seconds (EOS goes on in MatchService::update)
    const bool steamAsked = opt.mode == MatchOptions::Mode::SteamHost || opt.mode == MatchOptions::Mode::SteamJoin;
    online::Service online;
    const ServiceScope<online::Service> onlineScope{online}; // view and app code: achievements, stats, leaderboards
    bool onlineStarted = false;
    if (online::Service::backend() != online::Backend::None && (!automated || steamAsked) && run.onlineService) {
        online.init(steamAsked ? 15.0 : 0.0);
        onlineStarted = true;
    }
    if (steamAsked && !online.available())
        MEALKIT_FATAL("The online backend (%s) is not available. Steam: run the Steam client. EOS: check the internet "
                      "connection. Without an SDK the build has no backend (see " MEALKIT_DOCS_URL
                      "manual/multiplayer.html#steamworks).",
                      online::Service::backendName());

#endif
    // The session lives inside MatchService. The game's screen flow (menus) opens and joins rooms with the same functions
    MatchService matches;
    {
        MatchServiceConfig c;
        c.contentHash = data.contentHash;
        c.acceptOtherBuilds = opt.anyBuild;
        c.sameInputOnly = !project.settings.mixInputKinds;
        c.encrypt = project.settings.netEncrypt;
        c.playerName = opt.playerName;
        c.gameName = project.settings.name.empty() ? module.name : project.settings.name;
        c.defaultPort = opt.port;
        c.defaultMaxPlayers = opt.maxPlayers;
        c.inputDelay = opt.inputDelay;
        c.loopbackOnly = opt.loopbackOnly;
        c.seed = opt.seed;
#if MEALKIT_HAS_NET
        c.conditions = {opt.netLagMs, opt.netJitterMs, opt.netLossPercent};
#endif
        c.build = spec.build;
#if MEALKIT_HAS_NET
        c.relayUrl = relayAddress(opt, project.settings);
#endif
        std::copy(std::begin(data.contentParts), std::end(data.contentParts), std::begin(c.contentParts));
        for (const PackManifest& m : mountedPackManifests()) c.packs.push_back({m.id, m.version});
        c.awayPause = project.settings.awayPauseSeconds;
        c.autoDelay = autoDelayOf(project.settings, 1000.0f / static_cast<f32>(reflect::tickRate()));
        c.autoDelay.enabled = c.autoDelay.enabled && !opt.delayGiven; // --delay: fixed
#if MEALKIT_HAS_NET
        c.online = onlineStarted ? &online : nullptr;
#endif
        matches.init(c);
        if (opt.localPlayers != 1 && !matches.setLocalPlayers(opt.localPlayers))
            MEALKIT_FATAL("--local-players %u: this game has room for %u on one PC", opt.localPlayers, std::min(session::kMaxLocalPlayers, opt.maxPlayers));
    }
    session::Session& session = matches.session(); // offline/replay or network, same reference

    GameInstance* game = module.create();
    const bool menus = game->menus();
    PlayOptions gameOptions;
    gameOptions.bot = win.bot;
    gameOptions.exitTick = opt.exitTick;
    gameOptions.capture = !win.capturePath.empty() && (win.captureTick > 0 || win.frames == 0); // without a tick, the last frame of --frames
    gameOptions.captureTick = win.captureTick;
    gameOptions.physicsThreads = opt.physicsThreads;
    gameOptions.tuningPath = opt.tuningPath;
    gameOptions.shadow = opt.shadow;
    gameOptions.record = win.rewindTest;
    gameOptions.hashLogPath = opt.hashLogPath;
    gameOptions.recordInputsPath = opt.recordInputsPath;
    gameOptions.desyncDumpDir = desyncDumpFolder(userFolder(project.settings));
    gameOptions.desyncTestTick = opt.desyncTestTick;
    // User folder (saves/settings/rebound keys): not used by automated runs (--exit-tick) and join windows
    // --user-folder reads and writes another folder instead, also in automated runs (checking that old saves still load)
    const bool otherFolder = !opt.userFolder.empty();
    const bool playerFiles = otherFolder || (!automated && run.playerFiles);
    const std::string userFolderPath = !playerFiles ? std::string() : otherFolder ? opt.userFolder : userFolder(project.settings);
#if MEALKIT_HAS_NET
    matches.network().setInstallId(installId(userFolderPath));
#endif
    // Replays (game/InputRecord.h): each match writes to replays/current.rec in the user folder and keeps it when the match ends.
    // With --record-inputs, only to that one file; nothing is written while watching a replay
    const bool watching = !opt.replayInputsPath.empty();
#if MEALKIT_HAS_NET
    // Achievements, stats and best scores. A second run of the same ticks must not unlock again
    if (!userFolderPath.empty()) online.setProgressFile(userFolderPath + "/online.progress");
    online.setProgressEnabled(!watching && !opt.shadow && !win.rewindTest);
#endif
    const bool keepingReplays = gameOptions.recordInputsPath.empty() && !watching && !userFolderPath.empty() && !otherFolder &&
                                project.settings.keepReplays > 0;
    // Crash reports (game/BugReport.h): a crash left by the previous run is bundled first, before current.rec is kept or reused
    const bool crashReports = project.settings.bugReports && (!automated || win.crashAt) && run.playerFiles && !otherFolder;
    if (crashReports) {
        const std::string crashZip = collectCrashReport(userFolder(project.settings));
        if (!crashZip.empty() && !automated &&
            askDialog("Crash report",
                      ("The game crashed last time. A crash report was saved:\n" + crashZip + "\n\nOpen the folder?").c_str()))
            openInExplorer(parentDirectory(crashZip));
    }
    if (keepingReplays) {
        keepReplay(userFolderPath, project.settings.keepReplays); // recording left over from a previous run that ended mid-match
        gameOptions.recordInputsPath = replayRecordingPath(userFolderPath);
    }
    if (watching) gameOptions.recordInputsPath.clear();
    if (crashReports) {
        BugReportInfo info;
        info.build = spec.build;
        info.contentHash = data.contentHash;
        info.scenePath = opt.scenePath.empty() ? project.settings.scene : opt.scenePath;
        info.tuningPath = opt.tuningPath.empty() ? std::string(kDefaultTuningAsset) : opt.tuningPath;
        armCrashReport(userFolder(project.settings), info, gameOptions.recordInputsPath);
    }

    // Start decided by the command line: create/join a room starts at the lobby. Solo play starts at the menu for games with menus (automated runs/bots go straight to the match)
    if (watching) {
        InputRecording recording;
        std::string error;
        if (!loadInputRecording(opt.replayInputsPath, recording, error) || recording.inputs.empty())
            MEALKIT_FATAL("Cannot play the replay %s: %s", opt.replayInputsPath.c_str(),
                          error.empty() ? "it has no ticks" : error.c_str());
        if (recording.contentHash != data.contentHash) // still watch, but pause at the tick where it diverges
            MEALKIT_WARN("Replay %s was recorded with different game data (content hash %016llx, now %016llx)",
                         opt.replayInputsPath.c_str(), static_cast<unsigned long long>(recording.contentHash),
                         static_cast<unsigned long long>(data.contentHash));
        matches.playReplay(recording);
    } else switch (opt.mode) {
    case MatchOptions::Mode::Offline:
        if (!menus || opt.exitTick > 0 || win.bot) { // automated tests (--exit-tick)/bots go straight to the match without menus
            matches.playOffline();
            game->lobby(session, gameOptions, userFolderPath); // match start data (loadout)
            matches.start(opt.matchData);
        }
        break;
    case MatchOptions::Mode::Host:
    {
        // --host is a direct room unless --relay asks for a relay one (the menus' [host] uses a configured relay)
#ifdef __EMSCRIPTEN__
        const bool relayed = true;
#else
        const bool relayed = !opt.relayUrl.empty();
#endif
        if (!(relayed ? matches.host(opt.port, opt.maxPlayers) : matches.hostDirect(opt.port, opt.maxPlayers)))
            MEALKIT_FATAL("%s", matches.error().c_str());
    }
        break;
    case MatchOptions::Mode::Join:
        if (!matches.join(opt.joinAddress)) MEALKIT_FATAL("%s", matches.error().c_str());
        break;
    case MatchOptions::Mode::SteamHost: matches.hostOnline(opt.maxPlayers); break;
    case MatchOptions::Mode::SteamJoin: matches.joinOnline(opt.steamLobby); break;
    }

    FrameLimiter limiter;
    limiter.setTargetFps(win.vsync ? 0.0 : win.fpsCap);
    // A game nobody looks at leaves the processor and the graphics card to the others. Not in automated runs; with other players the
    // simulation has to keep up, so it only slows down to the tick rate there
    FrameLimiter backgroundLimiter;
    f64 backgroundFps = 0.0;
    const bool slowInBackground = !automated && !win.bot && !win.hidden && !win.noFocus && win.fixedFps <= 0.0;

    // Sound: default output device (runs without sound if none). Muted when the window loses focus (can be turned off in player settings)
#if MEALKIT_HAS_AUDIO
    audio::Engine audio;
    audio::EngineDesc sound{project.settings.audioVoices, win.mute};
    sound.background = project.settings.soundStreaming;
    audio.init(sound);
#if MEALKIT_LIVE
    audio::addLiveService(liveServer, [&audio] { return &audio; }); // MkAudio: playback in the game, reload, status
#endif
    feedback::Player feedback(audio); // assets/game.feedback: tick events → sound/shake/flash/hitstop
    const audio::Engine* audioStats = &audio;
#else
    feedback::Player feedback; // built without the audio module: no sound
    const audio::Engine* audioStats = nullptr;
#endif
    setEffectAssets(feedback, models);
    feedback.setEffectRenderer(&renderer);
#if MEALKIT_LIVE
    Vec3 aheadOfCamera; // of the last frame
    addEffectService(liveServer, feedback, [&aheadOfCamera] { return aheadOfCamera; }); // MkFx: an effect that isn't saved yet
#endif
    render::SceneWater sceneWater; // water objects with a drawn surface
    render::SpriteTextures decalTextures(renderer); // feedback decal images (premultiplied alpha PNGs, same loader as sprites)
    feedback.setDecalTextures([&decalTextures](const std::string& image) { return decalTextures.get(image).index; });
    AttachedEffects attachedEffects(feedback, [&decalTextures](const std::string& image) { return decalTextures.get(image).index; }); // at models' attach points
    const ServiceScope<asset::EffectSink> attachedEffectsScope{attachedEffects};

    // View-side services: input actions (assets/input.bindings + keys rebound by the player), string tables, game UI, player settings, view tuning.
    // Automated runs (--exit-tick) use default settings and don't save (so this PC's settings don't change test results; window size from the command line)
    Frontend front;
#if MEALKIT_LIVE
    ui::addLiveService(liveServer, [&front] { return &front.ui(); }); // MkUI Designer: open screens and their view-model values
#endif
    {
        FrontendConfig c;
        c.renderer = &renderer;
#if MEALKIT_HAS_AUDIO
        c.audio = &audio;
#endif
        c.feedback = &feedback;
        const bool display = !automated && !win.windowGiven;
        c.displayWindow = display ? &window : nullptr;
        c.limiter = &limiter;
        c.language = win.language;
        c.projectLanguage = project.settings.language;
        c.lockQuality = project.settings.qualityLock;
        const std::string frontFolder = otherFolder ? opt.userFolder : run.playerFiles ? userFolder(project.settings) : std::string();
        c.userFolder = frontFolder;
        c.bindingsUserFile = frontFolder.empty() ? std::string() : frontFolder + "/" + input::kBindingsFile;
        c.settingsFile = playerFiles ? userFolderPath + "/" + settings::kSettingsFile : std::string();
        c.viewTuningType = module.viewTuningType ? module.viewTuningType() : nullptr; // reread when the file changes
        c.viewTuningPath = run.viewTuningPath;
        c.photo = photoModeConfig(project.settings, playerFiles ? userFolderPath : executableDirectory()); // automated runs leave the user folder alone
        front.ui().setImageStreaming(project.settings.uiImageStreaming && background, project.settings.modelStreamBudgetMs);
        front.init(c);
        if (win.openSettings) front.settings().open();
    }
    if (win.quality >= 0) renderer.setQualityLevel(static_cast<u32>(win.quality)); // after the settings were applied (the benchmarks compare the levels)
    // Dynamic resolution: off for automated runs (tests/benchmarks) so images don't vary with GPU speed. --render-scale fixes the scale
    if (automated || win.renderScale > 0.0f) {
        const render::ResolutionSettings& r = renderer.resolution();
        renderer.setDynamicResolution(false, r.minScale, r.budgetMs, r.sharpness);
        if (win.renderScale > 0.0f) renderer.setRenderScale(win.renderScale);
    }

    GameContext ctx = front.context(window, renderer, models, matches);
    ctx.userFolder = userFolderPath; // saves (automated runs don't save)
    ctx.scene = &scene;
    const ContextServices contextServices{ctx}; // services::get<T>() for code without a GameContext (core/Services.h)
#if MEALKIT_DEBUG_UI
    // Debug UI (F1): dev builds only (shipping build.bat Export has no ImGui). Created when first turned on (reads fonts)
    debug::ImGuiLayer debugUi;
    bool debugUiReady = false, debugUiShown = false, debugFingers = false;
    bool numbersOpen = false; // on a phone: the window with the numbers is more than its title bar
    // Dev console (F2): types commands of devCommands (game/DevCommands.h)
    bool consoleShown = false, consoleFocus = false;
    char consoleInput[256] = {};
    std::vector<std::string> consoleLines;
    bool consoleRunDone = false;
    std::string perfText;
#endif
    FrameViews views;
    f64 fixedTime = nowSeconds(); // --fixed-fps: this clock instead of the real one
    f64 lastTime = fixedTime;
    FrameStats perf; // performance numbers (window title/F1/perf log, mealkit/game/FrameStats.h)
    Benchmark bench({win.benchmarkSeconds, win.benchmarkWarmup}); // --benchmark (accumulates perf batches)

    // Dev commands (game/DevCommands.h): the dev console (F2, dev builds) and the live agent/ service run the same table
    DevCommandTable devCommands;
    {
        reflect::TextFields tuningAtStart;
        if (data.tuning.type()) reflect::toText(*data.tuning.type(), data.tuning.data(), tuningAtStart);
        const std::string projectFileForDev = findAsset(kProjectFileName);
        const std::string devFolder = projectFileForDev.empty() ? std::string() : parentDirectory(projectFileForDev) + MEALKIT_SEP "build" MEALKIT_SEP "agent";
        DevHost h;
        h.state = [game] { return game->started() ? game->stateView() : reflect::View{}; };
        h.tuning = [&data] { return reflect::View{data.tuning.type(), data.tuning.data()}; };
        // Solo only: a value changed on one peer is a desync. Same path as the editor's solo play (GameInstance::setTuning), in memory
        const auto tuningBlocked = [&session]() -> std::string {
            return session.playerCount() > 1 ? "rules and tuning can't change while more than one player is in the match (desync)" : std::string();
        };
        h.setTuning = [&data, game, tuningBlocked](const std::string& path, const std::string& value) -> std::string {
            if (!data.tuning.type()) return "no tuning loaded";
            if (const std::string why = tuningBlocked(); !why.empty()) return why;
            const reflect::ValueInfo* info = nullptr;
            void* at = nullptr;
            if (!reflect::resolvePath(*data.tuning.type(), data.tuning.data(), path, info, at)) return "no field '" + path + "'";
            if (!reflect::setFromText(*data.tuning.type(), data.tuning.data(), path, value)) return "'" + value + "' is not a valid value for " + path;
            game->setTuning(data.tuning.data());
            MEALKIT_INFO("Dev command: tuning %s = %s (not saved)", path.c_str(), value.c_str());
            return {};
        };
        h.revertTuning = [&data, game, tuningAtStart, tuningBlocked]() -> std::string {
            if (!data.tuning.type()) return "no tuning loaded";
            if (const std::string why = tuningBlocked(); !why.empty()) return why;
            reflect::fromText(*data.tuning.type(), data.tuning.data(), tuningAtStart);
            game->setTuning(data.tuning.data());
            return {};
        };
        h.reloadData = [game, tuningBlocked]() -> std::string {
            if (!game->started()) return "no match is running";
            if (const std::string why = tuningBlocked(); !why.empty()) return why;
            std::vector<std::string> errors;
            if (game->reloadData(errors)) return {};
            std::string text;
            for (const std::string& e : errors) text += (text.empty() ? "" : "; ") + e;
            return text.empty() ? "this game reads its tables when a match starts" : text;
        };
        h.perfJson = [&perf] { return perf.json(); };
        h.debug = [game] { return game->started() ? game->debug() : nullptr; };
        h.capture = [&renderer, devFolder](const std::string& name) -> std::string {
            std::string path = name + ".png";
            if (!devFolder.empty()) {
                createDirectories(devFolder);
                path = devFolder + MEALKIT_SEP + path;
            }
            renderer.requestCapture(path.c_str());
            return path;
        };
        addBuiltinDevCommands(devCommands, h);
    }
#if MEALKIT_LIVE
    {
        // Same paths as the editor's agent/ service (docs/CONTRACT.md "Agent service"), so the MCP bridge works with either
        live::Service s;
        s.name = "agent";
        s.handle = [&devCommands, &session, game, &scene](const live::Request& req) {
            const auto answer = [](const DevResult& r) {
                live::Response out;
                out.status = r.ok ? 200 : 409;
                out.body = r.ok ? r.text : "{\"ok\":false,\"error\":" + devJsonString(r.text) + "}";
                return out;
            };
            const auto fail = [&answer](int status, const std::string& why) {
                live::Response out = answer({false, why});
                out.status = status;
                return out;
            };
            const auto pathArg = [](const std::string& text) {
                std::vector<std::string> a;
                if (const std::string v = devFormValue(text, "path"); !v.empty()) a.push_back(v);
                return a;
            };
            const auto withPath = [&](const char* name, const std::string& text) {
                std::string line = name;
                for (const std::string& a : pathArg(text)) line += " \"" + a + "\"";
                return devCommands.run(line);
            };
            if (req.method == "GET") {
                if (req.path == "state") {
                    std::string out = std::string("{\"mode\":\"play\",\"game\":true,\"started\":") + (game->started() ? "true" : "false") +
                                      ",\"players\":" + std::to_string(session.playerCount()) + ",\"objects\":" + std::to_string(scene.entities.size());
                    if (game->started() && game->debug()) {
                        const Timeline t = game->debug()->timeline();
                        out += std::string(",\"timeline\":{\"paused\":") + (t.paused ? "true" : "false") + ",\"live\":" + std::to_string(t.live) + "}";
                    }
                    live::Response r;
                    r.body = out + "}";
                    return r;
                }
                if (req.path == "scene") {
                    const std::string type = devFormValue(req.query, "type");
                    size_t limit = static_cast<size_t>(std::strtoul(devFormValue(req.query, "limit").c_str(), nullptr, 10));
                    if (limit == 0) limit = 500;
                    std::string out;
                    size_t shown = 0, matched = 0;
                    for (const scene::Entity& e : scene.entities) {
                        if (!type.empty() && e.type != type) continue;
                        ++matched;
                        if (shown >= limit) continue;
                        if (shown++) out += ',';
                        out += "{\"id\":" + std::to_string(e.id) + ",\"name\":" + devJsonString(e.name) + ",\"type\":" + devJsonString(e.type) +
                               ",\"parent\":" + std::to_string(e.parent) + ",\"position\":[" + std::to_string(e.position.x) + "," +
                               std::to_string(e.position.y) + "," + std::to_string(e.position.z) + "],\"model\":" + devJsonString(e.model) + "}";
                    }
                    live::Response r;
                    r.body = "{\"total\":" + std::to_string(matched) + ",\"shown\":" + std::to_string(shown) + ",\"objects\":[" + out + "]}";
                    return r;
                }
                if (req.path == "world") return answer(withPath("state", req.query));
                if (req.path == "tuning") return answer(withPath("tuning", req.query));
                if (req.path == "perf") return answer(devCommands.run("perf"));
                if (req.path == "log") {
                    const std::string n = devFormValue(req.query, "lines");
                    return answer(devCommands.run(n.empty() ? "log" : "log " + n));
                }
                if (req.path == "commands") {
                    live::Response r;
                    r.body = devCommands.helpJson();
                    return r;
                }
                return fail(404, "not found");
            }
            if (req.method != "POST") return fail(404, "not found");
            if (req.path == "play" || req.path == "stop") return fail(409, "this is the game itself: it is already running (the editor's agent/ plays and stops)");
            if (req.path == "pause" || req.path == "resume" || req.path == "step") return answer(devCommands.run(req.path));
            if (req.path == "capture") return answer(devCommands.run("capture \"" + devFormValue(req.body, "name") + "\""));
            if (req.path == "tuning/set")
                return answer(devCommands.run("tuning.set \"" + devFormValue(req.body, "path") + "\" \"" + devFormValue(req.body, "value") + "\""));
            if (req.path == "tuning/revert") return answer(devCommands.run("tuning.revert"));
            if (req.path == "command") return answer(devCommands.run(devFormValue(req.body, "line")));
            return fail(404, "not found");
        };
        liveServer.addService(std::move(s));
    }
#endif
    u32 perfLogCounter = 0;
    std::string lastTitle;
    int exitCode = 0;
    f64 loadedAt = 0.0;      // the benchmark's load time: seconds from the start of the program to the end of the match's first frame
    f64 exitDeadline = 0.0;  // exit time after reaching --exit-tick
    bool loadingShown = false; // the loading screen was drawn once after the session became Running (start on the next frame)
    bool autoStarted = false;  // --auto-start starts one match; after it the lobby waits for the host
    u32 frameCount = 0;        // --frames
    bool replayStopped = false; // the replay diverged and paused
    // Bug report (F9, game/BugReport.h): in dev builds, a one-line note window → screenshot request → bundle on the next frame (after endFrame writes the PNG)
    enum class BugStep { None, Note, Shot, Write };
    BugStep bugStep = BugStep::None;
    char bugNote[256] = {};
    const std::string bugFolder = project.settings.bugReports && (!automated || win.bugReportAt) ? userFolder(project.settings) : std::string();
    const std::string bugShot = bugFolder + "/" + kBugReportFolder + "/screenshot.png";

    const scene::Scene sceneAreas = scene::undrawnObjects(scene, &reflect::moduleObjectTypes()); // decals and water are looked for in these every frame
    f64 idleSeconds = 0.0; // the limiters' part of the last frame
    // The wait for the graphics card comes first, then the input is read: what a player does shows a frame's wait sooner
#if MEALKIT_HAS_ZONE_TIMING
    if (benchmark) profile::setZoneTiming(true); // which part of the game a slow frame went into (<report>.zones)
    const auto pumped = [&] {
        MEALKIT_ZONE("Window and input");
        return window.pumpMessages();
    };
#else
    const auto pumped = [&] { return window.pumpMessages(); };
#endif
    const auto waited = [&] {
        MEALKIT_ZONE("Wait for the graphics card");
        renderer.waitForFrame();
    };
    onSuspend(window, [&](bool away) { // a phone app in the background: pumpMessages returns when it is in front again
        matches.setAway(away);
#if MEALKIT_HAS_AUDIO
        if (away) audio.setMuted(true); // the loop unmutes it
#endif
    });
    while (waited(), pumped()) {
        if (win.touch) window.input().setTouch(true);
        if (!win.playInput.empty()) playInput(window, win.playInput, frameCount);
        const f64 now = win.fixedFps > 0.0 ? (fixedTime += 1.0 / win.fixedFps) : nowSeconds();
        const f64 frameTime = now - lastTime; // as it was, for the benchmark
        const f64 dt = std::min(frameTime, 0.25);
        lastTime = now;
#if MEALKIT_HAS_ZONE_TIMING
        if (benchmark) { // what ran since dt's start, up to here
            f64 zoneSeconds[profile::kMaxZones];
            const u32 zones = profile::takeZoneTimes(zoneSeconds);
            bench.zones(zones, zoneSeconds);
        }
#endif
        { // streamed models finished on workers go to the GPU (no-op when streaming is off)
            MEALKIT_ZONE("Model streaming");
            models.pump(project.settings.modelStreamBudgetMs);
        }
        Input& input = window.input();
        if (exitDeadline > 0.0 && now >= exitDeadline) break;

        // Esc: games with menus use it themselves (pause/back). Games without menus quit (if the settings screen is open, it closes the screen)
        if (!menus && input.keyPressed(key::Escape) && !front.settings().isOpen() && !front.photo().holdsInput() && bugStep == BugStep::None) break;
        if (input.keyPressed('V') && !front.ui().editingText()) renderer.setVsync(!renderer.vsync());
        if (input.keyPressed(key::F12)) renderer.requestCapture("screenshot.png");
        if (input.keyPressed(key::F11)) rhi::captureNextGpuFrame(); // --gpu-capture (does nothing without the tool)
        if (bugStep == BugStep::Write) {
            BugReportInfo info;
            info.build = spec.build;
            info.contentHash = data.contentHash;
            info.scenePath = opt.scenePath.empty() ? project.settings.scene : opt.scenePath;
            info.tuningPath = opt.tuningPath.empty() ? std::string(kDefaultTuningAsset) : opt.tuningPath;
            info.tick = game->started() && game->debug() ? game->debug()->timeline().live : 0;
            info.players = session.playerCount();
            info.localPlayer = session.localPlayer();
            info.note = bugNote;
            writeBugReport(bugFolder, info, game->started() ? gameOptions.recordInputsPath : std::string(), bugShot);
            bugNote[0] = 0;
            bugStep = BugStep::None;
        }
        if (bugStep == BugStep::Shot) {
            createDirectories(parentDirectory(bugShot));
            renderer.requestCapture(bugShot.c_str());
            bugStep = BugStep::Write;
        }
        if (!bugFolder.empty() && bugStep == BugStep::None && input.keyPressed(key::F9) && !front.ui().editingText())
#if MEALKIT_DEBUG_UI
            bugStep = BugStep::Note;
#else
            bugStep = BugStep::Shot; // shipping builds have no note window
#endif
        if (!bugFolder.empty() && win.bugReportAt && frameCount == win.bugReportAt) bugStep = BugStep::Shot;
        if (win.gpuCaptureAt && frameCount == win.gpuCaptureAt) rhi::captureNextGpuFrame(false);
        if (crashReports)
            updateCrashReport(game->started() && game->debug() ? game->debug()->timeline().live : 0, session.playerCount(),
                              session.localPlayer());
        if (win.crashAt && frameCount == win.crashAt) {
            MEALKIT_WARN("--crash-at: crashing on purpose at frame %u", frameCount);
            *static_cast<volatile int*>(nullptr) = 0;
        }
        if (window.consumeWindowChange() && !renderer.setWindow(window.nativeHandle(), window.width(), window.height()))
            MEALKIT_FATAL("Cannot draw to the new window (see log)");
        if (window.consumeResize()) renderer.resize(window.width(), window.height());
        if (matches.usesOnline() && input.keyPressed('I') && !front.ui().editingText()) matches.inviteFriends();

        // Lobby shows each player's device (crossplay); the last one used counts
        matches.setLocalInputKind(front.actions().lastDevice() == input::Device::Gamepad ? session::InputKind::Gamepad
                                                                                        : session::InputKind::KeyboardMouse);
        matches.setCrossplay(front.settings().values().gameplay.crossplay);
        {
            MEALKIT_ZONE("Online and match");
            matches.update(now);
        }
        const session::SessionState state = session.state();
        if (!game->started() && state != session::SessionState::Running && state != session::SessionState::Ended)
            game->lobby(session, gameOptions, ctx.userFolder); // lobby: decide the loadout (confirmed when the host starts)

        if (state == session::SessionState::Running) autoStarted = true;
        if (session.isHost() && state == session::SessionState::Lobby && !session.isOffline()) {
            const bool enter = !menus && input.keyPressed(key::Enter);
            if (enter || (opt.autoStart && !autoStarted && session.lobbyPlayerCount() >= opt.autoStart)) matches.start(opt.matchData);
        }
        if (state == session::SessionState::Ended && opt.exitTick > 0 && exitDeadline == 0.0) {
            MEALKIT_ERROR("Session ended before the exit tick: %s", session.endReason());
            exitCode = 3;
            break;
        }
        if (run.exitWhenSessionEnds && exitDeadline == 0.0) {
            if (state == session::SessionState::Ended) {
                MEALKIT_INFO("Session ended: %s", session.endReason());
                exitCode = session.desynced() ? 2 : 0;
                break;
            }
            if (matches.phase() == MatchPhase::Menu) break; // the game pressed [Leave]
        }

        // Match start/end: start is on the frame after the loading screen is drawn once (if the game's screen flow is Running it opens the loading screen)
        if (!game->started() && session.state() == session::SessionState::Running) {
            if (loadingShown) {
#if MEALKIT_HAS_AUDIO
                setSceneSounds(audio, scene, models); // before start(), where the game may set rooms and doors of its own
#endif
                game->start(ctx, scene, gameOptions);
                MEALKIT_INFO("World ready: %u player(s), you are player %u, %u moving bodies", session.playerCount(),
                             session.localPlayer(), game->activeBodies());
            }
            loadingShown = !loadingShown;
        } else if (game->started() && session.state() != session::SessionState::Running) {
            game->stop(ctx); // back to lobby, left, disconnected
            mem::endMatch();
#if MEALKIT_HAS_AUDIO
            setSceneSounds(audio, scene::Scene{}, models);
#endif
            loadingShown = false;
            if (keepingReplays) keepReplay(userFolderPath, project.settings.keepReplays);
        }
        // When the replay diverges from the recording (different build/data), pause at that tick
        if (session.isReplay() && session.desynced() && !replayStopped && game->debug()) {
            game->debug()->setPaused(true);
            replayStopped = true;
        }

        ctx.viewport = {0.0f, 0.0f, static_cast<f32>(window.width()), static_cast<f32>(window.height())};
        ctx.keyboardAllowed = ctx.mouseAllowed = window.focused();
#if MEALKIT_DEBUG_UI
        if (!win.consoleRun.empty() && !consoleRunDone && game->started()) { // --console-run: once, after the match started
            consoleRunDone = true;
            if (!debugUiReady) debugUiReady = debugUi.init(window, renderer, {});
            if (debugUiReady) {
                consoleShown = debugUiShown = true;
                const DevResult r = devCommands.run(win.consoleRun);
                consoleLines.push_back("> " + win.consoleRun);
                consoleLines.push_back(r.ok ? r.text : "error: " + r.text);
            }
        }
        if (input.keyPressed(key::F2) && !front.ui().editingText()) {
            if (!debugUiReady) debugUiReady = debugUi.init(window, renderer, {});
            if (debugUiReady) {
                consoleShown = !consoleShown;
                consoleFocus = consoleShown;
                if (consoleShown) debugUiShown = true;
            }
        }
        // Without a keyboard: four fingers on the screen
        const bool fourFingers = input.fingers().size() >= 3; // besides the first, which is the mouse
        const bool fingersOpen = fourFingers && !debugFingers;
        debugFingers = fourFingers;
        if (input.keyPressed(key::F1) || fingersOpen || (win.debugUi && !debugUiReady) || (bugStep == BugStep::Note && !debugUiShown)) {
            if (!debugUiReady) debugUiReady = debugUi.init(window, renderer, {});
            debugUiShown = debugUiReady && !debugUiShown;
        }
        if (debugUiShown) { // over debug windows the game doesn't receive keys/mouse
            const ImGuiIO& io = ImGui::GetIO();
            if (io.WantCaptureKeyboard) ctx.keyboardAllowed = false;
            if (io.WantCaptureMouse) ctx.mouseAllowed = false;
        }
#endif
        {
            MEALKIT_ZONE("Screens (UI)");
            front.update(now, dt, input, window.focused(), ctx);
        }
        for (const auto& [pressFrame, node] : win.uiPresses) // screen flow tests: press the widget on this frame (the game receives the action this frame)
            if (pressFrame == frameCount && !front.ui().pressAny(node)) MEALKIT_WARN("--ui-press: no widget '%s' at frame %u", node.c_str(), pressFrame);
        PhotoMode& photo = front.photo();
        const f64 gameDt = photo.gameDt(dt); // photo mode in solo play: 0, or one tick for a step
        if (!photo.frozen() || gameDt > 0.0) {
            MEALKIT_ZONE("Game update");
            game->update(ctx, gameDt);
        }
        front.afterGameUpdate(window);
        if (matches.takeQuit()) window.close(); // the game's [Quit]
#if MEALKIT_HAS_AUDIO
        audio.setOcclusionWorld(game->started() ? game->physics() : nullptr); // every frame: never left pointing at a finished match
        audio.setMuted(win.mute || (front.settings().values().audio.muteUnfocused && !window.focused()));
        audio.update(dt);
#endif
        {
            MEALKIT_ZONE("Effects");
            setEffectWorld(feedback, game->started() ? game->physics() : nullptr);
            holdSceneEffects(attachedEffects, sceneAreas); // effects placed in the level
            attachedEffects.update();
            feedback.update(gameDt);
        }
        if (game->captureDue()) renderer.requestCapture(win.capturePath.c_str());
        ++frameCount;
        const bool lastFrame = win.frames && frameCount >= win.frames;
        if (lastFrame && !win.capturePath.empty() && win.captureTick == 0) renderer.requestCapture(win.capturePath.c_str());
        if (game->finished() && exitDeadline == 0.0) {
            exitCode = reportFinish(*game, session, opt, win);
            exitDeadline = now + 1.0; // exit after giving the other side time to receive the last tick
        }

        i64 frameAllocs = -1; // render + UI heap allocations on this thread (benchmark, debug/AllocCount.h)
        if (!window.minimized()) {
            MEALKIT_ZONE("Render");
#if MEALKIT_DEBUG_UI
            const u64 allocsBefore = alloc::threadCount();
#endif
            renderer.setDecals(project.settings.decals || render::hasDecals(sceneAreas)); // decal objects need no project setting
            { // the game's view code (GameInstance::render) and what the engine adds to its draw list
            MEALKIT_ZONE("Draw list");
            const auto addEngineParts = [&](render::FrameParams& frame, render::DrawList& list) {
                addEffects(feedback, renderer, frame, list, ctx.view); // effects from the feedback table (drawn after opaque 3D)
                feedback.addDistortions(list); // rings from `shockwave` rows: only while one is alive
                if (project.settings.decals) feedback.addDecals(list); // pictures left by `decal` rows (needs Renderer::setDecals, applyRenderStyle)
                render::addSceneDecals(sceneAreas, decalTextures, frame.cameraPos, list); // decal objects
                sceneWater.add(sceneAreas, renderer, ctx.view, frame, list);
                frame.time = static_cast<f32>(std::fmod(photo.gameTime(now), 4096.0)); // wind sway (wraps within f32 precision)
                applyViewStyle(project.settings, frame); // procedural sky, automatic exposure
            };
            // By reference: std::function would copy the captures to the heap every frame
            views.build(*game, ctx, front, photo.gameTime(now), std::ref(addEngineParts));
            }
#if MEALKIT_LIVE
            aheadOfCamera = aheadOf(views.frame());
#endif
#if MEALKIT_DEBUG_UI
            if (debugUiShown) {
                debugUi.newFrame();
                const ImVec2 screen(static_cast<f32>(window.width()), static_cast<f32>(window.height()));
                if (input.touch()) { // the corners have the notch, the stick and the buttons: a title bar at the bottom that a tap opens
                    ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y - input.safeArea().bottom - 10.0f), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
                    ImGui::SetNextWindowCollapsed(!numbersOpen, ImGuiCond_Always);
                } else {
                    ImGui::SetNextWindowPos(ImVec2(10.0f, screen.y - 10.0f), ImGuiCond_Always, ImVec2(0.0f, 1.0f)); // bottom left (the game window is top left)
                }
                const bool numbers = ImGui::Begin("MealKit", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
                if (input.touch() && ImGui::IsItemClicked()) numbersOpen = !numbersOpen; // the title bar
                if (numbers) {
                    ImGui::TextUnformatted(perfText.c_str());
                    if (!input.touch()) {
                        ImGui::TextDisabled("F1: hide | F2: console | V: vsync | F9: bug report | F12: screenshot");
                    } else {
                        if (ImGui::Button("Console")) consoleShown = !consoleShown;
                        ImGui::SameLine();
                        ImGui::TextDisabled("Four fingers: hide");
                    }
                }
                ImGui::End();
                game->debugUi(ctx);
                if (consoleShown) {
                    if (input.touch()) {
                        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
                        ImGui::SetNextWindowSize(ImVec2(screen.x * 0.7f, screen.y * 0.8f), ImGuiCond_Appearing);
                    } else {
                        ImGui::SetNextWindowSize(ImVec2(680.0f, 320.0f), ImGuiCond_FirstUseEver);
                    }
                    if (ImGui::Begin("Console", &consoleShown)) {
                        ImGui::BeginChild("##consoleOut", ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing()));
                        for (const std::string& line : consoleLines) ImGui::TextWrapped("%s", line.c_str());
                        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f) ImGui::SetScrollHereY(1.0f);
                        ImGui::EndChild();
                        if (consoleFocus) {
                            ImGui::SetKeyboardFocusHere();
                            consoleFocus = false;
                        }
                        if (ImGui::InputText("##consoleIn", consoleInput, sizeof(consoleInput), ImGuiInputTextFlags_EnterReturnsTrue)) {
                            if (consoleInput[0]) {
                                consoleLines.push_back(std::string("> ") + consoleInput);
                                const DevResult r = devCommands.run(consoleInput);
                                consoleLines.push_back(r.ok ? r.text : "error: " + r.text);
                                if (consoleLines.size() > 400) consoleLines.erase(consoleLines.begin(), consoleLines.begin() + 100);
                                consoleInput[0] = 0;
                            }
                            consoleFocus = !input.touch(); // there it would ask for the next text at once
                        }
                    }
                    ImGui::End();
                }
            }
            if (bugStep == BugStep::Note && debugUiShown) {
                ImGui::SetNextWindowPos(ImVec2(static_cast<f32>(window.width()) * 0.5f, static_cast<f32>(window.height()) * 0.5f),
                                        ImGuiCond_Always, ImVec2(0.5f, 0.5f));
                if (ImGui::Begin("Bug report", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                    ImGui::TextUnformatted("What happened? (Enter: save, Esc: cancel)");
                    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
                    if (ImGui::InputText("##note", bugNote, sizeof(bugNote), ImGuiInputTextFlags_EnterReturnsTrue))
                        bugStep = BugStep::Shot; // the next frame is captured without this window
                    else if (ImGui::IsKeyPressed(ImGuiKey_Escape)) bugStep = BugStep::None;
                }
                ImGui::End();
            }
            // Game code's debug::line/box/text (text only when the debug UI is on), in the first view
            debug::flushDebugDraw(views.list(), models.boxMesh(), views.frame(), now, debugUiShown);
#endif
            const bool active = views.draw(renderer);
            if (active) {
                MEALKIT_ZONE("UI drawing");
                front.renderUi(renderer); // after 3D, before debug UI
            }
#if MEALKIT_DEBUG_UI
            if (debugUiShown) debugUi.render(renderer, active);
#endif
            if (active) {
                MEALKIT_ZONE("Present");
                renderer.endFrame();
            }
#if MEALKIT_DEBUG_UI
            if (alloc::counting()) frameAllocs = static_cast<i64>(alloc::threadCount() - allocsBefore);
#endif
        }

        const f64 idleFrom = nowSeconds();
        {
            MEALKIT_ZONE("Frame limiter");
            limiter.wait();
        }
        if (slowInBackground) {
            MEALKIT_ZONE("Frame limiter");
            const bool alone = session.isOffline() || session.state() != session::SessionState::Running;
            const f64 fps = !window.minimized() && window.focused() ? 0.0 : !alone ? 60.0 : window.minimized() ? 15.0 : 30.0;
            if (fps != backgroundFps) backgroundLimiter.setTargetFps(backgroundFps = fps);
            backgroundLimiter.wait();
        }
        idleSeconds = nowSeconds() - idleFrom;
        MEALKIT_FRAME_MARK();
        if (lastFrame) break;

        // ---- Status in the window title (4Hz) ----
        const bool perfSample = perf.update(dt, {&renderer, &session, audioStats, game, idleSeconds});
        mem::endFrame(); // nothing from this frame's frame arena is used after this point
        if (loadedAt == 0.0 && game->started()) loadedAt = nowSeconds();
        if (benchmark && bench.frame(frameTime, game->started(), perfSample ? &perf.sample() : nullptr, frameAllocs)) {
            exitCode = writeBenchmark(bench, project.settings, spec, renderer, opt, win.benchmarkPath, loadedAt) ? 0 : 1;
            break;
        }
#if MEALKIT_LIVE
        if (perfSample && liveServer.listening("stats")) liveServer.publish("stats", perf.json());
        liveServer.update();
#endif
        if (perfSample) {
            // Text shown to players comes from string tables (assets/strings); performance numbers are for developers, so English as is
            std::string status = lobbyStatus(matches, front.strings());
            const bool running = status.empty();
            if (running) status = perf.line();
            // Players see the game name (and lobby state) only; "title | perf" is for dev builds or --perf-title (QA, benchmarks)
            const std::string title = run.title.empty() ? front.strings().get("game.title") : run.title;
#if MEALKIT_DEBUG_UI
            constexpr bool perfInTitle = true;
#else
            const bool perfInTitle = win.perfTitle;
#endif
            const std::string shown = perfInTitle ? title + " | " + status : (running ? title : title + " \xE2\x80\x94 " + status);
            if (shown != lastTitle) { // Export: the title rarely changes, so no setTitle every 250ms
                window.setTitle(shown.c_str());
                lastTitle = shown;
            }
#if MEALKIT_DEBUG_UI
            perfText = running ? perf.lines() : status;
#endif
            if (automated && running && (perfLogCounter++ % 8) == 7) MEALKIT_INFO("perf: %s", status.c_str());
        }
    }

#if MEALKIT_HAS_ZONE_TIMING
    profile::setZoneTiming(false);
#endif
    if (game->started()) game->stop(ctx);
    if (keepingReplays) keepReplay(userFolderPath, project.settings.keepReplays); // the window was closed mid-match
    module.destroy(game);
    matches.shutdown();
#if MEALKIT_HAS_AUDIO
    audio.shutdown();
#endif
#if MEALKIT_HAS_NET
    online.shutdown();
#endif
#if MEALKIT_DEBUG_UI
    debugUi.shutdown();
#endif
    renderer.shutdown();
    return exitCode;
}

} // namespace mealkit::game
