// Vendored copy of module-game v0.2.108; change it in that repo (tools\module.ps1 update), not here.
// Unit tests of the game module, built into the engine's mealkit_tests (engine repo builds only; docs/ENGINE_MODULES.md "Tests").
//   mealkit_tests --only game
#include <limits>
#include <atomic>

#include "mealkit/core/SystemRegistry.h"
#include "mealkit/core/Composition.h"
#include "mealkit/core/DetMath.h"
#include "mealkit/core/Hash.h"
#include "mealkit/core/Log.h"
#include "mealkit/core/Memory.h"
#include "mealkit/core/Random.h"
#include "mealkit/game/DataCheck.h"
#include "mealkit/game/GameData.h"
#include "mealkit/game/Gym.h"
#include "mealkit/game/DevCommands.h"
#include "mealkit/game/LiveData.h"
#include "mealkit/game/Rounds.h"
#include "mealkit/game/InputRecord.h"
#include "mealkit/game/MatchService.h"
#include "mealkit/game/ModPack.h"
#include "mealkit/game/Moderation.h"
#include "mealkit/platform/Pack.h"
#include "mealkit/game/Scenario.h"
#include "mealkit/game/Headless.h"
#if MEALKIT_TEST_FRONT // front end (bug reports, audio): not in the Linux/macOS headless build
#include "mealkit/game/EffectWorld.h"
#include "mealkit/game/PhotoMode.h"
#include "mealkit/game/Views.h"
#include "mealkit/game/Frontend.h"
#include "mealkit/game/StageCues.h"
#include "mealkit/asset/ModelCache.h"
#include "mealkit/feedback/Feedback.h"
#if MEALKIT_HAS_AUDIO
#include "mealkit/audio/Audio.h"
#endif
#include "mealkit/game/BugReport.h"
#include "mealkit/platform/ProcessPool.h"
#include <chrono>
#include <thread>
#endif
#include "mealkit/core/Zip.h"
#include "mealkit/game/Loadout.h"
#include "mealkit/game/ProjectSettings.h"
#include "mealkit/game/Save.h"
#include "mealkit/game/Simulation.h"
#include "mealkit/jobs/Jobs.h"
#include "mealkit/core/Clock.h"
#include "mealkit/net/Lockstep.h"
#include "mealkit/net/Secure.h"
#include "mealkit/net/Rooms.h"
#include "mealkit/platform/Socket.h"
#include "mealkit/core/Reflect.h"
#include "mealkit/core/TextFormat.h"
#include "mealkit/physics/PhysicsWorld.h"
#include "mealkit/platform/Input.h"
#include "mealkit/platform/Pack.h"
#include "mealkit/platform/Paths.h"
#include "mealkit/sim/Commands.h"
#include "mealkit/sim/Movement.h"
#include "mealkit/sim/NavGrid.h"
#include "mealkit/sim/Pool.h"
#include "mealkit/sim/TickEvents.h"
#include "mealkit/sim/TickTimer.h"
#if MEALKIT_TEST_UI
#include "../src/mealkit/game/Benchmark.h" // private to the module
#include "mealkit/game/FrameStats.h"
#endif

#include "TestRegistry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

#if MEALKIT_TEST_OPUS
#include "mealkit/audio/Audio.h"
#endif

#if MEALKIT_TEST_FRONT
namespace mealkit::game {
void eventFileNames(std::string_view text, std::vector<std::string>& out); // the cook step's own (src/mealkit/game/Cook.h)
void addVoiceFiles(const std::vector<std::string>& all, const std::vector<std::string>& languages, std::vector<std::string>& refs);
std::vector<std::string> missingClips(std::string_view text, const std::vector<std::string>& all, const std::vector<std::string>& languages = {});
struct SoundCodec { // as in Cook.h
    enum class Kind : u8 { Keep, Vorbis, Opus, Adpcm };
    Kind kind = Kind::Keep;
    u32 value = 0; // Vorbis: quality 1..10. Opus: kbit/s 16..256
    bool operator==(const SoundCodec&) const = default;
};
bool parseSoundCodec(std::string_view text, SoundCodec& out);
enum class CookTarget : u8;
bool cookGame(const std::string& outPack, CookTarget target);
std::string soundCodecText(const SoundCodec& codec);
std::map<std::string, SoundCodec> clipCodecs(std::string_view events, const std::vector<std::string>& all, const SoundCodec& platform, const SoundCodec& music,
                                             std::vector<std::string>& messages);
bool encodeSound(const std::string& wav, const SoundCodec& codec, std::string& out, std::string& error);
}
#endif

using namespace mealkit;

namespace {

MEALKIT_ENUM(ScenarioPhase, u8, Waiting, Playing);
MEALKIT_STRUCT(ScenarioSlot) {
    MEALKIT_FIELD(u32, falls, 0, "");
    MEALKIT_FIELD(bool, connected, false, "");
};
MEALKIT_STRUCT(ScenarioState) {
    MEALKIT_FIELD(ScenarioPhase, phase, ScenarioPhase::Waiting, "");
    MEALKIT_FIELD(f32, height, 0.0f, "");
    MEALKIT_ARRAY(ScenarioSlot, 2, slots, "");
    MEALKIT_FIELD(sim::Pool<ScenarioSlot>, pool, {}, "");
};

TEST_CASE(game, scenario) {
    const std::string path = executableDirectory() + "/test.scenario";
    TEST_CHECK(writeTextFile(path, "# comment\nseed 9\ntick 1 phase == Playing\ntick 1 slots[1].falls == 2\n"
                                   "tick 1 height < 1.5\ntick 1 pool[1].falls != 0\ntick 1 pool[0].falls == 3\n"
                                   "tick 5 phase == Playing\n"));
    game::Scenario sc;
    std::string error;
    TEST_CHECK(game::loadScenario(path, sc, error) && sc.seed == 9 && sc.checks.size() == 6);
    ScenarioState state;
    state.phase = ScenarioPhase::Playing;
    state.height = 1.25f;
    state.slots[1].falls = 2;
    state.pool.init(4);
    state.pool.create();
    ScenarioSlot four;
    four.falls = 4;
    state.pool.create(four);
    game::ScenarioRun run(sc, reflect::typeOf<ScenarioState>(), false);
    TEST_CHECK(run.lastCheckTick() == 5);
    run.afterTick(1, &state);
    // pool[0].falls == 3 fails (0) and tick 5 is never reached
    TEST_CHECK(run.finish(1) == game::kScenarioFailedExit);
    game::ScenarioRun update(sc, reflect::typeOf<ScenarioState>(), true);
    for (u32 t = 0; t <= 5; ++t) update.afterTick(t, &state);
    TEST_CHECK(update.finish(5) == 0);
    TEST_CHECK(game::loadScenario(path, sc, error) && sc.checks[4].expected == "0");
    TEST_CHECK(writeTextFile(path, "tick 1 phase ~ Playing\n") && !game::loadScenario(path, sc, error));
    TEST_CHECK(writeTextFile(path, "seed 1\n") && !game::loadScenario(path, sc, error)); // no checks
    // ...accepted with --update-expected, which writes one == check per top-level scalar of the last tick
    TEST_CHECK(game::loadScenario(path, sc, error, true) && sc.checks.empty());
    game::ScenarioRun fill(sc, reflect::typeOf<ScenarioState>(), true);
    fill.afterTick(0, &state);
    fill.afterTick(1, &state);
    TEST_CHECK(fill.finish(1) == 0);
    TEST_CHECK(game::loadScenario(path, sc, error) && sc.checks.size() == 2 && sc.checks[0].tick == 1 &&
               sc.checks[0].path == "phase" && sc.checks[0].expected == "Playing" && sc.checks[1].path == "height");
    removeFile(path);
}

MEALKIT_STRUCT(TracedState) {
    MEALKIT_FIELD(Vec3, pos, (Vec3{1, 2, 3}), "Position");
    MEALKIT_FIELD(bool, alive, true, "Alive");
    MEALKIT_ARRAY(i32, 2, ammo, "Ammo");
};

// --state-trace writes every kind of value, positions and plain arrays too
TEST_CASE(game, state_trace_values) {
    const std::string path = executableDirectory() + "/test_state.trace";
    const TracedState state;
    std::FILE* file = game::openStateTrace(path);
    TEST_CHECK(file != nullptr);
    if (!file) return;
    game::writeStateTrace(file, 4, reflect::typeOf<TracedState>(), &state);
    std::fclose(file);
    std::string text;
    TEST_CHECK(readTextFile(path, text));
    TEST_CHECK(text == "T 4\npos 1 2 3\nalive 1\nammo[0] 0\nammo[1] 0\n");
    removeFile(path);
}

#if MEALKIT_TEST_FRONT
// Effects at attach points: started while a drawn model holds them, moved along, stopped when it doesn't any more
// What a cutscene plays besides pictures: subtitles for their time, effects that end, and nothing twice
TEST_CASE(game, cutscene_cues) {
    auto stage = std::make_shared<asset::Stage>();
    stage->cues = {{asset::StageCue::Kind::Subtitle, 0.0f, 1.0f, "hello", "Mina"}, {asset::StageCue::Kind::Subtitle, 0.5f, 1.0f, "world", ""},
                   {asset::StageCue::Kind::Effect, 1.0f, 2.0f, "glow", "Lamp"}};
    const std::string oldRoot = projectRoot(), dir = executableDirectory() + "/test_cutscene_cues";
    createDirectories(dir + "/assets/effects");
    setProjectRoot(dir);
    TEST_CHECK(writeTextFile(dir + "/assets/effects/glow.fx", "@format effect 2\n\nemitter a\n  count 1\n  loop yes\n  lifetime 0.1\n  lifetimeRandom 0\n"));
    {
        scene::Scene scene;
        scene.add(scene::kTypeSolid, "Lamp").position = {4, 0, 0};
        feedback::Player player;
        game::StageCues cues;
        asset::StageFrame now{stage, 0.0f, 1};
        cues.update(&now, &scene, player, nullptr);
        TEST_CHECK(cues.subtitles().size() == 1 && cues.subtitles()[0] == (std::pair<std::string, std::string>{"Mina", "hello"}));
        now.seconds = 0.75f;
        cues.update(&now, &scene, player, nullptr);
        TEST_CHECK(cues.subtitles().size() == 2);
        now.seconds = 1.25f;
        cues.update(&now, &scene, player, nullptr);
        player.update(1.0 / 60.0);
        TEST_CHECK(cues.subtitles().size() == 1 && cues.subtitles()[0].second == "world" && player.particleCount() > 0);
        now.seconds = 3.5f;
        cues.update(&now, &scene, player, nullptr);
        for (int i = 0; i < 30; ++i) player.update(1.0 / 60.0);
        TEST_CHECK(cues.subtitles().empty() && player.particleCount() == 0);
        now.seconds = 0.0f, now.serial = 2; // starts again
        cues.update(&now, &scene, player, nullptr);
        TEST_CHECK(cues.subtitles().size() == 1);
        cues.update(nullptr, &scene, player, nullptr); // stopped
        TEST_CHECK(cues.subtitles().empty());
    }
    setProjectRoot(oldRoot);
}

// Effects placed in a level: played where the object is (also under a moved parent), until it is hidden or gone, and anew after the player was cleared
TEST_CASE(game, scene_effects_held) {
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_placed";
    createDirectories(dir + "/assets/effects");
    setProjectRoot(dir);
    TEST_CHECK(writeTextFile(dir + "/assets/effects/glow.fx", "@format effect 2\n\nemitter a\n  count 1\n  loop yes\n  lifetime 1\n  lifetimeRandom 0\n"));
    scene::Scene level;
    const u32 groupId = level.add(scene::kTypeGroup, "Camp").id;
    scene::Entity& fire = level.add(scene::kTypeEffect, "Fire");
    fire.parent = groupId;
    fire.fields = {{"effect", "glow"}};
    level.add(scene::kTypeEffect, "Empty"); // no effect picked: nothing
    feedback::Player player;
    mealkit::game::AttachedEffects effects(player, {});
    const auto frames = [&](int n, const std::function<bool(const scene::Entity&)>& hidden = {}) {
        for (int i = 0; i < n; ++i) {
            mealkit::game::holdSceneEffects(effects, level, hidden);
            effects.update();
            player.update(1.0 / 60.0);
        }
    };
    frames(5);
    TEST_CHECK(effects.count() == 1 && player.particleCount() > 0);
    frames(120, [](const scene::Entity&) { return true; });
    TEST_CHECK(effects.count() == 0 && player.particleCount() == 0);
    frames(5);
    player.clear();
    effects.reset();
    frames(5);
    TEST_CHECK(effects.count() == 1 && player.particleCount() > 0);
    setProjectRoot(oldRoot);
}

TEST_CASE(game, attached_effects_held) {
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_attached";
    createDirectories(dir + "/assets/effects");
    setProjectRoot(dir);
    for (const char* name : {"glow", "other"}) TEST_CHECK(writeTextFile(dir + "/assets/effects/" + name + ".fx", "@format effect 2\n\nemitter a\n  count 1\n  loop yes\n  lifetime 0.1\n  lifetimeRandom 0\n"));
    feedback::Player player;
    mealkit::game::AttachedEffects effects(player, [](const std::string& file) { return file == "fx/a.png" ? 5u : ~0u; });
    asset::EffectSink& sink = effects;
    for (int i = 0; i < 20; ++i) {
        sink.hold(1, "glow", {static_cast<f32>(i), 0, 0}, {});
        effects.update();
        player.update(1.0 / 60.0);
    }
    TEST_CHECK(effects.count() == 1 && sink.picture("fx/a.png") == 5u);
    sink.hold(1, "other", {20, 0, 0}, {}); // the file's line changed
    effects.update();
    TEST_CHECK(effects.count() == 1);
    for (int i = 0; i < 30; ++i) {
        effects.update();
        player.update(1.0 / 60.0);
    }
    TEST_CHECK(effects.count() == 0 && player.particleCount() == 0);
    setProjectRoot(oldRoot);
}
#endif

#if MEALKIT_TEST_FRONT
// Keyboard in a menu: the focus keeps moving after the first arrow, Enter presses, and the game gets none of the keys
TEST_CASE(game, frontend_menu_keys) {
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_frontend_menu";
    createDirectories(dir + "/assets/ui");
    TEST_CHECK(writeTextFile(dir + "/assets/input.bindings", "@format bindings 1\naction jump\n  keys Down Enter\naction ui.up\n  keys Up\naction ui.down\n  keys Down\n"
                                                             "action ui.left\n  keys Left\naction ui.right\n  keys Right\naction ui.confirm\n  keys Enter\naction ui.back\n  keys Escape\n"));
    TEST_CHECK(writeTextFile(dir + "/assets/ui/menu.ui", "board menu 100 200\n  navigation\n  firstFocus a\n"
                                                         "  frame a\n    pos 0 0\n    size 100 20\n    button x\n  end\n"
                                                         "  frame b\n    pos 0 50\n    size 100 20\n    button y\n  end\n"
                                                         "  frame c\n    pos 0 100\n    size 100 20\n    button z\n  end\nend\n"));
    setProjectRoot(dir);
    {
        Window window;
        render::Renderer renderer;
        asset::ModelCache models;
        game::MatchService match;
        feedback::Player feedback;
#if MEALKIT_HAS_AUDIO
        audio::Engine audio;
#endif
        game::Frontend front;
        game::FrontendConfig config;
        config.feedback = &feedback;
#if MEALKIT_HAS_AUDIO
        config.audio = &audio;
#endif
        config.projectLanguage = "en";
        front.init(config);
        game::GameContext ctx = front.context(window, renderer, models, match);
        ctx.viewport = {0.0f, 0.0f, 100.0f, 200.0f};
        const ui::ScreenId menu = front.ui().open("ui/menu.ui");
        ScenarioState vm; // a screen shows once it has a view model
        front.ui().bind(menu, vm);
        front.ui().layout(ctx.viewport); // what a render would do
        Input in;
        f64 now = 0.0;
        bool gameKeys = false;
        std::string pressed;
        const auto frame = [&] {
            ctx.keyboardAllowed = ctx.mouseAllowed = true;
            front.update(now += 0.016, 0.016, in, false, ctx);
            for (const ui::Action& a : front.ui().actions()) pressed = a.name;
            gameKeys = gameKeys || ctx.actions.down("jump");
            in.beginFrame();
        };
        const auto tap = [&](u8 k) {
            in.setKey(k, true);
            frame(), frame();
            in.setKey(k, false);
            frame(), frame();
        };
        frame();
        tap(key::Down);
        const std::string first = front.ui().info(menu).focus;
        gameKeys = false; // the first press came before the menu had the focus
        tap(key::Down);
        const std::string second = front.ui().info(menu).focus;
        TEST_CHECK(!first.empty() && !second.empty() && first != second);
        tap(key::Enter);
        TEST_CHECK(pressed == (second == "b" ? "y" : "z"));
        TEST_CHECK(!gameKeys);
        // Enter on a screen that shows no focus yet (a dialogue line) isn't the game's either, also when it closes the screen
        front.ui().close(menu);
        frame(), frame();
        const ui::ScreenId line = front.ui().open("ui/menu.ui");
        front.ui().bind(line, vm);
        front.ui().layout(ctx.viewport);
        frame();
        pressed.clear();
        gameKeys = false;
        in.setKey(key::Enter, true);
        frame(), frame();
        TEST_CHECK(pressed == "x");
        front.ui().close(line);
        frame(), frame(), frame();
        TEST_CHECK(!gameKeys);
        in.setKey(key::Enter, false);
        frame();
        in.setKey(key::Enter, true);
        frame();
        TEST_CHECK(gameKeys); // the screen is gone
    }
    setProjectRoot(oldRoot);
}

// On-screen controls: two thumbs are a gamepad, a finger beside them looks around, and a menu in front takes the finger
TEST_CASE(game, touch_controls) {
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_touch_controls";
    createDirectories(dir + "/assets/ui");
    TEST_CHECK(writeTextFile(dir + "/assets/input.bindings", "@format bindings 1\naction move Axis2\n  pad LeftStick\naction jump\n  pad A\n"
                                                             "action turn Delta2\n  pad RightStick\n  rate 500\naction menu\n  keys F10\n"));
    TEST_CHECK(writeTextFile(dir + "/assets/ui/touch.ui", "board touch 1000 500\n"
                                                          "  frame LeftStick\n    pos 0 300\n    size 200 200\n    fill #FFFFFF80\n    frame knob\n      size 20 20\n      offsetField leftX leftY\n    end\n  end\n"
                                                          "  frame A\n    pos 800 400\n    size 100 100\n    fill #FFFFFF80\n  end\nend\n"));
    TEST_CHECK(writeTextFile(dir + "/assets/ui/menu.ui", "board menu 1000 500\n  frame panel\n    pos 700 300\n    size 300 200\n    fill #000000FF\n  end\nend\n"));
    setProjectRoot(dir);
    {
        ui::System sys;
        sys.init(nullptr, nullptr);
        input::Actions actions;
        actions.load();
        game::TouchControls touch;
        Input in;
        in.setTouch(true);
        PadState real;
        real.connected = true; // a gamepad nobody uses changes nothing
        const auto frame = [&] {
            ui::FrameInput f;
            f.input = &in;
            f.actions = &actions;
            sys.update(f, {0, 0, 1000, 500}, 0.016);
            touch.update(sys, in, real, true);
            sys.layout({0, 0, 1000, 500});
            actions.addLook(touch.look());
            actions.update(in, touch.pad(), false, false, 0.016);
            in.beginFrame();
        };
        frame();
        TEST_CHECK(touch.active() && !actions.down("jump"));
        in.setMousePosition(100, 400); // the first finger on the middle of the stick, the second on A
        in.setMouse(MouseButton::Left, true);
        in.setFinger(3, 850, 450);
        frame();
        TEST_CHECK(actions.pressed("jump") && length(actions.axis2("move")) == 0.0f);
        in.setMousePosition(100, 100); // far over the edge: full tilt, up
        in.liftFinger(3);
        in.setFinger(4, 500, 100);
        frame();
        TEST_CHECK(!actions.down("jump") && std::fabs(actions.axis2("move").y - 1.0f) < 1e-5f);
        TEST_CHECK(length(actions.axis2("turn")) == 0.0f);
        in.setFinger(4, 510, 95);
        frame();
        TEST_CHECK(std::fabs(actions.axis2("turn").x - 30.0f) < 1e-3f && std::fabs(actions.axis2("turn").y - 15.0f) < 1e-3f);
        frame(); // it rests
        TEST_CHECK(length(actions.axis2("turn")) == 0.0f && actions.axis2("move").y > 0.99f);
        in.liftFinger(4);
        in.setMouse(MouseButton::Left, false);
        frame();
        TEST_CHECK(length(actions.axis2("move")) == 0.0f);

        // A text names the on-screen button, and drops the brackets around an action that has none
        TEST_CHECK(writeTextFile(dir + "/assets/ui/hint.ui", "board hint 1000 500\n  text jump\n    content Jump (<action:jump>)\n  end\n  text other\n    content Turn (<action:menu>)\n  end\nend\n"));
        const ui::ScreenId hint = sys.open("ui/hint.ui", 0);
        ScenarioState hintVm;
        sys.bind(hint, hintVm);
        frame(), frame();
        TEST_CHECK(sys.runtime().textOf(hint, "jump") == "Jump (<cap:A>)" && sys.runtime().textOf(hint, "other") == "Turn");
        sys.close(hint);

        const ui::ScreenId menu = sys.open("ui/menu.ui", 0); // same layer, drawn later
        ScenarioState vm; // a screen shows once it has a view model
        sys.bind(menu, vm);
        frame(), frame();
        in.setFinger(5, 850, 450);
        frame();
        TEST_CHECK(!actions.down("jump"));
        in.liftFinger(5);
        sys.close(menu);
        frame(), frame();
        in.setFinger(6, 850, 450);
        frame();
        TEST_CHECK(actions.down("jump"));
        in.liftFinger(6);
        real.buttons = pad::B;
        frame();
        TEST_CHECK(!touch.active()); // the real gamepad plays
        real.buttons = 0;
        frame();
        TEST_CHECK(!touch.active());
        in.setFinger(7, 850, 450);
        frame();
        TEST_CHECK(touch.active());
        touch.update(sys, in, real, false);
        TEST_CHECK(!touch.active() && !touch.pad().connected);
    }
    setProjectRoot(oldRoot);
}
#endif

// Files of a kind only a source module knows (assets/<module>/) are in the content hash; a module named like an engine kind folder
// doesn't pull that whole folder in
TEST_CASE(game, module_kind_files_hashed) {
    const std::string dir = executableDirectory() + "/test_module_kinds", before = projectRoot();
    const auto put = [&](const std::string& rel, const std::string& text) {
        createDirectories(dir + "/" + rel.substr(0, rel.find_last_of('/')));
        writeTextFile(dir + "/" + rel, text);
    };
    put("modules/chart/module.txt", "name chart\n");
    put("modules/effects/module.txt", "name effects\n");
    put("assets/chart/boss.chart", "state a\n");
    put("assets/effects/hit.fx", "x\n");
    setProjectRoot(dir);
    TEST_CHECK(game::moduleKindFolders() == std::vector<std::string>{"chart"});
    const u64 first = game::hashSimFiles();
    put("assets/effects/hit.fx", "y\n");
    TEST_CHECK(game::hashSimFiles() == first);
    put("assets/chart/boss.chart", "state a\r\n");
    TEST_CHECK(game::hashSimFiles() == first);
    put("assets/chart/boss.chart", "state b\n");
    TEST_CHECK(game::hashSimFiles() != first);
    setProjectRoot(before);
}

namespace {
MEALKIT_STRUCT(CheckedTuning) {
    MEALKIT_FIELD(mealkit::f32, speed, 7.0f, "Speed");
    MEALKIT_FIELD(mealkit::u32, lives, 3, "Lives");
};
} // namespace

// --check-files: findings carry the line and tell a name that is gone from a value that doesn't fit
TEST_CASE(game, data_files_checked) {
    const std::vector<mkcontract::Finding> found = game::checkTuningText(
        reflect::typeOf<CheckedTuning>(), "# mine\r\n@format tuning 1\r\nspeed 8\r\n\r\nspeeed 9\r\nlives many\r\n");
    TEST_CHECK(found.size() == 2);
    if (found.size() == 2) {
        TEST_CHECK(found[0].line == 5 && !found[0].error && found[0].text.find("did you mean 'speed'") != std::string::npos);
        TEST_CHECK(found[1].line == 6 && found[1].error && found[1].text.find("many") != std::string::npos);
    }

    const std::string dir = executableDirectory() + "/test_check_files", before = projectRoot();
    createDirectories(dir + "/assets");
    setProjectRoot(dir);
    const auto compose = [&](const char* text) {
        writeTextFile(dir + "/assets/game.compose", text);
        return game::checkComposition({}, nullptr);
    };
    std::vector<mkcontract::CheckedFile> files = compose("@format compose 1\nkind Crate\n    use nothere\norder\n    nothere\n");
    TEST_CHECK(files.size() == 1 && files[0].file == "assets/game.compose" && files[0].failed() && files[0].findings[0].line == 3);
    files = compose("@format compose 1\nkind Crate\n    wrong\n"); // a mistake of the text
    TEST_CHECK(files.size() == 1 && files[0].findings.size() == 1 && files[0].findings[0].line == 3 && files[0].findings[0].text.find("assets/") == std::string::npos);
    setProjectRoot(before);
}

#if MEALKIT_TEST_FRONT
// The cook step finds clips with spaces in their names, where the mixer reads them to the end of the line
TEST_CASE(game, cook_event_file_names) {
    std::vector<std::string> names;
    game::eventFileNames("@format audio-events 3\r\n# clip old sounds/not this.wav\r\n\r\nevent step\r\nclip hard  sounds/step wood (old).wav \r\n"
                         "volume 0.5\nroom.ir assets/sounds\\big hall.wav\nclips sounds/a.wav sounds/b.wav\nbus sfx\nclip last sounds/last one.wav",
                         names);
    const auto has = [&](const char* name) { return std::find(names.begin(), names.end(), name) != names.end(); };
    TEST_CHECK(has("sounds/step wood (old).wav") && has("sounds/big hall.wav") && has("sounds/last one.wav"));
    TEST_CHECK(!has("sounds/not this.wav") && !has("this.wav") && !has("sfx")); // a comment, and a word that is no file (it could be a folder)
}

// A clip in voices/ brings the recording of every language, or of those the project ships
TEST_CASE(game, cook_voices) {
    const std::vector<std::string> all = {"sounds/a.wav", "voices/en/guard/hurt.wav", "voices/ko/guard/hurt.wav", "voices/ko/guard/other.wav", "voices/old.wav"};
    using Names = std::vector<std::string>;
    Names refs = {"sounds/a.wav", "voices/guard/hurt.wav"};
    game::addVoiceFiles(all, {}, refs);
    TEST_CHECK(refs == Names({"sounds/a.wav", "voices/guard/hurt.wav", "voices/en/guard/hurt.wav", "voices/ko/guard/hurt.wav"}));
    refs = {"voices/guard/hurt.wav"};
    game::addVoiceFiles(all, {"ko"}, refs);
    TEST_CHECK(refs == Names({"voices/guard/hurt.wav", "voices/ko/guard/hurt.wav"}));
    refs = {"sounds/a.wav", "voices/old.wav"};
    game::addVoiceFiles(all, {}, refs);
    TEST_CHECK(refs.size() == 2); // named as it is
    const Names missing = game::missingClips("@format audio-events 3\nevent hurt\nclips voices/guard/hurt.wav voices/old.wav\n# clips sounds/no.wav\n\n"
                                             "event hall\r\nclips sounds/a.wav sounds/big hall.wav\r\nclip one sounds/big hall.wav\n"
                                             "event last\ngrass.clips voices/guard/none.wav", all);
    TEST_CHECK(missing == Names({"event hall: hall.wav", "event hall: sounds/big hall.wav", "event last: voices/guard/none.wav"}));
    const char* other = "event other\nclips voices/guard/other.wav voices/guard/hurt.wav\n"; // other.wav is only Korean
    TEST_CHECK(game::missingClips(other, all, {"en"}) == Names({"event other: voices/guard/other.wav"}) && game::missingClips(other, all, {"en", "ko"}).empty());
    TEST_CHECK(game::missingClips("event wind\nsynth base wind\nbase.tone 400\ncurve storm base.tone 0:250 1:900\nsynth a ui\na.shape sine\n", all).empty()); // no files to miss
}

// Which codec a clip gets: the event's `compress`, its preset's, else the platform's
TEST_CASE(game, cook_sound_codecs) {
    using Codec = game::SoundCodec;
    using Kind = Codec::Kind;
    Codec codec;
    for (const char* text : {"none", "adpcm", "vorbis 1", "vorbis 10", "opus 16", "opus 256"}) TEST_CHECK(game::parseSoundCodec(text, codec) && game::soundCodecText(codec) == text);
    for (const char* text : {"", "auto", "vorbis", "vorbis 0", "vorbis 11", "opus 8", "opus 300", "opus 99999999999", "opus -32", "opus 32 1", "none 1", "mp3 5"})
        TEST_CHECK(!game::parseSoundCodec(text, codec));

    const std::vector<std::string> all = {"sounds/a.wav", "sounds/b.wav", "sounds/both.wav", "sounds/big hall.wav", "sounds/song.wav", "sounds/plain.wav",
                                          "sounds/clash.wav", "sounds/bad.wav", "voices/en/hi.wav", "voices/ko/hi.wav"};
    const char* events = "@format audio-events 3\npreset line\ncompress opus 32\nbus voice\n\npreset loud\nbase line\nvolume 1.5\n\n"
                         "event hi\nbase loud\nclips voices/hi.wav\nsubtitle sub.hi\n\n"
                         "event a\r\nclips sounds\\a.wav\r\ncompress vorbis 3\r\n\n"
                         "event b\nbase line\ncompress auto\nclip one assets/sounds/b.wav\n\n"
                         "event hall\nclip one sounds/big hall.wav\ncompress none\n\n"
                         "event low\nclips sounds/both.wav\ncompress vorbis 2\n\nevent high\nclips sounds/both.wav sounds/song.wav\ncompress vorbis 8\n\n"
                         "event plain\nclips sounds/plain.wav sounds/clash.wav\n\n"
                         "event first\nclips sounds/clash.wav\ncompress opus 64\n\nevent second\nclips sounds/clash.wav\ncompress vorbis 9\n\n"
                         "event bad\nclips sounds/bad.wav\ncompress adpcm\n\n"
                         "music song\nstems sounds/song.wav sounds/clash.wav\n";
    const Codec vorbis{Kind::Vorbis, 5};
    std::vector<std::string> messages;
    auto codecs = game::clipCodecs(events, all, vorbis, vorbis, messages);
    const auto is = [&](const char* clip, const char* text) { return codecs.count(clip) && game::soundCodecText(codecs[clip]) == text; };
    TEST_CHECK(is("voices/en/hi.wav", "opus 32") && is("voices/ko/hi.wav", "opus 32") && is("sounds/a.wav", "vorbis 3") && is("sounds/big hall.wav", "none"));
    TEST_CHECK(is("sounds/both.wav", "vorbis 8") && is("sounds/song.wav", "vorbis 8")); // the best; a stem may have a Vorbis wish of an event
    TEST_CHECK(!codecs.count("sounds/b.wav") && !codecs.count("sounds/plain.wav") && !codecs.count("sounds/bad.wav"));
    TEST_CHECK(!codecs.count("sounds/clash.wav")); // Opus came first, but it is a stem: as music
    TEST_CHECK(messages.size() == 2 && messages[0].find("event bad") == 0 && messages[1].find("sounds/clash.wav: event first wants opus 64, event second vorbis 9") == 0);
    // Opus as the platform's codec: music stays what it was
    codecs = game::clipCodecs(events, all, {Kind::Opus, 64}, vorbis, messages);
    TEST_CHECK(is("sounds/clash.wav", "vorbis 5") && !codecs.count("sounds/plain.wav") && is("sounds/a.wav", "vorbis 3"));
    TEST_CHECK(game::clipCodecs("event a\nclips sounds/a.wav\n\nmusic song\nstems sounds/song.wav\n", all, vorbis, vorbis, messages).empty()); // a file without the key
}

// What only a model's .import names goes along: the model it holds, with that one's own, and a trail's picture
TEST_CASE(game, cook_held_models) {
    const std::string dir = executableDirectory() + "/test_cook_held", models = dir + "/assets/models/", before = projectRoot();
    const f32 corners[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    TEST_CHECK(createDirectories(dir + "/assets/models") && createDirectories(dir + "/assets/scenes") && createDirectories(dir + "/assets/textures"));
    TEST_CHECK(writeTextFile(models + "tri.bin", std::string(reinterpret_cast<const char*>(corners), sizeof(corners))));
    for (const char* name : {"body.gltf", "sword.gltf", "gem.gltf", "unused.gltf"})
        TEST_CHECK(writeTextFile(models + name, R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"buffers":[{"uri":"tri.bin","byteLength":36}],
"bufferViews":[{"buffer":0,"byteLength":36}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}]})"));
    TEST_CHECK(writeTextFile(models + "body.gltf.import", "@format import 1\nattach grip 0 1 0 0 0 0 -\nhold models/sword.gltf grip on Draw off Sheathe stay\n") &&
               writeTextFile(models + "sword.gltf.import", "@format import 1\nattach a 0 0 0 0 0 0 -\nattach b 0 1 0 0 0 0 -\ntrail a b 0.2 #FFFFFF picture textures/slash.png\nhold models/gem.gltf b\n"));
    std::string png("\x89PNG\r\n\x1a\n", 8);
    TEST_CHECK(writeTextFile(dir + "/assets/textures/slash.png", png) && writeTextFile(dir + "/assets/textures/other.png", png));
    TEST_CHECK(writeTextFile(dir + "/mealkit.project", "@format project 1\nname CookHeld\nscene scenes/main.scene\n") &&
               writeTextFile(dir + "/assets/scenes/main.scene", "@format scene 2\n\nentity\nid 1\nname Body\nkind solid\nposition 0 0 0\nrotation 0 0 0 1\nscale 1 1 1\ncolor FFFFFFFF\nflags 0\nmodel models/body.gltf\nend\n"));
    setProjectRoot(dir);
    std::string error;
    const std::string pack = dir + "/held.pak";
    TEST_CHECK(game::cookGame(pack, game::CookTarget{0}) && mountPack(pack, error));
    std::string all;
    for (const std::vector<std::string>& entries : mountedPackEntries())
        for (const std::string& e : entries) all += e + "\n";
    unmountPacks();
    setProjectRoot(before);
    const auto packed = [&](const char* name) { return all.find(name) != std::string::npos; };
    TEST_CHECK(packed("models/body.gltf") && packed("models/sword.gltf") && packed("models/gem.gltf") && packed("textures/slash.png") && !packed("unused.gltf") && !packed("other.png"));
}

// What the encoders make: the same bytes twice, smaller, and a refusal with a reason
TEST_CASE(game, cook_encode_sound) {
    using Codec = game::SoundCodec;
    using Kind = Codec::Kind;
    std::string wav = "RIFF", out, again, error;
    constexpr u32 kRate = 44100, kFrames = 44100;
    const auto put = [&](u32 v, int bytes) {
        for (int i = 0; i < bytes; ++i) wav += static_cast<char>(v >> (8 * i) & 0xFF);
    };
    put(36 + kFrames * 2, 4);
    wav += "WAVEfmt ";
    put(16, 4), put(1, 2), put(1, 2), put(kRate, 4), put(kRate * 2, 4), put(2, 2), put(16, 2);
    wav += "data";
    put(kFrames * 2, 4);
    for (u32 i = 0; i < kFrames; ++i) put(static_cast<u32>(static_cast<i32>(std::sin(static_cast<f64>(i) * 440.0 * 6.283185307179586 / kRate) * 12000.0)), 2);
    TEST_CHECK(game::encodeSound(wav, {}, out, error) && out == wav);
    std::string opusBytes;
    for (const Codec& codec : {Codec{Kind::Vorbis, 5}, Codec{Kind::Adpcm, 0}, Codec{Kind::Opus, 64}}) {
        TEST_CHECK(game::encodeSound(wav, codec, out, error) && game::encodeSound(wav, codec, again, error) && out == again && out.size() < wav.size() / 3);
        if (codec.kind == Kind::Opus) opusBytes = out;
        TEST_CHECK(!game::encodeSound("not a sound", codec, again, error) && !error.empty());
    }
    // One second at 48 kHz: the last page ends at the pre-skip + 48000
    TEST_CHECK(opusBytes.size() > 100 && opusBytes.compare(0, 4, "OggS") == 0 && opusBytes.compare(28, 8, "OpusHead") == 0);
    if (opusBytes.size() <= 100) return;
    const auto byte = [&](size_t at) { return static_cast<u32>(static_cast<u8>(opusBytes[at])); };
    const u32 skip = byte(38) | byte(39) << 8;
    const size_t last = opusBytes.rfind("OggS");
    const u32 end = byte(last + 6) | byte(last + 7) << 8 | byte(last + 8) << 16;
    TEST_CHECK(byte(37) == 1 && skip > 0 && end == skip + 48000 && (byte(last + 5) & 4) != 0);
#if MEALKIT_TEST_OPUS // the runtime plays it, as long as the source was
    TEST_CHECK(audio::Engine::playsOpus());
    const std::string dir = executableDirectory() + "/test_cook_opus", before = projectRoot();
    createDirectories(dir + "/assets/sounds");
    TEST_CHECK(writeTextFile(dir + "/assets/sounds/a.wav", opusBytes) && writeTextFile(dir + "/assets/sounds.events", "@format audio-events 2\n\nevent a\nclips sounds/a.wav\n"));
    setProjectRoot(dir);
    audio::Engine engine;
    audio::EngineDesc desc;
    desc.noDevice = true;
    TEST_CHECK(engine.init(desc));
    const audio::Handle h = engine.play2D("a");
    std::vector<f32> block(480 * engine.channels());
    f32 peak = 0.0f;
    int steps = 0;
    for (; steps < 200 && (steps < 2 || engine.playing(h)); ++steps) {
        engine.update(0.01);
        engine.render(block.data(), 480);
        for (const f32 v : block) peak = std::max(peak, std::fabs(v));
    }
    TEST_CHECK(peak > 0.1f && steps > 95 && steps < 110);
    engine.shutdown();
    setProjectRoot(before);
#endif
}
#endif

#if MEALKIT_TEST_FRONT // mod packs (ModPack.cpp) are front end sources
// --make-mod: a folder of assets/... becomes a mod pack with its manifest; anything outside assets/ and models (which need the cook step) are
// refused; the files the simulation reads are named
#if MEALKIT_HAS_NET
// A LAN room carries the game's own tag, and is announced by whoever is its host after it was passed on (UDP loopback)
TEST_CASE(game, lan_room_tag_and_host) {
    constexpr u16 kPort = 27961;
    game::MatchService host, guest, looking;
    game::MatchServiceConfig config;
    config.gameName = "mealkit_tests lan_room_tag_and_host";
    config.loopbackOnly = true;
    for (game::MatchService* m : {&host, &guest, &looking}) m->init(config);
    const auto pump = [&](auto&& done) {
        const f64 until = nowSeconds() + 8.0;
        while (nowSeconds() < until && !done()) {
            for (game::MatchService* m : {&host, &guest, &looking}) m->update(nowSeconds());
            sleepSeconds(0.001);
        }
        return done();
    };
    host.session().setLocalName("Host");
    guest.session().setLocalName("Guest");
    host.network().setLocalName("Host");
    guest.network().setLocalName("Guest");
    host.setRoomTag("versus");
    guest.setRoomTag("versus");
    looking.setBrowsing(true);
    TEST_CHECK(host.hostDirect(kPort, 2));
    TEST_CHECK(pump([&] { return looking.rooms().size() == 1; }));
    TEST_CHECK(looking.rooms()[0].tag == "versus" && looking.rooms()[0].hostName == "Host" && looking.rooms()[0].players == 1 && looking.rooms()[0].maxPlayers == 2);
    const std::string before = looking.rooms()[0].address;
    TEST_CHECK(guest.join("127.0.0.1:" + std::to_string(kPort)));
    TEST_CHECK(pump([&] { return guest.phase() == game::MatchPhase::Lobby && looking.rooms().size() == 1 && looking.rooms()[0].players == 2; }));
    TEST_CHECK(host.session().passHost(1));
    // The list may hold the old address until it times out: the new host's room has another one
    const auto passed = [&] {
        return std::any_of(looking.rooms().begin(), looking.rooms().end(), [&](const game::RoomEntry& r) { return r.hostName == "Guest" && r.tag == "versus" && r.address != before && r.players == 2; });
    };
    TEST_CHECK(pump([&] { return guest.isHost() && !host.isHost() && passed(); }));
    TEST_CHECK(pump([&] { return looking.rooms().size() == 1 && passed(); })); // the old one is gone
    guest.leave();
    host.leave();
    looking.setBrowsing(false);
}
#endif

#if MEALKIT_HAS_NET
// What a player types to join: six digits are a room code where codes work, and a room that can't be opened or entered is told apart (no relay listens here)
TEST_CASE(game, room_code_failures) {
    game::MatchServiceConfig config;
    config.gameName = "mealkit_tests room_code_failures";
    game::MatchService plain;
    plain.init(config);
    TEST_CHECK(!plain.joinsByCode() && plain.roomCode() == 0 && plain.openFailure() == game::OpenFailure::None);
    config.relayUrl = "ws://127.0.0.1:1";
    game::MatchService match;
    match.init(config);
    TEST_CHECK(match.joinsByCode());
    const auto ended = [&] {
        for (const f64 until = nowSeconds() + 12.0; nowSeconds() < until && match.phase() != game::MatchPhase::Ended; sleepSeconds(0.001)) match.update(nowSeconds());
        return match.phase() == game::MatchPhase::Ended;
    };
    for (const char* code : {"123456", "123 456", " #123-456 "}) {
        TEST_CHECK(match.join(code) && match.usesRelay());
        TEST_CHECK(ended() && match.openFailure() == game::OpenFailure::Join && !match.error().empty());
        match.leave();
        TEST_CHECK(match.phase() == game::MatchPhase::Menu && match.openFailure() == game::OpenFailure::None && match.error().empty());
    }
    TEST_CHECK(match.host() && ended() && match.openFailure() == game::OpenFailure::Host);
    match.leave();
    TEST_CHECK(match.join("127.0.0.1:27962") && !match.usesRelay() && match.phase() == game::MatchPhase::Connecting); // still an address
    match.leave();
}
#endif

#if MEALKIT_HAS_NET
// The connection to the relay breaks in a match: the player goes back into the same room by themselves and is in the running match again. The relay
// here speaks as much of tools/relay.py as one room needs
TEST_CASE(game, relay_connection_breaks) {
    struct Relay {
        struct Member {
            net::TcpStream stream;
            u64 id = 0;
            bool open = false;
            std::vector<u8> in;
        };
        net::TcpListener listener;
        std::vector<std::unique_ptr<Member>> members;
        u64 ids = 0, owner = 0;
        bool refuse = false;

        static void frame(Member& m, u8 opcode, const std::vector<u8>& data) {
            std::vector<u8> out = {static_cast<u8>(0x80 | opcode)};
            if (data.size() < 126) out.push_back(static_cast<u8>(data.size()));
            else out.insert(out.end(), {126, static_cast<u8>(data.size() >> 8), static_cast<u8>(data.size())});
            out.insert(out.end(), data.begin(), data.end());
            m.stream.send(out.data(), static_cast<u32>(out.size()));
        }
        static void text(Member& m, const std::string& line) { frame(m, 1, {line.begin(), line.end()}); }
        void remove(size_t i) {
            const u64 id = members[i]->id;
            members.erase(members.begin() + static_cast<std::ptrdiff_t>(i));
            if (id != owner) return;
            owner = 0;
            for (const auto& m : members)
                if (m->id && !owner) owner = m->id;
            for (const auto& m : members)
                if (m->id) text(*m, "owner " + std::to_string(owner));
        }
        void drop(u64 id) {
            for (size_t i = members.size(); i-- > 0;)
                if (members[i]->id == id) remove(i);
        }
        void message(Member& m, u8 opcode, std::vector<u8> data) {
            if (opcode == 1) {
                const std::string line(data.begin(), data.end());
                if (line.rfind("owner ", 0) == 0) {
                    owner = std::strtoull(line.c_str() + 6, nullptr, 10);
                    for (const auto& other : members)
                        if (other->id) text(*other, "owner " + std::to_string(owner));
                } else {
                    m.id = ++ids;
                    if (!owner) owner = m.id;
                    text(m, "room 123456 " + std::to_string(m.id) + " " + std::to_string(owner));
                }
            } else if (opcode == 2 && data.size() > 8) {
                u64 to = 0;
                std::memcpy(&to, data.data(), 8);
                std::memcpy(data.data(), &m.id, 8);
                for (const auto& other : members)
                    if (other->id == to) frame(*other, 2, data);
            }
        }
        void update() {
            net::TcpStream fresh;
            while (listener.accept(fresh)) {
                if (!refuse) {
                    members.push_back(std::make_unique<Member>());
                    members.back()->stream = std::move(fresh);
                }
                fresh = {};
            }
            for (size_t i = 0; i < members.size();) {
                Member& m = *members[i];
                u8 buffer[4096];
                i32 got = 0;
                while ((got = m.stream.receive(buffer, sizeof(buffer))) > 0) m.in.insert(m.in.end(), buffer, buffer + got);
                if (got < 0) {
                    remove(i);
                    continue;
                }
                if (!m.open) {
                    static constexpr char kEnd[] = "\r\n\r\n";
                    const auto end = std::search(m.in.begin(), m.in.end(), kEnd, kEnd + 4);
                    if (end != m.in.end()) {
                        m.in.erase(m.in.begin(), end + 4);
                        const std::string answer = "HTTP/1.1 101 Switching Protocols\r\n\r\n";
                        m.stream.send(answer.data(), static_cast<u32>(answer.size()));
                        m.open = true;
                    }
                }
                while (m.open && m.in.size() >= 6) { // masked frames
                    size_t size = m.in[1] & 0x7F, head = 2;
                    if (size == 126) size = static_cast<size_t>(m.in[2]) << 8 | m.in[3], head = 4;
                    if (m.in.size() < head + 4 + size) break;
                    std::vector<u8> data(m.in.begin() + static_cast<std::ptrdiff_t>(head + 4), m.in.begin() + static_cast<std::ptrdiff_t>(head + 4 + size));
                    for (size_t k = 0; k < size; ++k) data[k] ^= m.in[head + (k & 3)];
                    const u8 opcode = m.in[0] & 0x0F;
                    m.in.erase(m.in.begin(), m.in.begin() + static_cast<std::ptrdiff_t>(head + 4 + size));
                    message(m, opcode, std::move(data));
                }
                ++i;
            }
        }
    };
    struct Player {
        game::MatchService match;
        u32 next = 0;
        bool stopped = false;
        void step() {
            if (stopped) return;
            match.update(nowSeconds());
            session::Session& s = match.session();
            if (s.state() != session::SessionState::Running) {
                next = 0;
                return;
            }
            std::vector<u8> bytes;
            if (s.takeJoinSnapshot(bytes)) next = s.joinTick();
            for (u32 i = 0, n = s.catchingUp() ? 100 : 1; i < n; ++i) {
                if (s.snapshotWanted()) s.provideSnapshot(next, {1, 2, 3, 4});
                if (!s.canExecute(next)) return;
                s.tickExecuted(next, next);
                s.submitLocalInput(next + s.inputDelay(), {});
                ++next;
            }
        }
    };
    net::startup();
    Relay relay;
    constexpr u16 kPort = 27963;
    TEST_CHECK(relay.listener.open(kPort, true));
    Player players[3];
    game::MatchServiceConfig config;
    config.gameName = "mealkit_tests relay_connection_breaks";
    config.relayUrl = "ws://127.0.0.1:" + std::to_string(kPort);
    for (Player& p : players) p.match.init(config);
    const auto pump = [&](f64 seconds, auto&& done) {
        for (const f64 until = nowSeconds() + seconds; nowSeconds() < until && !done(); sleepSeconds(0.001)) {
            relay.update();
            for (Player& p : players) p.step();
        }
        return done();
    };
    const auto running = [&](const Player& p) { return p.match.phase() == game::MatchPhase::Running && p.next > 0 && !p.match.session().catchingUp(); };
    TEST_CHECK(players[0].match.host(0, 3) && pump(5.0, [&] { return players[0].match.phase() == game::MatchPhase::Lobby; }));
    for (u32 i = 1; i < 3; ++i) TEST_CHECK(players[i].match.join("123456") && pump(5.0, [&] { return players[0].match.session().lobbyPlayerCount() == i + 1; }));
    TEST_CHECK(pump(5.0, [&] { return players[2].match.phase() == game::MatchPhase::Lobby; }) && players[0].match.start());
    TEST_CHECK(pump(5.0, [&] { return running(players[0]) && running(players[1]) && running(players[2]); }));
    pump(1.5, [] { return false; }); // the succession list
    // A player's line breaks, and the relay can't be reached at first
    relay.refuse = true;
    relay.drop(2);
    TEST_CHECK(pump(3.0, [&] { return players[1].match.phase() == game::MatchPhase::Connecting; }));
    pump(1.5, [] { return false; });
    relay.refuse = false;
    TEST_CHECK(pump(8.0, [&] { return running(players[1]) && players[1].match.session().joinTick() > 0; }));
    TEST_CHECK(players[1].match.session().localPlayer() == 1 && players[0].match.isHost() && !players[1].match.isHost() && players[1].match.usesRelay());
    TEST_CHECK(players[1].match.roomCode() == 123456);
    pump(1.5, [] { return false; });
    // The host's line breaks while its app is in the background: another one takes over, and the old host finds them
    players[0].match.setAway(true);
    players[0].stopped = true;
    relay.update();
    relay.drop(1);
    TEST_CHECK(pump(9.0, [&] { return players[1].match.isHost() || players[2].match.isHost(); }));
    pump(1.5, [] { return false; });
    players[0].stopped = false;
    players[0].match.setAway(false);
    TEST_CHECK(pump(10.0, [&] { return running(players[0]) && players[0].match.session().joinTick() > 0; }));
    u32 hosts = 0;
    for (const Player& p : players) hosts += p.match.isHost();
    TEST_CHECK(hosts == 1 && !players[0].match.isHost() && players[0].match.session().localPlayer() == 0);
    const u32 at = players[0].next;
    TEST_CHECK(pump(5.0, [&] { return players[0].next > at + 50 && players[1].next > at + 50 && players[2].next > at + 50; }));
    for (const Player& p : players) TEST_CHECK(!p.match.session().desynced() && p.match.session().connectedMask() == 7u);
    for (Player& p : players) p.match.leave();
    net::cleanup();
}
#endif

TEST_CASE(game, word_filter) {
    game::WordFilter words;
    words.addText("# a comment\nfoo\nbarn*\n*muck*\n!muckle   # a real word\n*\xEC\x8B\x9C\xEB\xB0\x9C*\n!\xEC\x8B\x9C\xEB\xB0\x9C\xEC\xA0\x90*\ncaf\xC3\xA9\n");
    TEST_CHECK(words.size() == 7);
    const auto same = [&](const char* text) { return words.clean(text) == text && !words.finds(text); };
    const auto becomes = [&](const char* text, const char* wanted) { return words.clean(text) == wanted && words.finds(text); };
    TEST_CHECK(becomes("Foo!", "***!") && becomes("a foo, b", "a ***, b"));
    TEST_CHECK(same("food") && same("xfoo") && same("fo") && same("") && same("of oo"));
    TEST_CHECK(becomes("f.o.o", "*****") && becomes("f o o", "* * *") && becomes("f00", "***") && becomes("foooo", "*****"));
    TEST_CHECK(same("if o o") && same("f o or") && same("f oo")); // words that only meet
    TEST_CHECK(becomes("barney", "****ey") && same("abarn"));
    TEST_CHECK(becomes("amuckx", "a****x") && same("a muckle") && becomes("muckle muck", "muckle ****"));
    TEST_CHECK(becomes("CAFE", "****") && becomes("\xEF\xBD\x86oo", "***")); // accents, full width
    TEST_CHECK(becomes("f\xE2\x80\x8Boo", "***"));                       // a character nobody sees
    // Korean: inside a word, with a digit between, and the word that only begins like it
    TEST_CHECK(becomes("\xEC\x95\x84\xEC\x8B\x9C\xEB\xB0\x9C\xEC\x95\x84", "\xEC\x95\x84**\xEC\x95\x84") && becomes("\xEC\x8B\x9C" "1\xEB\xB0\x9C", "***"));
    TEST_CHECK(same("\xEC\x8B\x9C\xEB\xB0\x9C\xEC\xA0\x90\xEC\x9D\x80"));
    TEST_CHECK(same("\xEB\x8B\xA4\xEC\x8B\x9C \xEB\xB0\x9C\xED\x91\x9C") && same("\xEB\x8B\xA4\xEC\x8B\x9C \xEB\xB0\x9C")); // "again, a talk"
    TEST_CHECK(words.clean("\xFF\xFE foo") == "\xFF\xFE ***"); // broken bytes stay
    // A folder of lists: every language counts, other files don't
    const std::string dir = executableDirectory() + "/test_words";
    TEST_CHECK(createDirectories(dir) && writeTextFile(dir + "/en.txt", "# list\nfool\n") && writeTextFile(dir + "/ko.txt", "*narr*\n") &&
               writeTextFile(dir + "/notes.md", "good\n"));
    game::WordFilter folder;
    folder.addFolder(dir);
    TEST_CHECK(folder.size() == 2 && folder.finds("fool") && folder.finds("narren") && !folder.finds("good"));
}

#if MEALKIT_HAS_NET
TEST_CASE(game, moderation) {
    const std::string dir = executableDirectory() + "/test_moderation";
    removeFile(dir + "/blocked_players.txt");
    constexpr u16 kPort = 27941;
    game::MatchServiceConfig config;
    config.loopbackOnly = true;
    config.announceRooms = false;
    config.defaultPort = kPort;
    game::MatchService host, guest;
    config.playerName = "Mina";
    host.init(config);
    config.playerName = "Rude";
    guest.init(config);
    host.network().setInstallId(1);
    guest.network().setInstallId(2);
    TEST_CHECK(host.host() && guest.join("127.0.0.1"));
    const auto pump = [&](auto&& done) {
        for (const f64 until = nowSeconds() + 5.0; nowSeconds() < until && !done();) {
            host.update(nowSeconds());
            guest.update(nowSeconds());
            sleepSeconds(0.001);
        }
        return done();
    };
    TEST_CHECK(pump([&] { return guest.session().lobbyMembers().size() == 2; }));
    TEST_CHECK(guest.session().sendChat("you fool") && pump([&] { return host.session().chatLog().size() == 1; }));
    {
        game::Moderation m;
        m.init(dir);
        TEST_CHECK(m.blockedMask(host.session()) == 0 && !m.setBlocked(host.session(), 0, true) && !m.setBlocked(host.session(), 5, true)); // not me, nobody there
        TEST_CHECK(m.setBlocked(host.session(), 1, true) && m.blockedMask(host.session()) == 2 && m.blocked(host.session().chatLog()[0]));
        // Reports: one per person, with what they wrote. A game's own function first
        game::PlayerReport got;
        m.setReportTo([&](const game::PlayerReport& r) { got = r; return true; });
        TEST_CHECK(m.report(host, 0, game::ReportReason::Spam) == game::ReportResult::None);
        TEST_CHECK(m.report(host, 1, game::ReportReason::Harassment) == game::ReportResult::Sent);
        TEST_CHECK(got.name == "Rude" && got.chat.size() == 1 && got.chat[0] == "you fool" && !got.online);
        TEST_CHECK(game::reportText(got).find("chat = you fool\n") != std::string::npos);
        TEST_CHECK(m.report(host, 1, game::ReportReason::Spam) == game::ReportResult::Again);
        m.words().add("fool");
        TEST_CHECK(m.text("you fool") == "you ****");
        m.setFilter(false);
        TEST_CHECK(m.text("you fool") == "you fool");
    }
    // Another run, and they come back with another name: still blocked. Someone else with the old name isn't
    guest.leave();
    guest.session().setLocalName("Nice");
    TEST_CHECK(pump([&] { return host.session().lobbyMembers().size() == 1; }) && guest.join("127.0.0.1") && pump([&] { return host.session().lobbyMembers().size() == 2; }));
    game::Moderation again;
    again.init(dir);
    TEST_CHECK(again.blockedPeople().size() == 1 && again.blockedPeople()[0].name == "Rude");
    TEST_CHECK(again.blockedMask(host.session()) == 2);
    session::LobbyMember other;
    other.name = "Rude";
    other.person = 77;
    TEST_CHECK(!again.blocked(other));
    TEST_CHECK(again.report(host, 1, game::ReportReason::Other) == game::ReportResult::Saved && !listFiles(dir + "/reports", ".txt").empty());
    TEST_CHECK(again.setBlocked(host.session(), 1, false) && again.blockedPeople().empty());
    for (const std::string& f : listFiles(dir + "/reports", ".txt")) removeFile(dir + "/reports/" + f);
}
#endif

TEST_CASE(game, make_mod) {
    const std::string dir = executableDirectory() + "/test_make_mod";
    const auto put = [&](const std::string& rel, const std::string& text) {
        createDirectories(dir + "/" + rel.substr(0, rel.find_last_of('/')));
        writeTextFile(dir + "/" + rel, text);
    };
    put("view/assets/strings/en.txt", "#name = English\n");
    put("view/assets/sounds/boing.wav", "RIFF");
    put("view/mod.info", "id = pirate\nversion = 0.3\ntitle = Pirate\norder = 7\n");
    game::ModPackReport r;
    std::string error;
    TEST_CHECK(game::makeModPack(dir + "/view", dir + "/out/pirate.pak", r, error));
    TEST_CHECK(r.files == 2 && r.id == "pirate" && r.version == "0.3" && r.simFiles.empty());
    PackManifest m;
    TEST_CHECK(readPackManifest(dir + "/out/pirate.pak", m, error) && m.id == "pirate" && m.version == "0.3" && m.title == "Pirate" && m.order == 7);
    TEST_CHECK(mountPack(dir + "/out/pirate.pak", error, "assets/"));
    std::string text;
    TEST_CHECK(readTextFile(dir + "/out/assets/strings/en.txt", text) && text == "#name = English\n");
    unmountPacks();

    // No mod.info: the folder name is the id, and the default file name is <id>.pak in the current folder (given here)
    put("tunes/assets/tuning/game.tuning", "speed 2\n");
    put("tunes/assets/dialogue/npc.dialogue", "hi\n");
    TEST_CHECK(game::makeModPack(dir + "/tunes/", dir + "/out/tunes.pak", r, error));
    TEST_CHECK(r.id == "tunes" && r.simFiles.size() == 2);
    TEST_CHECK(readPackManifest(dir + "/out/tunes.pak", m, error) && m.id == "tunes");

    // View scripts: the .pak.info gets a "scripts" line for the Manager (the game's own manifest reader ignores it), the pack keeps the files
    put("hud/assets/scripts/b.wasm", "\0asm");
    put("hud/assets/scripts/a.wasm", "\0asm");
    put("hud/assets/scripts/readme.txt", "x");
    TEST_CHECK(game::makeModPack(dir + "/hud", dir + "/out/hud.pak", r, error) && r.scripts.size() == 2 && r.scripts[0] == "a.wasm" && r.simFiles.empty());
    std::string infoText;
    TEST_CHECK(readTextFile(dir + "/out/hud.pak.info", infoText) && infoText.find("scripts = a.wasm, b.wasm\n") != std::string::npos);
    TEST_CHECK(readPackManifest(dir + "/out/hud.pak", m, error) && m.id == "hud");

    // Refused: outside assets/, models, no assets/, an id that isn't one
    put("bad1/assets/a.txt", "x");
    put("bad1/mealkit.project", "relay evil\n");
    TEST_CHECK(!game::makeModPack(dir + "/bad1", dir + "/out/bad1.pak", r, error) && error.find("mealkit.project") != std::string::npos);
    put("bad2/assets/models/tree.glb", "glTF");
    TEST_CHECK(!game::makeModPack(dir + "/bad2", dir + "/out/bad2.pak", r, error) && error.find("tree.glb") != std::string::npos);
    createDirectories(dir + "/bad3");
    TEST_CHECK(!game::makeModPack(dir + "/bad3", dir + "/out/bad3.pak", r, error) && error.find("assets/") != std::string::npos);
    put("bad 4/assets/a.txt", "x");
    TEST_CHECK(!game::makeModPack(dir + "/bad 4", dir + "/out/bad4.pak", r, error) && error.find("not valid") != std::string::npos);
    TEST_CHECK(!fileExists(dir + "/out/bad1.pak") && !fileExists(dir + "/out/bad2.pak") && !fileExists(dir + "/out/bad4.pak"));
}

// --list-mods: disabled.txt, what a mod replaces of the game's files, a file two mods both have (the later wins), and the files the simulation reads
TEST_CASE(game, mod_status) {
    const std::string dir = executableDirectory() + "/test_mod_status";
    createDirectories(dir + "/mods");
    removeFile(dir + "/mods/disabled.txt"); // left by an earlier run
    TEST_CHECK(game::readDisabledMods(dir + "/mods").empty());
    writeTextFile(dir + "/mods/disabled.txt", "# off for now\n  pirate  # the joke one\r\n\nbig-ui\n");
    const std::vector<std::string> off = game::readDisabledMods(dir + "/mods");
    TEST_CHECK(off.size() == 2 && off[0] == "pirate" && off[1] == "big-ui");

    std::string error;
    const auto write = [&](const std::string& file, std::initializer_list<const char*> paths) {
        PackWriter w;
        for (const char* p : paths) w.add(p, "x");
        TEST_CHECK(w.write(dir + "/" + file, error));
    };
    write("game.pak", {"assets/a.txt", "assets/b.txt", "assets/c.table"});
    write("one.pak", {"assets/a.txt", "assets/new.txt", "assets/scripts/hud.wasm", "assets/scripts/notes.txt"});
    write("two.pak", {"assets/a.txt", "assets/c.table"});
    TEST_CHECK(mountPack(dir + "/game.pak", error));
    TEST_CHECK(mountPack(dir + "/one.pak", error, "assets/") && mountPack(dir + "/two.pak", error, "assets/"));
    game::modStatuses().clear();
    for (const char* id : {"one", "off", "two"}) {
        game::ModStatus st;
        st.id = id;
        st.mounted = std::string(id) != "off"; // a disabled or skipped mod has no mounted pack and keeps no numbers
        game::modStatuses().push_back(st);
    }
    game::describeMods(1);
    const auto& list = game::modStatuses();
    TEST_CHECK(list[0].files == 4 && list[0].scripts.size() == 1 && list[0].scripts[0] == "assets/scripts/hud.wasm" && list[0].replaces.size() == 1 && list[0].conflicts.empty() && list[0].simFiles.empty());
    TEST_CHECK(list[1].files == 0);
    TEST_CHECK(list[2].files == 2 && list[2].conflicts.size() == 1 && list[2].conflicts[0] == "assets/a.txt (one)" && list[2].replaces.size() == 1 &&
               list[2].simFiles.size() == 1 && list[2].simFiles[0] == "assets/c.table");
    unmountPacks();
    game::modStatuses().clear();
    TEST_CHECK(game::runNewMod("bad name") != 0); // not a valid id: nothing is written
}

// --extract-asset: the game's own files come out of its pack (a mod doesn't change them), under assets/..., and a file already there is kept
TEST_CASE(game, extract_assets) {
    const std::string dir = executableDirectory() + "/test_extract";
    removeFile(dir + "/out/assets/a.txt");
    removeFile(dir + "/out/assets/ui/hud.ui");
    removeFile(dir + "/out/assets/ui/menu.ui");
    removeFile(dir + "/out/assets/b.txt");
    createDirectories(dir);
    std::string error;
    PackWriter g;
    g.add("assets/a.txt", "game a");
    g.add("assets/b.txt", "game b");
    g.add("assets/ui/hud.ui", std::string("bin\0ary", 7));
    g.add("assets/ui/menu.ui", "menu");
    g.add("mealkit.project", "name x"); // not under assets/: never extracted
    TEST_CHECK(g.write(dir + "/game.pak", error));
    PackWriter m;
    m.add("assets/a.txt", "MOD a");
    TEST_CHECK(m.write(dir + "/mod.pak", error));
    TEST_CHECK(mountPack(dir + "/game.pak", error) && mountPack(dir + "/mod.pak", error, "assets/"));
    game::describeMods(1); // the first pack is the game's
    game::ExtractReport r;
    std::string text;
    TEST_CHECK(game::extractAssets("ui", dir + "/out", r, error) && r.written == 2 && r.skipped == 0);
    TEST_CHECK(readTextFile(dir + "/out/assets/ui/hud.ui", text) && text == std::string("bin\0ary", 7)); // bytes as they are
    TEST_CHECK(game::extractAssets("assets/a.txt", dir + "/out", r, error) && r.written == 1);
    TEST_CHECK(fileExists(dir + "/out/assets/a.txt")); // (the command itself mounts no mods, so it writes the game's own version)
    writeTextFile(dir + "/out/assets/b.txt", "my edit");
    TEST_CHECK(game::extractAssets("all", dir + "/out", r, error) && r.written == 0 && r.skipped == 4);
    TEST_CHECK(readTextFile(dir + "/out/assets/b.txt", text) && text == "my edit"); // kept
    TEST_CHECK(!fileExists(dir + "/out/mealkit.project"));
    TEST_CHECK(!game::extractAssets("nothing", dir + "/out", r, error) && error.find("no file") != std::string::npos);
    TEST_CHECK(!game::extractAssets("../x", dir + "/out", r, error) && !game::extractAssets("/etc", dir + "/out", r, error));
    unmountPacks();
    TEST_CHECK(!game::extractAssets("all", dir + "/out", r, error)); // no pack mounted
}

// needs: dependencies decide what mounts and in what order; a missing, too old, switched-off or skipped need rejects the mod, a circle rejects its members
TEST_CASE(game, mod_needs) {
    const auto mod = [](const char* id, const char* version, std::initializer_list<PackNeed> needs, int order = 0) {
        game::ModCandidate c;
        c.manifest.id = id;
        c.manifest.version = version;
        c.manifest.order = order;
        c.manifest.needs = needs;
        c.file = std::string(id) + ".pak";
        return c;
    };
    PackManifest base;
    base.id = "coop";
    base.version = "1.0";
    // Load order a, b, c (by order, then id): a needs c and b needs a, so the mounting order is c, a, b
    game::ModPlan plan = game::planMods({mod("a", "1", {{"c", ""}}), mod("b", "1", {{"a", "1.0"}}), mod("c", "2.1", {})}, {base}, {});
    TEST_CHECK(plan.rejected.empty() && plan.order.size() == 3);
    TEST_CHECK(plan.order[0].manifest.id == "c" && plan.order[1].manifest.id == "a" && plan.order[2].manifest.id == "b");
    // Without needs the given order stays; a need on a game pack (DLC) is met by the mounted one
    plan = game::planMods({mod("x", "", {}), mod("y", "", {{"coop", "0.9"}})}, {base}, {});
    TEST_CHECK(plan.order.size() == 2 && plan.order[0].manifest.id == "x");
    // Missing, too old, switched off; and a mod that needs a rejected one is rejected with that reason
    plan = game::planMods({mod("m1", "", {{"nope", ""}}), mod("m2", "", {{"c", "3"}}), mod("m3", "", {{"off", ""}}), mod("m4", "", {{"m1", ""}}), mod("c", "2.1", {})}, {base}, {"off"});
    TEST_CHECK(plan.order.size() == 1 && plan.order[0].manifest.id == "c" && plan.rejected.size() == 4);
    const auto reasonOf = [&](const char* id) {
        for (const auto& r : plan.rejected)
            if (r.mod.manifest.id == id) return r.reason;
        return std::string();
    };
    TEST_CHECK(reasonOf("m1").find("isn't installed") != std::string::npos);
    TEST_CHECK(reasonOf("m2").find("3 or newer") != std::string::npos && reasonOf("m2").find("2.1") != std::string::npos);
    TEST_CHECK(reasonOf("m3").find("switched off") != std::string::npos);
    TEST_CHECK(reasonOf("m4").find("which was skipped") != std::string::npos);
    // A circle, with one mod outside it that still mounts
    plan = game::planMods({mod("p", "", {{"q", ""}}), mod("q", "", {{"p", ""}}), mod("r", "", {})}, {base}, {});
    TEST_CHECK(plan.order.size() == 1 && plan.order[0].manifest.id == "r" && plan.rejected.size() == 2 && plan.rejected[0].reason.find("circle") != std::string::npos);

    // The manifest: the needs key, kept by --make-mod
    const std::string dir = executableDirectory() + "/test_mod_needs";
    createDirectories(dir + "/m/assets");
    writeTextFile(dir + "/m/assets/a.txt", "x");
    writeTextFile(dir + "/m/mod.info", "id = ui-pack\nneeds = base-mod, theme >= 1.2\n");
    game::ModPackReport r;
    std::string error;
    TEST_CHECK(game::makeModPack(dir + "/m", dir + "/ui-pack.pak", r, error));
    PackManifest m;
    TEST_CHECK(readPackManifest(dir + "/ui-pack.pak", m, error) && m.needs.size() == 2 && m.needs[0].id == "base-mod" && m.needs[0].minVersion.empty() &&
               m.needs[1].id == "theme" && m.needs[1].minVersion == "1.2");
    for (const char* bad : {"needs = bad id", "needs = a >= x", "needs = ui-pack"}) {
        writeTextFile(dir + "/m/mod.info", std::string("id = ui-pack\n") + bad + "\n");
        TEST_CHECK(!game::makeModPack(dir + "/m", dir + "/ui-pack2.pak", r, error) && error.find("needs") != std::string::npos);
    }
}

// --publish-mod and its options are read; the mods listing tells a Workshop mod from one in the mods folder
TEST_CASE(game, publish_mod_options) {
    const auto parse = [](std::vector<const char*> args, game::WindowOptions& w) {
        args.insert(args.begin(), "game");
        game::MatchOptions o;
        return game::parseGameArgs(static_cast<int>(args.size()), const_cast<char**>(args.data()), o, &w);
    };
    game::WindowOptions w;
    TEST_CHECK(parse({"--publish-mod", "a.pak", "--workshop-id", "3012345678", "--workshop-preview", "p.png", "--workshop-note", "fix", "--workshop-public"}, w));
    TEST_CHECK(w.publishMod == "a.pak" && w.workshopId == 3012345678ull && w.workshopPreview == "p.png" && w.workshopNote == "fix" && w.workshopPublic);
    game::WindowOptions d;
    TEST_CHECK(parse({"--publish-mod", "b.pak"}, d) && d.workshopId == 0 && !d.workshopPublic && d.workshopPreview.empty());
    TEST_CHECK(game::ModStatus().source.empty() && game::ModStatus().workshopId == 0);
    // A pack that doesn't exist is refused before any platform is asked
    TEST_CHECK(game::runPublishMod({"no-such-file.pak", 0, "", "", false}) == 1);
}

// The number a host knows a removed player by after a restart: made once, kept in the user folder
TEST_CASE(game, install_id) {
    const std::string dir = executableDirectory() + "/test_install";
    std::remove((dir + "/install.id").c_str());
    const u64 id = game::installId(dir);
    TEST_CHECK(id != 0 && game::installId(dir) == id && game::installId("") == 0);
    std::remove((dir + "/install.id").c_str());
    TEST_CHECK(game::installId(dir) != id);
}

// Only --vsync decides whether --benchmark may turn vsync off: --size and --fps leave that to the benchmark
TEST_CASE(game, vsync_given_option) {
    const auto parse = [](std::vector<const char*> args) {
        args.insert(args.begin(), "game");
        game::MatchOptions o;
        game::WindowOptions w;
        TEST_CHECK(game::parseGameArgs(static_cast<int>(args.size()), const_cast<char**>(args.data()), o, &w));
        return w;
    };
    const game::WindowOptions sized = parse({"--benchmark", "8", "--size", "640", "360", "--fps", "60"});
    TEST_CHECK(sized.windowGiven && !sized.vsyncGiven && sized.benchmarkSeconds == 8.0);
    const game::WindowOptions on = parse({"--benchmark", "8", "--vsync", "1"});
    TEST_CHECK(on.windowGiven && on.vsyncGiven && on.vsync);
    TEST_CHECK(!parse({"--vsync", "0"}).vsync);
    const game::WindowOptions fixed = parse({"--fixed-fps", "60"});
    TEST_CHECK(fixed.fixedFps == 60.0 && !fixed.vsync && fixed.windowGiven);
    TEST_CHECK(parse({"--vsync", "1", "--fixed-fps", "60"}).vsync);
}

// --make-mod with cooked models (mealkit_modcook writes the siblings): the siblings go into the pack, the glTF/HDR sources stay out, a missing or stale
// sibling is refused with the tool's name, and a model counts as read by the simulation (its collision is in the content hash)
TEST_CASE(game, make_mod_cooked_models) {
    const std::string dir = executableDirectory() + "/test_make_mod_cooked";
    const auto put = [&](const std::string& rel, const std::string& text) {
        createDirectories(dir + "/" + rel.substr(0, rel.find_last_of('/')));
        writeTextFile(dir + "/" + rel, text);
    };
    put("m/assets/models/tree.glb", "glTF");
    put("m/assets/models/tree.glb.mkmodel", "cooked");
    put("m/assets/models/cam.glb", "glTF");
    put("m/assets/models/cam.glb.mkcam", "cooked");
    put("m/assets/models/hero.vrm", "glTF");
    put("m/assets/models/hero.vrm.mkmodel", "cooked");
    put("m/assets/env/sky.hdr", "#?RADIANCE");
    put("m/assets/env/sky.hdr.mkenv", "cooked");
    put("m/assets/strings/en.txt", "x");
    game::ModPackReport r;
    std::string error;
    TEST_CHECK(game::makeModPack(dir + "/m", dir + "/out/m.pak", r, error));
    TEST_CHECK(r.files == 5); // en.txt, tree.glb.mkmodel, hero.vrm.mkmodel, cam.glb.mkcam, sky.hdr.mkenv: no source
    TEST_CHECK(r.simFiles.size() == 2 && r.simFiles[1] == "assets/models/tree.glb.mkmodel");
    TEST_CHECK(mountPack(dir + "/out/m.pak", error, "assets/"));
    TEST_CHECK(fileExists(dir + "/out/assets/models/tree.glb.mkmodel") && !fileExists(dir + "/out/assets/models/tree.glb") && !fileExists(dir + "/out/assets/models/hero.vrm") && !fileExists(dir + "/out/assets/env/sky.hdr"));
    unmountPacks();
    put("n/assets/models/rock.glb", "glTF");
    TEST_CHECK(!game::makeModPack(dir + "/n", dir + "/out/n.pak", r, error) && error.find("rock.glb") != std::string::npos && error.find("mealkit_modcook") != std::string::npos);
    put("n/assets/models/rock.glb.mkmodel", "cooked");
    TEST_CHECK(game::makeModPack(dir + "/n", dir + "/out/n.pak", r, error));
    // A material instance's own picture has to be converted too; one that is the game's is not the mod's business
    put("n/assets/materials/red.material", "@format material 1\nbase models/rock.glb#a\nshadeMultiplyTexture textures/shade.png\nshadingRampTexture textures/game.png\n");
    put("n/assets/textures/shade.png", "PNG");
    TEST_CHECK(!game::makeModPack(dir + "/n", dir + "/out/n.pak", r, error) && error.find("textures/shade.png") != std::string::npos && error.find("mealkit_modcook") != std::string::npos);
    put("n/assets/textures/shade.png.color.mktex", "converted");
    TEST_CHECK(game::makeModPack(dir + "/n", dir + "/out/n.pak", r, error) && error.empty());
}
#endif

TEST_CASE(game, gym_protocol) {
    game::gym::Request r;
    std::string error;
    TEST_CHECK(game::gym::parseRequest("{\"cmd\":\"step\", \"actions\":[[1,-2.5],[3]], \"repeat\":4}", r, error));
    TEST_CHECK(r.cmd == "step" && r.repeat == 4 && r.actions.size() == 2 && r.actions[0].size() == 2 && r.actions[1][0] == 3.0f);
    game::gym::Request one;
    TEST_CHECK(game::gym::parseRequest("{\"cmd\":\"reset\",\"seed\":7,\"action\":[5]}", one, error));
    TEST_CHECK(one.hasSeed && one.seed == 7 && one.actions.size() == 1);
    game::gym::Request bad;
    TEST_CHECK(!game::gym::parseRequest("{\"cmd\":\"step\",\"typo\":1}", bad, error)); // unknown keys are errors
    TEST_CHECK(!game::gym::parseRequest("step", bad, error));
    game::gym::Request noCmd;
    TEST_CHECK(!game::gym::parseRequest("{\"repeat\":1}", noCmd, error)); // no cmd
    TEST_CHECK(game::gym::actionByte(127.0f) == 127 && game::gym::actionByte(-1.0f) == 255 && game::gym::actionByte(999.0f) == 255);
    TEST_CHECK(game::gym::stateLine(3, 0xABull, {{1.0f, 2.5f}}, {0.5f}, true) ==
               "{\"ok\":true,\"tick\":3,\"hash\":\"00000000000000ab\",\"obs\":[[1,2.5]],\"reward\":[0.5],\"done\":true}");
}

TEST_CASE(game, round_log) {
    game::RoundLog log;
    const auto tick = [&](u32 t, u32 round, bool playing, u32 winner) { return log.afterTick(t, {round, playing, winner}); };
    TEST_CHECK(tick(0, 0, false, game::kNoWinner).empty());
    TEST_CHECK(tick(10, 1, true, game::kNoWinner).empty()); // starts
    TEST_CHECK(tick(11, 1, true, game::kNoWinner).empty());
    TEST_CHECK(tick(40, 1, false, 2) == "ROUND 1 ticks 30 winner 2");
    TEST_CHECK(tick(41, 1, false, 2).empty()); // reported once
    TEST_CHECK(tick(50, 2, true, game::kNoWinner).empty());
    TEST_CHECK(tick(70, 3, true, game::kNoWinner) == "ROUND 2 ticks 20 winner -"); // straight into the next round
    TEST_CHECK(tick(75, 3, false, 0) == "ROUND 3 ticks 5 winner 0");
    TEST_CHECK(tick(80, 4, true, game::kNoWinner).empty());
    TEST_CHECK(log.afterTick(90, {4, false, 1, 0b0101}) == "ROUND 4 ticks 10 winner 1 slots 5"); // a team: its players
}

TEST_CASE(game, live_rows) {
    sim::Table<int> live;
    live.ids = {"a", "b"};
    live.rows = {1, 2};
    sim::Table<int> edited; // b moved to the front and changed, a deleted, c new
    edited.ids = {"b", "c"};
    edited.rows = {20, 30};
    game::updateRows(live, edited);
    TEST_CHECK((live.ids == std::vector<std::string>{"a", "b", "c"}) && (live.rows == std::vector<int>{1, 20, 30}));
}

TEST_CASE(game, dev_command_reload) {
    game::DevCommandTable table;
    game::addBuiltinDevCommands(table, {});
    TEST_CHECK(!table.run("reload").ok);
    std::string why;
    game::DevHost host;
    host.reloadData = [&why] { return why; };
    game::addBuiltinDevCommands(table, host);
    TEST_CHECK(table.run("reload").ok);
    why = "no match is running";
    TEST_CHECK(!table.run("reload").ok && table.run("reload").text == why);
}

TEST_CASE(game, input_record) {
    const std::string path = executableDirectory() + "/test_inputs.rec";
    const game::MatchInfo match{0x0123456789ABCDEFull, 3, 2000};
    std::vector<net::TickInputs> inputs(5);
    for (u32 t = 0; t < inputs.size(); ++t)
        for (u32 p = 0; p < net::kMaxPlayers; ++p)
            for (u32 b = 0; b < net::kInputBytes; ++b) inputs[t].players[p].bytes[b] = static_cast<u8>(t * 31 + p * 7 + b);
    {
        game::InputRecordWriter w;
        TEST_CHECK(w.open(path, match, 0xFEEDull));
        for (u32 t = 0; t < inputs.size(); ++t) w.write(inputs[t], 1000ull + t);
    }
    game::InputRecording rec;
    std::string error;
    TEST_CHECK(game::loadInputRecording(path, rec, error));
    TEST_CHECK(rec.match.seed == match.seed && rec.match.playerCount == 3 && rec.match.matchData == 2000);
    TEST_CHECK(rec.contentHash == 0xFEEDull && rec.inputs.size() == 5 && rec.hashes.size() == 5);
    bool same = true;
    for (u32 t = 0; t < inputs.size(); ++t) {
        same = same && rec.hashes[t] == 1000ull + t;
        for (u32 p = 0; p < net::kMaxPlayers; ++p) // players beyond the count aren't recorded (read as 0)
            for (u32 b = 0; b < net::kInputBytes; ++b)
                same = same && rec.inputs[t].players[p].bytes[b] == (p < 3 ? inputs[t].players[p].bytes[b] : 0);
    }
    TEST_CHECK(same);
    removeFile(path);
}

TEST_CASE(game, replay_files) {
    // Per match current.rec → keepReplay keeps it under a date name and keeps only keep of them. Recordings without ticks are deleted
    const std::string user = executableDirectory() + "/test_replays";
    for (const std::string& path : game::listReplays(user)) removeFile(path);
    const game::MatchInfo match{7, 1, 0, {{}}};
    const std::string current = game::replayRecordingPath(user);
    TEST_CHECK(game::replayRecordingPath("").empty());
    for (u32 i = 0; i < 3; ++i) {
        game::InputRecordWriter w;
        TEST_CHECK(w.open(current, match, 1));
        w.write(net::TickInputs{}, i);
        w.close();
        TEST_CHECK(!game::keepReplay(user, 2).empty() && !fileExists(current));
    }
    std::vector<std::string> kept = game::listReplays(user);
    TEST_CHECK(kept.size() == 2);
    game::InputRecording rec;
    std::string error;
    TEST_CHECK(!kept.empty() && game::loadInputRecording(kept[0], rec, error) && rec.hashes.size() == 1 &&
               rec.hashes[0] == 2); // newest first
    {
        game::InputRecordWriter w;
        TEST_CHECK(w.open(current, match, 1));
    }
    TEST_CHECK(game::keepReplay(user, 2).empty() && !fileExists(current) && game::listReplays(user).size() == 2);
    for (const std::string& path : game::listReplays(user)) removeFile(path);
}

#if MEALKIT_TEST_FRONT // front end (bug reports, audio): not in the Linux/macOS headless build
TEST_CASE(game, bug_report) {
    // Bundle = input recording + info + log (screenshot omitted if absent). The editor extracts replay.rec and plays it
    const std::string user = executableDirectory() + "/test_bugreports";
    const std::string rec = user + "/current.rec";
    createDirectories(user);
    {
        game::InputRecordWriter w;
        TEST_CHECK(w.open(rec, game::MatchInfo{3, 1, 0, {{}}}, 9));
        w.write(net::TickInputs{}, 42);
    }
    game::BugReportInfo info;
    info.tick = 1;
    info.note = "fell through\nthe floor";
    const std::string zip = game::writeBugReport(user, info, rec, user + "/missing.png");
    TEST_CHECK(!zip.empty() && fileExists(zip));
    std::string extracted, text, error;
    TEST_CHECK(game::extractBugReport(zip, user + "/out", extracted, text, error));
    TEST_CHECK(text.find("note = fell through the floor\n")!= std::string::npos);
    game::InputRecording loaded;
    TEST_CHECK(game::loadInputRecording(extracted, loaded, error) && loaded.hashes.size() == 1 && loaded.hashes[0] == 42 &&
               loaded.contentHash == 9);
    removeFile(zip);
    removeFile(extracted);
    removeFile(rec);
}

TEST_CASE(game, photo_mode) {
    // The camera starts as the game's: same matrix, then flies
    render::FrameParams frame;
    frame.viewport = {0, 0, 1600, 900};
    frame.cameraPos = {3, 2, -5};
    frame.cameraForward = normalize(Vec3{0.4f, -0.3f, 1.0f});
    const Mat4 projection = perspectiveReversedZ(0.9f, 16.0f / 9.0f, 0.1f, 400.0f);
    frame.viewProj = lookAtLH(frame.cameraPos, frame.cameraPos + frame.cameraForward, {0, 1, 0}) * projection;
    game::PhotoCamera camera;
    TEST_CHECK(camera.take(frame));
    render::FrameParams same = frame;
    camera.apply(same);
    f32 off = 0.0f;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) off = std::max(off, std::fabs(same.viewProj.m[r][c] - frame.viewProj.m[r][c]));
    TEST_CHECK(off < 1e-3f && length(same.cameraForward - frame.cameraForward) < 1e-4f);
    TEST_CHECK(!camera.fly({}, {0, 0, 2.0f}, 3.0f) && std::fabs(length(camera.position - camera.start) - 2.0f) < 1e-4f);
    TEST_CHECK(camera.fly({}, {0, 0, 5.0f}, 3.0f) && std::fabs(length(camera.position - camera.start) - 3.0f) < 1e-4f); // held at the limit
    TEST_CHECK(!camera.fly({0, 9.0f}, {}, 0.0f) && camera.pitch > -1.56f); // never over the top
    render::FrameParams flat = frame;
    flat.viewProj = lookAtLH({0, 0, -10}, {0, 0, 0}, {0, 1, 0}) * orthographicReversedZ(5.0f, 1.6f, 0.0f, 100.0f);
    TEST_CHECK(!game::PhotoCamera{}.take(flat)); // a 2D game keeps its camera

    // The keys: time stands still from the press on, a step is one tick, and the press that closes it isn't the game's
    const std::string root = executableDirectory() + "/test_photo", before = projectRoot();
    createDirectories(root + "/assets");
    TEST_CHECK(writeTextFile(root + "/assets/input.bindings", "@format bindings 1\n\naction photo.toggle\n  label P\n  keys P\n\naction photo.step\n  label N\n  keys N\n\n"
                                                              "action ui.back\n  label B\n  keys Escape\n"));
    setProjectRoot(root);
    {
        ui::System screens;
        screens.init(nullptr, nullptr);
        game::PhotoMode photo;
        game::PhotoModeConfig config;
        config.enabled = true;
        photo.init(config, screens, nullptr);
        Input input;
        f64 now = 100.0;
        const auto step = [&](bool toggled, bool alone = true) {
            now += 0.1;
            photo.update(now, 0.1, {input, PadState{}, true, true}, toggled, true, alone);
            input.beginFrame();
        };
        step(false);
        TEST_CHECK(!photo.active() && photo.gameDt(0.1) == 0.1 && photo.gameTime(now) == now);
        step(true, false);
        TEST_CHECK(!photo.active()); // others wait for nobody
        input.setKey('P', true);
        step(true);
        TEST_CHECK(photo.active() && photo.frozen() && photo.holdsInput() && photo.gameDt(0.1) == 0.0);
        const f64 stopped = photo.gameTime(now);
        step(false);
        TEST_CHECK(photo.active() && std::fabs(photo.gameTime(now) - stopped) < 1e-9); // the held key doesn't close it
        input.setKey('P', false);
        input.setKey('N', true);
        step(false);
        TEST_CHECK(std::fabs(photo.gameDt(0.1) - game::tickDt()) < 1e-6 && std::fabs(photo.gameTime(now) - stopped - game::tickDt()) < 1e-6);
        step(false);
        TEST_CHECK(photo.gameDt(0.1) == 0.0);
        input.setKey(key::Escape, true);
        step(false);
        TEST_CHECK(!photo.active() && photo.holdsInput() && photo.gameDt(0.1) == 0.1);
        step(false);
        TEST_CHECK(photo.holdsInput()); // Escape is still down: the game would open its menu
        input.setKey(key::Escape, false);
        step(false);
        TEST_CHECK(!photo.holdsInput() && now - photo.gameTime(now) > 0.35);
    }
    setProjectRoot(before);
    removeFile(root + "/assets/input.bindings");
}
#endif

#if MEALKIT_TEST_FRONT

TEST_CASE(game, crash_report) {
    // What the crash handler leaves in crash/pending/ → the next run bundles it into crash/<time>.zip, the same shape as bug reports
    const std::string user = executableDirectory() + "/test_crash";
    const std::string pending = user + "/" + game::kCrashReportFolder + "/pending";
    const std::string rec = user + "/current.rec";
    createDirectories(pending);
    TEST_CHECK(game::collectCrashReport(user).empty()); // nothing pending
    {
        game::InputRecordWriter w;
        TEST_CHECK(w.open(rec, game::MatchInfo{3, 1, 0, {{}}}, 9));
        w.write(net::TickInputs{}, 42);
    }
    const auto write = [](const std::string& path, const std::string& text) {
        FILE* f = openFile(path, "wb");
        if (f) std::fwrite(text.data(), 1, text.size(), f), std::fclose(f);
    };
    write(pending + "/crash.txt", "exception = c0000005\n");
    write(pending + "/info.txt", "# MealKit crash report\ntick = 1\n");
    write(pending + "/recording.txt", rec);
    const std::string zip = game::collectCrashReport(user);
    TEST_CHECK(!zip.empty() && fileExists(zip) && !fileExists(pending + "/crash.txt"));
    std::vector<ZipEntry> entries;
    std::string error;
    TEST_CHECK(readZip(zip, entries, error) && entries.size() == 3); // info, crash.txt, replay.rec (no log/dump here)
    std::string extracted, text;
    TEST_CHECK(game::extractBugReport(zip, user + "/out", extracted, text, error) &&
               text.find("crash report") != std::string::npos);
    TEST_CHECK(game::collectCrashReport(user).empty()); // collected once
    removeFile(zip);
    removeFile(extracted);
    removeFile(rec);
}
#endif

MEALKIT_STRUCT(TestSaveV1) {
    MEALKIT_FIELD(u32, coins, 0, "코인");
    MEALKIT_FIELD(u32, oldName, 0, "예전 이름");
};

MEALKIT_STRUCT(TestSaveV2) {
    MEALKIT_FIELD(u32, coins, 0, "코인");
    MEALKIT_FIELD(u32, gems, 0, "보석");      // formerly oldName
    MEALKIT_FIELD(f32, extra, 2.5f, "새 필드"); // not in old files → default
};

TEST_CASE(game, save_files) {
    const std::string folder = executableDirectory() + "/test_saves";
    removeFile(game::savePath(folder, "progress"));
    TestSaveV1 v1;
    v1.coins = 12;
    v1.oldName = 7;
    TEST_CHECK(game::writeSave(v1, folder, "progress", 1));
    TEST_CHECK(game::writeSave(v1, folder, "progress", 1) && fileExists(game::savePath(folder, "progress") + ".bak"));
    TestSaveV2 v2;
    const game::SaveInfo info = game::readSave(v2, folder, "progress", 2, [](u32 version, reflect::TextFields& fields) {
        if (version < 2)
            for (auto& f : fields)
                if (f.first == "oldName") f.first = "gems"; // moving a renamed field
    });
    TEST_CHECK(info.found && info.version == 1 && v2.coins == 12 && v2.gems == 7 && v2.extra == 2.5f);
    TestSaveV2 none;
    TEST_CHECK(!game::readSave(none, folder, "missing", 2).found && none.coins == 0);
    TEST_CHECK(!game::writeSave(v1, "", "progress", 1)); // no saving without a user folder (automated runs)
}

#if MEALKIT_TEST_UI

// Performance numbers: average/worst frame per report period, missing sources drop out of the text
TEST_CASE(game, frame_stats) {
    game::FrameStats perf(0.25);
    TEST_CHECK(!perf.update(0.1, {}) && !perf.update(0.1, {}));
    TEST_CHECK(perf.update(0.1, {})); // 0.3 s: end of period
    const game::FrameSample& s = perf.sample();
    TEST_CHECK(s.frames == 3 && std::abs(s.frameMs - 100.0) < 1e-6 && std::abs(s.worstFrameMs - 100.0) < 1e-6);
    TEST_CHECK(std::abs(s.fps - 10.0) < 1e-6 && !s.hasGame && !s.hasSession && !s.hasRenderer && !s.hasAudio);
    TEST_CHECK(perf.line() == "10 fps 100.00 ms (worst 100.0)" && perf.lines() == perf.line());
    TEST_CHECK(!perf.update(0.05, {}) && perf.update(0.4, {})); // new period: the previous period's values don't remain
    TEST_CHECK(perf.sample().frames == 2 && std::abs(perf.sample().worstFrameMs - 400.0) < 1e-6);
    // 1% worst frames: nearest rank (the 2 longest of 200 frames are 1%)
    std::vector<f64> times(200, 0.010);
    times[7] = 0.050;
    times[90] = 0.040;
    TEST_CHECK(std::abs(game::frameMsPercentile(times, 99.0) - 10.0) < 1e-6);
    times[3] = 0.030;
    TEST_CHECK(std::abs(game::frameMsPercentile(times, 99.0) - 30.0) < 1e-6);
    std::vector<f64> none;
    TEST_CHECK(game::frameMsPercentile(none, 99.0) == 0.0);
    // Live connection "stats" topic: batches from missing sources are omitted
    const std::string json = perf.json();
    TEST_CHECK(json.rfind("{\"seconds\":", 0) == 0 && json.find("\"frames\":2") != std::string::npos && json.back() == '}');
    TEST_CHECK(json.find("\"game\"") == std::string::npos && json.find("\"render\"") == std::string::npos);
}

#if MEALKIT_HAS_ZONE_TIMING
TEST_CASE(game, benchmark_zones) {
    const auto name = [](u32 i) { return i ? "second" : "first"; };
    game::Benchmark none({1.0, 0.0});
    none.frame(0.016, true, nullptr);
    TEST_CHECK(none.zonesText(name).empty()); // a run that didn't time zones has no zone file
    game::Benchmark bench({1.0, 0.02});
    const f64 one[] = {0.001}, two[] = {0.002, 0.030};
    bench.zones(1, one);
    TEST_CHECK(!bench.frame(0.030, true, nullptr)); // warmup: neither the frame nor its zones
    bench.zones(1, one);
    TEST_CHECK(!bench.frame(0.016, true, nullptr));
    bench.zones(2, two);
    TEST_CHECK(!bench.frame(0.040, true, nullptr));
    TEST_CHECK(bench.framesText() == "16.000\n40.000\n");
    TEST_CHECK(bench.zonesText(name) == "first\tsecond\n1.000\n2.000\t30.000\n");
}
#endif
#endif

TEST_CASE(game, project_file) {
    const std::string path = executableDirectory() + "\\test.project";
    // Reads even with the old format (key=value) and new format (path value) mixed
    TEST_CHECK(writeTextFile(path, "# header line\r\nname=Old\r\nengine = D:\\My Engine\r\n"
                                   "scene scenes/b.scene\r\ngame.port 99\r\nfutureKey 1 2\r\n"));
    game::ProjectFile p;
    TEST_CHECK(game::loadProjectFile(path, p));
    TEST_CHECK(p.settings.name == "Old" && p.settings.engine == "D:\\My Engine" && p.settings.scene == "scenes/b.scene");
    TEST_CHECK(p.gameFields.size() == 1 && p.gameFields[0].first == "port" && p.gameFields[0].second == "99");
    TEST_CHECK(p.unknownFields.size() == 1 && p.unknownFields[0].second == "1 2");
    TEST_CHECK(p.header == "# header line\n");
    TEST_CHECK(game::startSceneAsset(p.settings) == "assets/scenes/b.scene");

    // Saving writes the new format, rereading gives the same values
    TEST_CHECK(game::saveProjectFile(path, p));
    std::string saved;
    TEST_CHECK(readTextFile(path, saved) && saved.find("engine D:\\My Engine\n") != std::string::npos &&
               saved.find("game.port 99\n") != std::string::npos);
    game::ProjectFile q;
    TEST_CHECK(game::loadProjectFile(path, q));
    TEST_CHECK(q.settings.name == "Old" && q.settings.engine == p.settings.engine && q.gameFields == p.gameFields &&
               q.unknownFields == p.unknownFields && q.header == p.header);
    removeFile(path);

    // Render defaults (docs/DECISIONS.md 2026-12-17): no automatic resolution drop, Forward+ switches on by itself above 64 lights
    {
        const game::ProjectSettings defaults;
        TEST_CHECK(!defaults.dynamicResolution && defaults.forwardPlus == game::ForwardPlusSetting::Auto);
        TEST_CHECK(defaults.forwardPlusAutoLights == 64 && defaults.forwardPlusMaxLights == 4096);
        // On is read by name, and survives a save; the old `forwardPlus true` is not a name, so the item keeps its default
        TEST_CHECK(writeTextFile(path, "name T\nforwardPlus On\nforwardPlusMaxLights 9000\n"));
        game::ProjectFile on;
        TEST_CHECK(game::loadProjectFile(path, on));
        TEST_CHECK(on.settings.forwardPlus == game::ForwardPlusSetting::On && on.settings.forwardPlusMaxLights == 9000);
        TEST_CHECK(writeTextFile(path, "name T\nforwardPlus true\n"));
        game::ProjectFile old;
        TEST_CHECK(game::loadProjectFile(path, old));
        TEST_CHECK(old.settings.forwardPlus == game::ForwardPlusSetting::Auto);
        removeFile(path);
    }

    // All engine items are hash-excluded: only hash targets go into the content hash
    game::ProjectSettings other = q.settings;
    other.engine = "E:\\elsewhere";
    TEST_CHECK(reflect::hashOf(q.settings, reflect::kFieldView) == reflect::hashOf(other, reflect::kFieldView));
}

MEALKIT_STRUCT(FakeState) {
    MEALKIT_FIELD(u32, tick, 0, "틱");
    MEALKIT_FIELD(u32, sum, 0, "입력 합");
    MEALKIT_FIELD(physics::BodyId, ball, physics::kInvalidBody, "공");
};

int g_globalCounter = 0; // deliberately created global state (the shadow simulation must catch it)

struct FakeEvent {
    u32 tick = 0;
};

struct FakeWorld {
    FakeState state;
    physics::PhysicsWorld physics;
    sim::TickEvents<FakeEvent, 4> events;
    bool useGlobal = false; // mixes in global state → determinism violation
    u32 undeclared = 0;     // undeclared state → rewind verification must catch it
    bool useUndeclared = false;

    void reset(u32 threads) {
        physics.init(256, threads);
        physics.setGravity({0.0f, -10.0f, 0.0f});
        physics::BodyDesc ground;
        ground.motion = physics::Motion::Static;
        physics.createBox({10.0f, 0.5f, 10.0f}, ground);
        physics::BodyDesc d;
        d.position = {0.0f, 5.0f, 0.0f};
        state = FakeState{};
        state.ball = physics.createSphere(0.5f, d);
    }
    void step(const net::TickInputs& in) {
        events.clear();
        state.sum += in.players[0].bytes[0];
        if (useGlobal) state.sum += static_cast<u32>(g_globalCounter++);
        if (useUndeclared) state.sum += undeclared++;
        if (state.tick % 20 == 0) physics.addLinearVelocity(state.ball, {0.5f, 6.0f, 0.0f});
        physics.step(1.0f / 30.0f, 1);
        events.push({state.tick});
        ++state.tick;
    }
    u64 hash() const {
        Hasher h;
        reflect::hashStruct(reflect::typeOf<FakeState>(), &state, h);
        physics.hashState(h);
        return h.value;
    }
};

// Runs ticks ticks with an offline session
void runFake(game::Simulation<FakeWorld>& sim, net::LockstepSession& session, u32 ticks) {
    auto sample = [](u32 tick) {
        net::PlayerInput pi;
        pi.bytes[0] = static_cast<u8>(tick * 7 + 3);
        return pi;
    };
    u32 events = 0;
    const u32 before = sim.nextTick();
    auto onTick = [&](const FakeWorld& w) { events += w.events.size(); };
    for (u32 i = 0; i < ticks * 4 && sim.nextTick() < ticks; ++i) sim.update(session, 1.0 / 30.0, sample, onTick);
    TEST_CHECK(events == sim.nextTick() - before); // events go to the view side every tick
}

// Several players on one PC: each is asked for its input, and has its own not yet executed ones. The old sample(tick) plays the first one only
TEST_CASE(game, simulation_local_players) {
    net::LockstepSession session;
    TEST_CHECK(session.setLocalPlayers(3));
    session.startOffline(1, 0);
    game::Simulation<FakeWorld> sim;
    sim.start({}, 1.0f / 30.0f, [](FakeWorld& w, u32 threads) { w.reset(threads); });
    u32 asked[session::kMaxLocalPlayers] = {}, wrong = 0;
    const auto sample = [&](u32 tick, u32 localPlayer) {
        ++asked[localPlayer];
        net::PlayerInput in;
        in.bytes[0] = static_cast<u8>(tick * 5 + localPlayer * 50);
        return in;
    };
    const auto onTick = [](const FakeWorld&) {};
    for (u32 i = 0; i < 100 && sim.nextTick() < 20; ++i) {
        sim.update(session, 1.0 / 30.0, sample, onTick);
        for (u32 p = 0; p < 3; ++p)
            sim.forEachPendingInput([&](u32 target, const net::PlayerInput& in) {
                if (in.bytes[0] != static_cast<u8>((target - session.inputDelay()) * 5 + p * 50)) ++wrong;
            }, p);
        sim.forEachPendingInput([&](u32, const net::PlayerInput&) { ++wrong; }, 3); // nobody
    }
    TEST_CHECK(sim.nextTick() == 20 && asked[0] == 20 && asked[1] == 20 && asked[2] == 20 && asked[3] == 0 && wrong == 0);
    sim.update(session, 1.0 / 30.0, [](u32) { return net::PlayerInput{}; }, onTick);
    TEST_CHECK(sim.nextTick() == 21);
}

// The number of players on this PC stays when the session changes, up to what the game takes
#if MEALKIT_TEST_FRONT
TEST_CASE(game, match_local_players) {
    game::MatchServiceConfig config;
    config.defaultMaxPlayers = 3;
    game::MatchService matches;
    matches.init(config);
    TEST_CHECK(matches.localPlayers() == 1 && matches.setLocalPlayers(2) && !matches.setLocalPlayers(4) && !matches.setLocalPlayers(0));
    TEST_CHECK(matches.localPlayers() == 2 && matches.playOffline() && matches.session().lobbyPlayerCount() == 2);
    TEST_CHECK(matches.setLocalPlayers(3) && matches.session().lobbyPlayerCount() == 3); // in the lobby too
    TEST_CHECK(matches.start() && matches.session().playerCount() == 3 && !matches.setLocalPlayers(1));
    matches.leave();
    TEST_CHECK(matches.localPlayers() == 3 && matches.setLocalPlayers(1));
}

TEST_CASE(game, start_language) {
    const std::vector<std::string> have = {"en", "ko", "pt-BR", "zh-Hant"};
    const auto start = [&have](std::vector<std::string> wanted) { return game::startLanguage(wanted, have, "ko"); };
    TEST_CHECK(start({"en-US"}) == "en" && start({"ko_KR"}) == "ko" && start({"zh-Hant-TW"}) == "zh-Hant");
    TEST_CHECK(start({"fr-FR", "en-GB"}) == "en"); // the next one the player reads
    TEST_CHECK(start({"pt"}) == "pt-BR" && start({"pt-PT"}) == "pt-BR");
    TEST_CHECK(start({"fr"}) == "ko" && start({}) == "ko" && start({""}) == "ko"); // the project's own
}

TEST_CASE(game, split_views_and_pads) {
    const render::Viewport whole{10.0f, 20.0f, 1280.0f, 721.0f};
    TEST_CHECK(game::splitArea(whole, 0, 1).width == 1280.0f && game::splitArea(whole, 0, 1).x == 10.0f);
    for (u32 count = 2; count <= 4; ++count)
        for (u32 i = 0; i < count; ++i) {
            const render::Viewport a = game::splitArea(whole, i, count);
            TEST_CHECK(a.x >= whole.x && a.y >= whole.y && a.x + a.width <= whole.x + whole.width && a.y + a.height <= whole.y + whole.height);
            TEST_CHECK(a.x == std::floor(a.x) && a.y == std::floor(a.y) && a.width > 600.0f && a.height > (count == 2 ? 700.0f : 350.0f));
            for (u32 k = 0; k < i; ++k) { // they don't overlap
                const render::Viewport b = game::splitArea(whole, k, count);
                TEST_CHECK(a.x >= b.x + b.width || b.x >= a.x + a.width || a.y >= b.y + b.height || b.y >= a.y + a.height);
            }
        }

    i32 pads[game::kMaxLocalPlayers] = {-1, -1, -1, -1};
    const auto are = [&](i32 a, i32 b, i32 c, i32 d) { return pads[0] == a && pads[1] == b && pads[2] == c && pads[3] == d; };
    game::assignPads({false, true, false, false}, 1, pads);
    TEST_CHECK(are(1, -1, -1, -1));
    game::assignPads({false, true, false, false}, 2, pads); // the second player joins: the only gamepad is theirs, the first has the keyboard
    TEST_CHECK(are(-1, 1, -1, -1));
    game::assignPads({true, true, false, false}, 2, pads); // one more: nobody's changes
    TEST_CHECK(are(0, 1, -1, -1));
    game::assignPads({true, true, false, false}, 3, pads);
    TEST_CHECK(are(-1, 1, 0, -1));
    game::assignPads({true, false, false, false}, 3, pads); // unplugged
    TEST_CHECK(are(-1, -1, 0, -1));
    game::assignPads({true, false, false, true}, 3, pads);
    TEST_CHECK(are(-1, 3, 0, -1));
    game::assignPads({true, false, false, true}, 1, pads);
    TEST_CHECK(are(0, -1, -1, -1));
}
#endif

// The shadow World is the same match start a second time: what it warns about was said by the real one
TEST_CASE(game, shadow_start_warns_once) {
    static int warnings, errors;
    warnings = errors = 0;
    log::setSink([](log::Level level, double, const char*) { warnings += level == log::Level::Warn, errors += level == log::Level::Error; });
    game::PlayOptions options;
    options.shadow = true;
    game::Simulation<FakeWorld> sim;
    sim.start(options, 1.0f / 30.0f, [](FakeWorld& w, u32 threads) {
        w.reset(threads);
        MEALKIT_WARN("a warning of the match start");
        MEALKIT_ERROR("an error of the match start");
    });
    MEALKIT_WARN("after it"); // heard again
    log::setSink(nullptr);
    TEST_CHECK(warnings == 2 && errors == 2);
}

TEST_CASE(game, simulation_shadow_and_rewind) {
    { // normal: the shadow simulation is quiet and rewinding and rerunning matches the recording
        net::LockstepSession session;
        session.startOffline(1, 0);
        game::PlayOptions options;
        options.shadow = true;
        options.record = true;
        game::Simulation<FakeWorld> sim;
        sim.start(options, 1.0f / 30.0f, [](FakeWorld& w, u32 threads) { w.reset(threads); });
        runFake(sim, session, 400);
        TEST_CHECK(sim.nextTick() == 400 && !sim.shadow().desynced);
        const u64 liveHash = sim.world().hash();
        const u32 liveSum = sim.world().state.sum;

        sim.setPaused(true);
        const game::Timeline t = sim.timeline();
        TEST_CHECK(t.recording && t.first == 300 - 2 * 150 && t.live == 400); // snapshots at ticks 0, 150, 300
        TEST_CHECK(sim.seek(37) && sim.world().state.tick == 37 && sim.timeline().viewingPast);
        TEST_CHECK(sim.seek(333) && sim.world().state.tick == 333);
        sim.stepOnce();
        TEST_CHECK(sim.world().state.tick == 334);
        TEST_CHECK(sim.replayError().empty());
        sim.setPaused(false); // back to the present
        TEST_CHECK(sim.world().hash() == liveHash && sim.world().state.sum == liveSum && !sim.timeline().viewingPast);

        sim.setPaused(true); // one tick forward from the current tick
        sim.stepOnce();
        runFake(sim, session, 401);
        TEST_CHECK(sim.nextTick() == 401);
        sim.setPaused(false);
        runFake(sim, session, 420);
        TEST_CHECK(sim.nextTick() == 420 && !sim.shadow().desynced);
    }
    { // without recording: pausing and stepping work, nothing is kept, rewinding is refused. Turned on during the match it reaches back to that tick
        net::LockstepSession session;
        session.startOffline(1, 0);
        game::Simulation<FakeWorld> sim;
        sim.start(game::PlayOptions{}, 1.0f / 30.0f, [](FakeWorld& w, u32 threads) { w.reset(threads); });
        runFake(sim, session, 400);
        game::Timeline t = sim.timeline();
        TEST_CHECK(!t.recording && t.first == 400 && t.live == 400 && t.memoryBytes == 0);
        sim.setPaused(true);
        sim.stepOnce();
        runFake(sim, session, 401);
        TEST_CHECK(sim.nextTick() == 401 && sim.timeline().paused && !sim.seek(200));
        sim.setRecording(true);
        sim.setPaused(false);
        runFake(sim, session, 800);
        const u64 liveHash = sim.world().hash();
        sim.setPaused(true);
        t = sim.timeline();
        TEST_CHECK(t.recording && t.first == 401 && t.live == 800 && t.memoryBytes > 0);
        TEST_CHECK(sim.seek(100) && sim.world().state.tick == 401); // no further back than where it was turned on
        TEST_CHECK(sim.seek(620) && sim.world().state.tick == 620 && sim.replayError().empty());
        sim.setRecording(false); // while a past tick is shown: back to the present
        t = sim.timeline();
        TEST_CHECK(!t.recording && !t.viewingPast && t.memoryBytes == 0 && sim.world().hash() == liveHash);
        sim.setPaused(false);
        runFake(sim, session, 820);
        TEST_CHECK(sim.nextTick() == 820);
    }
    { // global state → the shadow simulation catches it on the first tick and pauses
        net::LockstepSession session;
        session.startOffline(1, 0);
        game::PlayOptions options;
        options.shadow = true;
        game::Simulation<FakeWorld> sim;
        sim.start(options, 1.0f / 30.0f, [](FakeWorld& w, u32 threads) {
            w.reset(threads);
            w.useGlobal = true;
        });
        runFake(sim, session, 10);
        TEST_CHECK(sim.shadow().desynced && sim.shadow().tick == 0 && sim.timeline().paused);
        TEST_CHECK(!sim.shadow().diff.empty() && sim.shadow().diff[0].rfind("sum:", 0) == 0);
    }
    { // undeclared state → rewind verification catches it
        net::LockstepSession session;
        session.startOffline(1, 0);
        game::PlayOptions options;
        options.record = true;
        game::Simulation<FakeWorld> sim;
        sim.start(options, 1.0f / 30.0f, [](FakeWorld& w, u32 threads) {
            w.reset(threads);
            w.useUndeclared = true;
        });
        runFake(sim, session, 60);
        sim.setPaused(true);
        sim.seek(30);
        TEST_CHECK(!sim.replayError().empty());
    }
}

} // namespace
