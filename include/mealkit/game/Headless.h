#pragma once

#include "mealkit/asset/ModelCache.h"
#include "mealkit/core/Clock.h"
#include "mealkit/core/Log.h"
#include "mealkit/core/Reflect.h"
#include "mealkit/game/BuildInfo.h"
#include "mealkit/game/DataCheck.h"
#include "mealkit/game/GameData.h"
#include "mealkit/game/GameOptions.h"
#include "mealkit/game/Gym.h"
#include "mealkit/game/InputRecord.h"
#include "mealkit/game/Loadout.h"
#include "mealkit/game/DesyncDump.h"
#include "mealkit/game/ProjectSettings.h"
#include "mealkit/game/Rounds.h"
#include "mealkit/game/Scenario.h"
#include "mealkit/game/Simulation.h"
#include "mealkit/platform/Paths.h"
#include "mealkit/platform/System.h"
#include "mealkit/scene/Scene.h"
#if MEALKIT_HAS_NET
#include "mealkit/net/Lockstep.h"
#endif
#include "mealkit/session/LocalSession.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

// Headless run: runs only the World without window/renderer/audio (CI determinism comparison, rule tests, mp_test).
//   The <game>_headless executable (sim/ + app/Headless.cpp only, links only the engine core) and the shipping exe's --headless are the same code.
//   Input is always bot input. Per-tick hash log (--hash-log), input recording (--record-inputs) and replay (--replay-inputs, game/InputRecord.h).
//   Scenario tests (--test <file>, game/Scenario.h): the solo bot run or a recording replay with state checks after each tick.
//
// The game puts one class in app/Headless.cpp and uses MEALKIT_HEADLESS_GAME(class) (docs/CODING_MODEL.md "Headless entry point"):
//   using World = ...;                  // game::Simulation's World contract (state, step, hash)
//   using TuningType = ...;             // assets/game.tuning
//   using ProjectSettingsType = ...;    // (optional) game.* items in mealkit.project
//   static void startWorld(World&, const game::MatchInfo&, const TuningType&, const scene::Scene& flatScene,
//                          asset::ModelCache&, u32 physicsThreads);   // match start (GameSession uses the same function)
//   static session::PlayerInput botInput(u32 tick, u8 player);            // --bot input (GameSession uses the same function)
//   static void botCommands(u32 tick, u8 player, session::Session&); // (optional) --bot confirmed commands (mealkit/sim/Commands.h)
//   static void botLoadout(u8 player, session::Session&);       // (optional) bot match start data (mealkit/game/Loadout.h)
//   static ... gymAction/gymObserve/gymReward/gymDone  // (optional) --gym learning-agent environment (game/Gym.h)
//   static void round(const World&, game::RoundInfo&); // (optional) which round runs and who won the last (game/Rounds.h, balance runs)
//   using LoadoutType = Loadout;          // (optional) balance runs list what each player started with (win rate per choice)
//   static session::PlayerInput botInput(u32 tick, u8 player, const World&); // (optional) --bots: a bot that looks at the match
//   static void defaults(game::MatchOptions&, const ProjectSettingsType&); // (optional) port/player count/match data defaults
namespace mealkit::game {

// Headless runs own their session: lockstep with the net module, otherwise local (solo and replays only)
#if MEALKIT_HAS_NET
using HeadlessSession = net::LockstepSession;
#else
using HeadlessSession = session::LocalSession;
#endif

// Opens a session (solo, create room, join). On failure, logs and returns false.
bool startHeadlessSession(HeadlessSession& session, const MatchOptions& options, u64 seed);
void printFinal(u32 tick, u64 hash, bool desynced);
void printFinalState(const reflect::TypeInfo& type, const void* state); // --final-state
// --state-trace: "T <tick>" then one "path value" line per field (bool, int, uint, float, enum by number; containers by slot or
// label: pools, component stores); same path names whatever the layout
std::FILE* openStateTrace(const std::string& path);
void writeStateTrace(std::FILE* file, u32 tick, const reflect::TypeInfo& type, const void* state);
// --bake-navmesh, --check-navmesh (asset/SceneNavMesh.h): bakes the static collision of a started match. Prints one "NAVMESH" line. Exit code:
// 0 written or up to date, 2 the file is missing or differs (check), 1 nothing to bake or can't write
int bakeSceneNavMesh(const physics::PhysicsWorld& physics, const std::string& sceneName, const asset::NavMeshBakeSettings& settings, bool check);
// --query: one "QUERY {json}" line with the state and tuning fields (all, or only the paths/subtrees in paths)
void printQuery(u32 tick, u64 hash, bool desynced, const reflect::TypeInfo& stateType, const void* state, const reflect::TypeInfo& tuningType,
                const void* tuning, const std::vector<std::string>& paths);

template <class Game>
auto headlessGameProjectSettings() {
    if constexpr (requires { typename Game::ProjectSettingsType; }) return typename Game::ProjectSettingsType{};
    else return std::monostate{};
}

// --replay-inputs: reruns the World from the start with recorded inputs and compares with the recorded hash every tick
// With --test (scenario), state checks every tick; recorded hashes that differ are only reported (rules may have changed on purpose)
template <class World, class Start>
int replayHeadless(const MatchOptions& options, u64 contentHash, Start&& start, ScenarioRun* scenario = nullptr) {
    InputRecording rec;
    std::string error;
    if (!loadInputRecording(options.replayInputsPath, rec, error)) {
        MEALKIT_ERROR("Cannot replay %s: %s", options.replayInputsPath.c_str(), error.c_str());
        return 1;
    }
    if (rec.inputs.empty()) {
        MEALKIT_ERROR("Input record %s has no ticks", options.replayInputsPath.c_str());
        return 1;
    }
    if (rec.contentHash != contentHash)
        MEALKIT_WARN("Input record was made with different content (scene, models, tuning or project settings) - "
                     "hashes will differ");
    u32 ticks = static_cast<u32>(rec.inputs.size());
    if (options.exitTick && options.exitTick + 1 < ticks) ticks = options.exitTick + 1;
    MEALKIT_INFO("Replaying %s: %u tick(s), %u player(s), seed %llu", options.replayInputsPath.c_str(), ticks,
                 rec.match.playerCount, static_cast<unsigned long long>(rec.match.seed));

    auto world = std::make_unique<World>();
    start(*world, rec.match, options.physicsThreads);
    HashLog hashLog;
    if (!options.hashLogPath.empty() && !hashLog.open(options.hashLogPath)) return 1;
    std::FILE* trace = options.stateTracePath.empty() ? nullptr : openStateTrace(options.stateTracePath);
    if (!options.stateTracePath.empty() && !trace) return 1;
    u32 firstMismatch = 0xFFFFFFFFu;
    u64 hash = 0;
    for (u32 t = 0; t < ticks; ++t) {
        world->step(rec.inputs[t]);
        hash = world->hash();
        hashLog.write(t, hash);
        if (trace && (t % options.stateTraceEvery == 0 || t + 1 == ticks)) writeStateTrace(trace, t, reflect::typeOf<std::remove_cvref_t<decltype(world->state)>>(), &world->state);
        if (scenario) scenario->afterTick(t, &world->state);
        if (hash != rec.hashes[t] && firstMismatch == 0xFFFFFFFFu) firstMismatch = t;
    }
    hashLog.close();
    if (trace) std::fclose(trace);
    const bool ok = firstMismatch == 0xFFFFFFFFu;
    if (scenario) {
        if (!ok) MEALKIT_INFO("Recorded hashes differ from tick %u (simulation results changed since recording)", firstMismatch);
        return scenario->finish(ticks - 1);
    }
    if (ok) std::printf("REPLAY ok ticks=%u\n", ticks);
    else std::printf("REPLAY DESYNC tick=%u ticks=%u\n", firstMismatch, ticks);
    printFinal(ticks - 1, hash, !ok);
    return ok ? 0 : 2;
}

// --verify-job: verifies one uploaded recording for the verification server (docs/IOCP_SERVER_DESIGN.md section 8).
// The result is what this build computes from the inputs alone; recorded hashes only say whether the file matches this build.
// One stdout line, key=value separated by spaces (a missing line means a worker error, exit 1):
//   VERIFY status=ok|mismatch|rejected reason=<none|too_large|bad_file|empty|too_many_ticks|content_mismatch|hash_mismatch>
//          ticks=<n> final_tick=<t> hash=<16 hex> first_mismatch=<tick or -> recorded_hash=<16 hex or ->
// Exit codes: 0 ok, 2 mismatch (replayed; recorded hashes differ), 3 rejected (not replayed), 1 error.
inline constexpr u64 kVerifyMaxFileBytes = 64ull * 1024 * 1024;

inline int printVerifyRejected(const char* reason) {
    std::printf("VERIFY status=rejected reason=%s ticks=0 final_tick=- hash=- first_mismatch=- recorded_hash=-\n", reason);
    std::fflush(stdout);
    return 3;
}

template <class World, class Start>
int verifyHeadless(const MatchOptions& options, u64 contentHash, Start&& start) {
    const std::string& path = options.verifyJobPath;
    if (std::FILE* f = std::fopen(path.c_str(), "rb")) { // size first: the loader reads the whole file
        std::fseek(f, 0, SEEK_END);
        const long long size = std::ftell(f);
        std::fclose(f);
        if (size < 0 || static_cast<u64>(size) > kVerifyMaxFileBytes) return printVerifyRejected("too_large");
    } else {
        MEALKIT_ERROR("Cannot open %s", path.c_str());
        return 1;
    }
    InputRecording rec;
    std::string error;
    if (!loadInputRecording(path, rec, error)) {
        MEALKIT_WARN("Rejected %s: %s", path.c_str(), error.c_str());
        return printVerifyRejected("bad_file");
    }
    if (rec.inputs.empty() || rec.hashes.size() != rec.inputs.size()) return printVerifyRejected("empty");
    if (rec.inputs.size() > options.verifyMaxTicks) return printVerifyRejected("too_many_ticks");
    if (rec.contentHash != contentHash) return printVerifyRejected("content_mismatch");

    const u32 ticks = static_cast<u32>(rec.inputs.size());
    auto world = std::make_unique<World>();
    start(*world, rec.match, options.physicsThreads);
    u32 firstMismatch = 0xFFFFFFFFu;
    u64 hash = 0;
    for (u32 t = 0; t < ticks; ++t) {
        world->step(rec.inputs[t]);
        hash = world->hash();
        if (hash != rec.hashes[t] && firstMismatch == 0xFFFFFFFFu) firstMismatch = t;
    }
    const bool ok = firstMismatch == 0xFFFFFFFFu;
    char first[16] = "-", recorded[24] = "-";
    if (!ok) {
        std::snprintf(first, sizeof first, "%u", firstMismatch);
        std::snprintf(recorded, sizeof recorded, "%016llx", static_cast<unsigned long long>(rec.hashes[firstMismatch]));
    }
    std::printf("VERIFY status=%s reason=%s ticks=%u final_tick=%u hash=%016llx first_mismatch=%s recorded_hash=%s\n",
                ok ? "ok" : "mismatch", ok ? "none" : "hash_mismatch", ticks, ticks - 1,
                static_cast<unsigned long long>(hash), first, recorded);
    std::fflush(stdout);
    return ok ? 0 : 2;
}

// The line of a round that finished on this tick (game/Rounds.h), if the game reports rounds
template <class Game, class World>
void printRound(RoundLog& log, u32 tick, const World& world) {
    if constexpr (requires(RoundInfo& info) { Game::round(world, info); }) {
        RoundInfo info;
        Game::round(world, info);
        if (const std::string line = log.afterTick(tick, info); !line.empty()) std::printf("%s\n", line.c_str());
    }
}

// What happened, by kind, for the balance runs: read from the events the World pushed for the view in this tick
// (world.events, an item with a MEALKIT_ENUM `kind` and optionally `player`). Nothing to add in the game.
template <class World>
class EventCount {
public:
    void afterTick(const World& world) {
        if constexpr (kCounts) {
            for (const auto& e : world.events) {
                const size_t kind = static_cast<size_t>(e.kind);
                if (kind >= m_counts.size()) m_counts.resize(kind + 1);
                ++m_counts[kind].total;
                if constexpr (requires { e.player; })
                    if (static_cast<u32>(e.player) < session::kMaxPlayers) ++m_counts[kind].players[static_cast<u32>(e.player)];
            }
        }
    }
    // "EVENT <kind> <times> <times of player 0>,<of player 1>,..." for every kind of the enum, also those that never happened
    void print(u32 players) const {
        if constexpr (kCounts) {
            using Kind = std::remove_cvref_t<decltype(std::declval<const World&>().events.begin()->kind)>;
            const std::vector<std::string>& names = reflect::valueOf<Kind>().enumNames;
            for (size_t kind = 0; kind < names.size(); ++kind) {
                const Count count = kind < m_counts.size() ? m_counts[kind] : Count{};
                std::string each;
                for (u32 p = 0; p < players; ++p) each += (p ? "," : "") + std::to_string(count.players[p]);
                std::printf("EVENT %s %llu %s\n", names[kind].c_str(), static_cast<unsigned long long>(count.total), each.c_str());
            }
        }
    }

private:
    static constexpr bool kCounts = requires(const World& w) { requires std::is_enum_v<std::remove_cvref_t<decltype(w.events.begin()->kind)>>; };
    struct Count {
        u64 total = 0;
        u64 players[session::kMaxPlayers] = {};
    };
    std::vector<Count> m_counts;
};

// "PICK <player> <field> <value>" for what each player started with, if the game names its type (LoadoutType)
template <class Game>
void printPicks(const MatchInfo& match) {
    if constexpr (requires { typename Game::LoadoutType; }) {
        const reflect::TypeInfo& type = reflect::typeOf<typename Game::LoadoutType>();
        for (u32 p = 0; p < match.playerCount; ++p) {
            typename Game::LoadoutType loadout{};
            readLoadout(match, p, loadout); // not sent: the defaults, which is what the game starts the player with
            for (const reflect::FieldInfo& f : type.fields) {
                const void* at = reinterpret_cast<const u8*>(&loadout) + f.offset;
                if (const std::string value = reflect::formatScalar(*f.value, at); !value.empty())
                    std::printf("PICK %u %s %s\n", p, f.name, value.c_str());
            }
        }
    }
}

// A fixed scramble of seed and player, so the same seed varies the same way on every PC
inline u32 balanceVariation(u64 seed, u32 player) {
    u64 x = seed * 0x9E3779B97F4A7C15ull + player * 0xBF58476D1CE4E5B9ull + 1;
    x = (x ^ (x >> 30)) * 0x94D049BB133111EBull;
    return static_cast<u32>(x >> 33);
}

// --bots <n>: one World with n scripted players, without a session, as fast as it runs. The players get the match start data
// Game::botLoadout gives them; Game::botCommands (debug commands that keep the command channel tested) are left out.
// --vary: scripted bots that don't look at the match would play every seed the same, so each seed starts their script at another
// tick (up to 10 s at 60 Hz) and hands Game::botLoadout another player number, which moves the choices between the seats.
template <class Game, class World, class Start>
int runBots(const MatchOptions& options, u64 seed, Start&& start) {
    using State = std::remove_cvref_t<decltype(std::declval<World&>().state)>;
    MatchInfo match;
    match.seed = seed;
    match.playerCount = std::clamp(options.bots, 1u, static_cast<u32>(session::kMaxPlayers));
    match.matchData = options.matchData;
    match.loadouts.resize(match.playerCount);
    if constexpr (requires(session::LocalSession& s) { Game::botLoadout(u8{0}, s); }) {
        for (u32 p = 0; p < match.playerCount; ++p) {
            session::LocalSession chooser; // only carries the choice
            const u32 as = options.vary ? (p + static_cast<u32>(seed % session::kMaxPlayers)) % session::kMaxPlayers : p;
            Game::botLoadout(static_cast<u8>(as), chooser);
            if (chooser.startOffline(seed, options.matchData)) match.loadouts[p] = chooser.loadout(chooser.localPlayer());
        }
    }
    auto world = std::make_unique<World>();
    start(*world, match, options.physicsThreads);
    HashLog hashLog;
    if (!options.hashLogPath.empty() && !hashLog.open(options.hashLogPath)) return 1;
    MEALKIT_INFO("Headless match: %u bot(s), match data %u", match.playerCount, match.matchData);
    if (options.finalState) printPicks<Game>(match);
    u32 shift[session::kMaxPlayers] = {};
    if (options.vary)
        for (u32 p = 0; p < match.playerCount; ++p) shift[p] = balanceVariation(seed, p) % 600u;
    RoundLog rounds;
    EventCount<World> events;
    for (u32 t = 0; t <= options.exitTick; ++t) {
        session::TickInputs inputs;
        for (u32 p = 0; p < match.playerCount; ++p) {
            const u8 player = static_cast<u8>(p);
            if constexpr (requires { Game::botInput(t, player, std::as_const(*world)); })
                inputs.players[p] = Game::botInput(t, player, std::as_const(*world));
            else inputs.players[p] = Game::botInput(t + shift[p], player);
        }
        world->step(inputs);
        if (!options.hashLogPath.empty()) hashLog.write(t, world->hash());
        if (options.finalState) {
            printRound<Game>(rounds, t, *world);
            events.afterTick(*world);
        }
    }
    hashLog.close();
    printFinal(options.exitTick, world->hash(), false);
    if (options.finalState) events.print(match.playerCount);
    if (options.finalState) printFinalState(reflect::typeOf<State>(), &world->state);
    std::fflush(stdout);
    return 0;
}

template <class Game>
int runHeadless(int argc, char** argv) {
    using World = typename Game::World;
    using Tuning = typename Game::TuningType;
    using GameProject = decltype(headlessGameProjectSettings<Game>());
    constexpr bool kHasGameProject = !std::is_same_v<GameProject, std::monostate>;

    log::setDialogs(false);
    useBuildProjectDirectory(MEALKIT_THIS_BUILD);
    MatchOptions options;
    if (!parseGameArgs(argc, argv, options, nullptr)) {
        printGameUsage(nullptr, true);
        return 1;
    }
    if (options.writeKinds) {
        if (projectRoot().empty()) {
            MEALKIT_ERROR("--write-kinds: no project folder");
            return 1;
        }
        const std::string path = projectRoot() + "/build/editor/kinds.txt";
        const std::string systemsPath = projectRoot() + "/build/editor/systems.txt";
        if (!scene::writeObjectKinds(path, &reflect::moduleObjectTypes()) ||
            !scene::writeSystems(systemsPath, &systems::moduleSystems()))
            return 1;
        std::printf("Wrote %s and %s\n", path.c_str(), systemsPath.c_str());
        return 0;
    }
#ifdef MEALKIT_VIEW_SYSTEMS // systems of modules' view code, which this exe is built without (cmake/MealKit.cmake)
    systems::registerElsewhere(MEALKIT_VIEW_SYSTEMS);
#endif
    MEALKIT_INFO("CPU: %s", cpuName().c_str()); // for recording determinism on other PCs
    GameTypes types;
    types.objectTypes = &reflect::moduleObjectTypes();
    types.tuningType = &reflect::typeOf<Tuning>();
    if constexpr (kHasGameProject) types.projectSettingsType = &reflect::typeOf<GameProject>();
    types.tables = &reflect::moduleTables();
    if (options.checkFiles) return checkDataFiles(types, systems::moduleSystems());
    asset::ModelCache models; // CPU data only (no renderer)
    Scenario scenarioFile;
    if (!options.testPath.empty()) {
        std::string error;
        if (!loadScenario(options.testPath, scenarioFile, error, options.updateExpected)) {
            MEALKIT_ERROR("Cannot read scenario %s: %s", options.testPath.c_str(), error.c_str());
            return 1;
        }
        // The scenario decides the match: the solo offline bot, or its input recording
        options.mode = MatchOptions::Mode::Offline;
        options.seed = scenarioFile.seed;
        if (!scenarioFile.scene.empty()) { // an asset path (scenes/x.scene); a missing scene fails instead of quietly using the start scene
            options.scenePath = findAssetFile(scenarioFile.scene);
            if (options.scenePath.empty()) {
                MEALKIT_ERROR("%s: scene %s not found in assets", options.testPath.c_str(), scenarioFile.scene.c_str());
                return 1;
            }
        }
        options.replayInputsPath = scenarioFile.inputs;
    }
    MatchData data;
    if (!loadMatchData(types, {options.scenePath, options.tuningPath}, models, data)) return 1;
    options.inputDelay = msToTicks(options.inputDelayMs); // after the tick rate (project setting) is known
    const Tuning& tuning = *static_cast<const Tuning*>(data.tuning.data());
    if constexpr (kHasGameProject)
        if constexpr (requires { Game::defaults(options, std::declval<const GameProject&>()); })
            Game::defaults(options, *static_cast<const GameProject*>(data.gameProject.data()));
    const scene::Scene flatScene = scene::flattened(data.scene);

    auto start = [&](World& world, const MatchInfo& match, u32 physicsThreads) {
        Game::startWorld(world, match, tuning, flatScene, models, physicsThreads);
    };
    if (options.bakeNavMesh || options.checkNavMesh) {
        if constexpr (requires(World& w, std::vector<Vec3>& t) { w.physics.staticTriangles(t); }) {
            scene::Scene unnamed = flatScene;
            unnamed.name.clear(); // the match starts without the file that is being replaced
            MatchInfo match;
            match.seed = 1;
            match.playerCount = 1;
            match.matchData = options.matchData;
            match.loadouts.resize(1);
            auto world = std::make_unique<World>();
            Game::startWorld(*world, match, tuning, unnamed, models, options.physicsThreads);
            return bakeSceneNavMesh(world->physics, data.scene.name, data.project.settings.navmesh, options.checkNavMesh);
        } else {
            MEALKIT_ERROR("--bake-navmesh: this game's World has no `physics` (physics::PhysicsWorld) to read the collision from");
            return 1;
        }
    }
    std::unique_ptr<ScenarioRun> scenario;
    if (!options.testPath.empty()) { // after loading: tick times in seconds need the project's tick rate
        using State = std::remove_cvref_t<decltype(std::declval<World&>().state)>;
        scenario = std::make_unique<ScenarioRun>(scenarioFile, reflect::typeOf<State>(), options.updateExpected);
        if (scenarioFile.ticks) options.exitTick = scenarioFile.ticks - 1;
        else if (scenarioFile.inputs.empty()) options.exitTick = std::max(scenario->lastCheckTick(), 1u);
        else options.exitTick = 0; // whole recording
    }
    if (!options.verifyJobPath.empty()) return verifyHeadless<World>(options, data.contentHash, start);
    if (!options.replayInputsPath.empty())
        return replayHeadless<World>(options, data.contentHash, start, scenario.get());
    if (options.gym) return gym::run<Game, World>(options, start);
    if (options.exitTick == 0 && !options.dedicated) {
        MEALKIT_ERROR("Headless runs need --exit-tick <t> (or --replay-inputs <file>)");
        return 1;
    }

    if (options.bots) return runBots<Game, World>(options, options.seed ? options.seed : static_cast<u64>(std::time(nullptr)), start);

    HeadlessSession session;
    session.setContentHash(data.contentHash);
    if (!options.playerName.empty()) session.setLocalName(options.playerName);
    const BuildInfo build = MEALKIT_THIS_BUILD; // expanded in the game's Headless.cpp (build info header)
#if MEALKIT_HAS_NET
    session.setAcceptOtherBuilds(options.anyBuild);
    session.setConditions({options.netLagMs, options.netJitterMs, options.netLossPercent});
    session.setEncryption(data.project.settings.netEncrypt);
    session.setBuild(build.simVersion, build.gameVersion);
    session.setContentParts(data.contentParts);
#endif
    MEALKIT_INFO("Build: version %s, commit %s, simulation %016llx, %s", build.gameVersion, build.commit,
                 static_cast<unsigned long long>(build.simVersion), session::determinismGroup());
    session::AutoDelay autoDelay = autoDelayOf(data.project.settings, 1000.0f / static_cast<f32>(reflect::tickRate()));
    autoDelay.enabled = autoDelay.enabled && !options.delayGiven; // --delay: fixed
#if MEALKIT_HAS_NET
    session.setAutoDelay(autoDelay);
    session.setAwayPause(data.project.settings.awayPauseSeconds);
#endif
    if (options.localPlayers != 1 && (options.localPlayers > std::max(1u, options.maxPlayers) || !session.setLocalPlayers(options.localPlayers))) {
        MEALKIT_ERROR("--local-players %u: this game has room for %u on one PC", options.localPlayers, std::min(options.maxPlayers, session::kMaxLocalPlayers));
        return 1;
    }
    const u64 seed = options.seed ? options.seed : static_cast<u64>(std::time(nullptr));
    auto loadout = [&] {
        if (options.dedicated) return; // the server plays nobody
        if constexpr (requires { Game::botLoadout(u8{0}, session); }) Game::botLoadout(session.localPlayer(), session);
    };
    loadout(); // solo starts right when the session opens, so before that
    options.relayGame = data.project.settings.name;
#ifdef MEALKIT_GAME_NAME // the game's own targets (the same fallback as the window, whose module has the target's name)
    if (options.relayGame.empty()) options.relayGame = MEALKIT_GAME_NAME;
#endif
    if (!startHeadlessSession(session, options, seed)) return 1;

    PlayOptions play;
    play.bot = true;
    play.exitTick = options.exitTick;
    play.physicsThreads = options.physicsThreads;
    play.tuningPath = options.tuningPath;
    play.shadow = options.shadow;
    play.hashLogPath = options.hashLogPath;
    play.recordInputsPath = options.recordInputsPath;
    play.desyncDumpDir = desyncDumpFolder(userFolder(data.project.settings));
    play.desyncTestTick = options.desyncTestTick;

    Simulation<World> sim;
    const bool offline = options.mode == MatchOptions::Mode::Offline;
    // Solo runs without rest. With networking, sleeps 1ms only when no tick advanced this iteration (waiting for input).
    // Busy waiting would steal time from the physics worker threads of multiple peers on PCs with few cores (CI runners).
    // Dedicated server (docs/DECISIONS.md 2026-11-25): starts by itself once the minimum has joined, one match per process
    // (exits when the match is running and the last client has left; --exit-tick still ends it earlier)
    const u32 autoStart = options.autoStart ? options.autoStart : options.maxPlayers;
    bool clientSeen = false;
    const f64 frameDt = static_cast<f64>(tickDt()) * Simulation<World>::kCatchUpTicks; // catch up as much as possible at once
    int exitCode = 0;
    RoundLog rounds;
    u32 scenarioTick = 0; // ticks executed (onTick runs once per tick, from tick 0)
    f64 exitDeadline = 0.0;
    for (;;) {
        const f64 now = nowSeconds();
        if (exitDeadline > 0.0 && now >= exitDeadline) break;
        session.update(now);
        if (session.state() == session::SessionState::Lobby) loadout();
        if (session.isHost() && session.state() == session::SessionState::Lobby && session.lobbyPlayerCount() >= autoStart)
            session.startMatch(seed, options.matchData);
        if (options.dedicated && sim.started() && exitDeadline == 0.0) {
            const bool anyClient = (session.connectedMask() & ~1u) != 0;
            clientSeen = clientSeen || anyClient;
            if (clientSeen && !anyClient) {
                MEALKIT_INFO("Dedicated server: the last client left, closing the match");
                std::fflush(stdout);
                break;
            }
        }
        if (session.state() == session::SessionState::Ended && exitDeadline == 0.0) {
            MEALKIT_ERROR("Session ended before the exit tick: %s", session.endReason());
            exitCode = 3;
            break;
        }
        if (sim.started() && session.state() == session::SessionState::Connecting) sim.stop(); // was away: into the running match again
        if (!sim.started() && session.state() == session::SessionState::Running) {
            sim.start(play, tickDt(), [&](World& world, u32 physicsThreads) {
                start(world, matchInfo(session), physicsThreads);
            });
            MEALKIT_INFO("Headless match: %u player(s), you are player %u, match data %u", session.playerCount(),
                         session.localPlayer(), session.matchData());
        }
        const u32 tickBefore = sim.started() ? sim.nextTick() : 0;
        sim.update(
            session, frameDt,
            [&](u32 tick, u32 localPlayer) {
                const u8 player = session.localPlayerAt(localPlayer);
                if (options.dedicated) return session::PlayerInput{}; // the session ignores it: the server has no input
                if (player == session::kNoPlayer) return session::PlayerInput{};
                if constexpr (requires { Game::botCommands(tick, player, session); })
                    if (localPlayer == 0) Game::botCommands(tick, player, session);
                return Game::botInput(tick, player);
            },
            [&](const World& world) {
                if (options.finalState && offline) printRound<Game>(rounds, scenarioTick, world);
                if (scenario) scenario->afterTick(scenarioTick, &world.state);
                ++scenarioTick;
            });
#if MEALKIT_HAS_NET
        if (options.awayAtTick && sim.started() && sim.nextTick() >= options.awayAtTick) {
            MEALKIT_WARN("--away-at %u: stopping for %.1f s", options.awayAtTick, options.awaySeconds);
            options.awayAtTick = 0;
            session.setAway(true);
            sleepSeconds(options.awaySeconds);
            session.setAway(false);
        }
#endif
        // Simulated crash: only the first successor host, the moment it passes this tick (later successors don't crash)
        if (options.abortHostTick && session.isHost() && session.hostMigrations() == 1 && sim.started() &&
            tickBefore <= options.abortHostTick && sim.nextTick() > options.abortHostTick) {
            MEALKIT_WARN("--abort-host-at %u: exiting without closing the session", options.abortHostTick);
            std::fflush(stdout);
            std::_Exit(9);
        }
        if (sim.finished() && exitDeadline == 0.0) {
            printFinal(sim.nextTick() - 1, sim.world().hash(), session.desynced());
            if (options.query) {
                using State = std::remove_cvref_t<decltype(sim.world().state)>;
                printQuery(sim.nextTick() - 1, sim.world().hash(), session.desynced(), reflect::typeOf<State>(), &sim.world().state,
                           reflect::typeOf<Tuning>(), &tuning, options.queryPaths);
            }
            if (options.finalState) {
                using State = std::remove_cvref_t<decltype(sim.world().state)>;
                printFinalState(reflect::typeOf<State>(), &sim.world().state);
            }
            exitCode = session.desynced() ? 2 : 0;
            if (scenario) {
                const int scenarioCode = scenario->finish(sim.nextTick() - 1);
                if (exitCode == 0) exitCode = scenarioCode;
            }
            if (options.shadow) {
                std::printf("SHADOW %s tick=%u\n", sim.shadow().desynced ? "DESYNC" : "ok", sim.shadow().tick);
                if (sim.shadow().desynced) exitCode = 5;
            }
            std::fflush(stdout);
            exitDeadline = offline ? now : now + 1.0; // exit after giving the other side time to receive the last tick
        }
        const bool idle = exitDeadline > 0.0 || !sim.started() || sim.nextTick() == tickBefore;
        if (!offline && idle) sleepSeconds(0.001);
    }
    session.shutdown();
    return exitCode;
}

} // namespace mealkit::game

// Called when the shipping exe's main receives --headless (defined by MEALKIT_HEADLESS_GAME)
int mealkitHeadlessMain(int argc, char** argv);

// Used once in app/Headless.cpp: MEALKIT_HEADLESS_GAME(sandbox::Headless)
// In the <game>_headless target (MEALKIT_HEADLESS_TARGET) it also becomes main.
#if defined(MEALKIT_HEADLESS_TARGET)
#define MEALKIT_HEADLESS_MAIN_                                                                                         \
    int main(int argc, char** argv) { return mealkitHeadlessMain(argc, argv); }
#else
#define MEALKIT_HEADLESS_MAIN_
#endif
#define MEALKIT_HEADLESS_GAME(GameClass)                                                                               \
    int mealkitHeadlessMain(int argc, char** argv) { return ::mealkit::game::runHeadless<GameClass>(argc, argv); }   \
    MEALKIT_HEADLESS_MAIN_
