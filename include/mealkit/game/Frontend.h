// Vendored copy of module-game v0.2.108; change it in that repo (tools\module.ps1 update), not here.
#pragma once

#include "mealkit/core/Types.h"
#include "mealkit/game/GameContext.h"
#include "mealkit/game/GameData.h"
#include "mealkit/game/MatchService.h"
#include "mealkit/game/Moderation.h"
#include "mealkit/game/PhotoMode.h"
#include "mealkit/game/StageCues.h"
#include "mealkit/game/TouchControls.h"
#include "mealkit/input/Actions.h"
#include "mealkit/loc/Strings.h"
#include "mealkit/platform/Gamepad.h"
#include "mealkit/render/Renderer.h"
#include "mealkit/settings/Settings.h"
#include "mealkit/ui/Ui.h"

#include <string>
#include <utility>
#include <vector>

namespace mealkit {
class FrameLimiter;
class Input;
class Window;
} // namespace mealkit

// Bundle of view-side services for windowed games (docs/CODING_MODEL.md "Frame loop for running windowed games").
// The shipping exe (game::runGame), editor play, and join windows each have one and run it in the same order:
//   front.init(config);                                  // read bindings/strings/UI/settings (calling again rereads)
//   GameContext ctx = front.context(window, renderer, models, match);   // match: MatchService holding the session
//   every frame: set ctx.viewport/allow flags → front.update(now, dt, input, padAllowed, ctx) → game.update(ctx, dt)
//             → front.afterGameUpdate → game.buildFrame → front.afterBuildFrame(frame) → after 3D front.renderUi(renderer)
// game::FrameViews (game/Views.h) does the part from game.buildFrame to the 3D, for one view or several (split screen)
// Photo mode (front.photo()) decides the time game.update, feedback and game.buildFrame get: gameDt(dt), gameTime(now), no update at all while frozen.
// Sound/feedback are created and updated by the owner (executable, editor). The editor shares them with the [Sound]/[Feedback] previews.
namespace mealkit::game {

// Standard subtitle screen (assets/ui/subtitles.ui, if present): at the bottom of the screen when a sound with subtitles plays (player setting gameplay.subtitles)
MEALKIT_STRUCT(SubtitleLineVm) {
    MEALKIT_FIELD(std::string, text, {}, "Subtitle text");
};
MEALKIT_VIEWMODEL(SubtitlesVm) {
    MEALKIT_LIST(SubtitleLineVm, lines, 4, "Subtitle lines");
    MEALKIT_FIELD(bool, raised, false, "A dialogue box is open at the bottom of the screen: the lines stand above it");
};
inline constexpr const char* kSubtitleScreen = "ui/subtitles.ui"; // relative to assets
inline constexpr i32 kSubtitleLayer = 5;                         // above HUD, below menus

struct FrontendConfig {
    render::Renderer* renderer = nullptr; // where the game UI draws
    audio::Engine* audio = nullptr;
    feedback::Player* feedback = nullptr;
    // Where to apply the display items of player settings (window mode/size/vsync/frame limit). nullptr for the editor/automated runs
    Window* displayWindow = nullptr;
    FrameLimiter* limiter = nullptr;
    std::string language;        // game text language. Empty: the player's system decides (startLanguage)
    std::string projectLanguage; // language from mealkit.project: for a system language the game doesn't have, and for looking up missing keys
    bool lockQuality = false;    // mealkit.project qualityLock: the player's graphics preset is ignored
    std::string bindingsUserFile; // key file changed by the player. If empty, only project bindings
    std::string settingsFile;     // settings.ini. If empty, runs on defaults and doesn't save
    // View tuning (the game's ViewTuningType). If nullptr, the owner passes ctx.viewTuningData directly (editor)
    const reflect::TypeInfo* viewTuningType = nullptr;
    std::string viewTuningPath; // assets/view.tuning if empty
    std::string userFolder;     // blocked players and reports (game/Moderation.h). If empty, kept for this run only
    PhotoModeConfig photo; // photoModeConfig(project settings, user folder)
};

// What a match's sounds take from its scene, after GameInstance::start: reverb zones and floor materials (objects with a "surface" field; model
// bounds and terrain heights come from `models`). The shipping exe and editor play call it, an empty scene clears both
void setSceneSounds(audio::Engine& audio, const scene::Scene& scene, asset::ModelCache& models);

// The language a game starts in while the player picked none: the first of the system's (platform/System.h systemLanguages) that the game has in
// assets/strings, "ko-KR" also as "ko". fallback when it has none of them
std::string startLanguage(const std::vector<std::string>& wanted, const std::vector<std::string>& available, const std::string& fallback);

class Frontend {
public:
    Frontend() = default;
    Frontend(const Frontend&) = delete;
    Frontend& operator=(const Frontend&) = delete;

    void init(const FrontendConfig& config);
    // GameContext pointing at the services (window size/allow flags are set by the owner every frame)
    GameContext context(Window& window, render::Renderer& renderer, asset::ModelCache& models, MatchService& match);

    // Before game update, once per frame. If the UI takes the mouse/keyboard, turns off ctx's allow flags.
    // padAllowed: whether to pass gamepad input (shipping exe: window focus, editor: when the game view has the keyboard)
    void update(f64 now, f64 dt, const Input& input, bool padAllowed, GameContext& ctx);
    // After game.buildFrame: world-space UI camera, sound listener position, feedback screen color (added to the frame's tint)
    // view of count: split screen calls it for each in order (game::FrameViews does)
    void afterBuildFrame(render::FrameParams& frame, u32 view = 0, u32 count = 1);
    // After game.buildFrame of the first view: sounds, effects and subtitles of the cutscene it plays (FrameViews does)
    void playStage(const render::FrameParams& frame, const scene::Scene* scene);
    // After game.update: photo mode holds the cursor, which the game may have let go
    void afterGameUpdate(Window& window);
    // After 3D, before debug/editor UI
    void renderUi(render::Renderer& renderer);

    input::Actions& actions() { return m_actions; }
    // Gamepad slot of a player on this PC, -1 for none (game::assignPads): "connect a gamepad" on a screen
    i32 padOf(u32 localPlayer) const { return m_padOf[localPlayer]; }
    loc::Strings& strings() { return m_strings; }
    ui::System& ui() { return m_ui; }
    settings::Service& settings() { return m_settings; }
    Moderation& moderation() { return m_moderation; }
    PhotoMode& photo() { return m_photo; }
    const PhotoMode& photo() const { return m_photo; }
    const TouchControls& touch() const { return m_touch; }

private:
    template <class Feedback>
    void rumblePads(const Feedback& feedback);
    FrontendConfig m_config;
    input::Actions m_actions;
    Gamepads m_pads;
    input::Actions m_guests[kMaxLocalPlayers - 1]; // the other players on this PC: the same bindings, a gamepad each
    bool m_guestsLoaded = false;
    i32 m_padOf[kMaxLocalPlayers] = {-1, -1, -1, -1};
    u8 m_rumblePlayer[kMaxLocalPlayers] = {}; // the player number behind each of them
    u32 m_rumblePlayers = 0;                  // how many pads may rumble now (0: window not focused, replay, photo mode, no match)
    loc::Strings m_strings;
    ui::System m_ui;
    settings::Service m_settings;
    Moderation m_moderation;
    LiveTuning m_viewTuning;
    PhotoMode m_photo;
    TouchControls m_touch;
    ui::ScreenId m_subtitleScreen = ui::kNoScreen;
    SubtitlesVm m_subtitleVm;
    StageCues m_stageCues;
    std::vector<render::PointLight> m_frameLights[kMaxLocalPlayers]; // per view the game's lights + event lights of this frame
    std::vector<std::pair<Vec3, Vec3>> m_ears; // several views: where each hears from and its direction
    bool m_hasSubtitleScreen = false;
};

} // namespace mealkit::game
