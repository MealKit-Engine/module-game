#pragma once

#include "mealkit/core/Log.h"
#include "mealkit/core/Reflect.h"
#include "mealkit/core/Services.h"
#include "mealkit/core/Types.h"
#include "mealkit/render/Renderer.h"

#include <string>

namespace mealkit {
class Window;
namespace audio {
class Engine;
}
namespace feedback {
class Player;
}
namespace input {
class Actions;
}
namespace loc {
class Strings;
}
namespace ui {
class System;
}
namespace settings {
class Service;
}
namespace asset {
class ModelCache;
}
namespace session {
class Session;
}
namespace scene {
struct Scene;
}
namespace game {
class MatchService;
class Moderation;
}
} // namespace mealkit

// Bundle of engine services used by the game's view side (app/, view/) (docs/CODING_MODEL.md "How to access engine features").
// The engine (shipping exe main, general-purpose editor) creates it and passes it to each GameInstance function. The game doesn't keep it.
// sim/ doesn't receive this (only World&). Add game UI/debug UI here as they appear (bump kApiVersion then).
namespace mealkit::game {

inline constexpr u32 kMaxLocalPlayers = 4; // players on one PC, and views of a frame (session::kMaxLocalPlayers)

struct GameContext {
    Window& window; // window (cursor capture, focus). Game input is actions
    render::Renderer& renderer;
    asset::ModelCache& models;
    session::Session& session;
    // Open/join/leave matches (mealkit/game/MatchService.h): called by screen flow menus (host, join, playOffline, start, returnToLobby, leave)
    MatchService& match;
#if MEALKIT_HAS_AUDIO
    audio::Engine& audio; // sound event playback (mealkit/audio/Audio.h). Without a device, calls do nothing. Absent in builds without the audio module
#endif
    feedback::Player& feedback; // event → feedback (assets/game.feedback, mealkit/feedback/Feedback.h): trigger per tick event, camera shake, hitstop
    // Input actions (mealkit/input/Actions.h, assets/input.bindings): read like actions.axis2("move") without looking at keys directly.
    // The engine updates them every frame before update (devices not allowed are in released state). window.input() is for engine/debug keys only.
    input::Actions& actions;
    // Game string table (mealkit/loc/Strings.h, assets/strings/<language>.txt): text shown to players via strings.get("key")
    const loc::Strings& strings;
    // Game screen UI (mealkit/ui/Ui.h, assets/ui/*.ui): open → bind (view model) → fill the view model every frame, button actions via actions()
    ui::System& ui;
    // Player settings (mealkit/settings/Settings.h): read with values() (FOV etc., never put into the simulation), standard settings screen with open()
    settings::Service& settings;
    // Chat and names without bad words, blocked players, reports (mealkit/game/Moderation.h): what others wrote goes through text() before it is shown
    Moderation& moderation;

    // Values the engine sets every frame
    render::Viewport viewport{}; // game screen area (the scene view in the editor); in buildFrame the part of the view it is about
    bool keyboardAllowed = true; // editor: only when the game view has the keyboard
    bool mouseAllowed = true;
    // View tuning (the game's ViewTuningType value, assets/view.tuning). The engine rereads it when the file changes (even during multiplayer play).
    // The game reads it with viewTuning<ViewTuning>(). Values may change next frame, so don't keep it.
    reflect::View viewTuningData{};
    // Per-player file folder (saves mealkit/game/Save.h, settings, rebound keys). If empty, nothing is saved (automated runs, join windows)
    std::string userFolder;
    // Match scene (same as what's passed to start). Used for pre-match screens (background behind menus). May change next frame, so don't keep it
    const scene::Scene* scene = nullptr;
    // Split screen (GameInstance::viewCount): in buildFrame which view to draw, 0 to viewCount - 1. View 0 is this PC's first player's
    u32 view = 0, viewCount = 1;
    // Input actions of the other players on this PC (actionsOf), by local player index
    input::Actions* guestActions[kMaxLocalPlayers] = {};

    // What a player on this PC presses. localPlayer: the index of session.localPlayerAt, not the player index. 0 is `actions`
    input::Actions& actionsOf(u32 localPlayer) const {
        MEALKIT_ASSERT(localPlayer == 0 || (localPlayer < kMaxLocalPlayers && guestActions[localPlayer]));
        return localPlayer ? *guestActions[localPlayer] : actions;
    }

    // Services outside this struct (modules a game adds to its preset, such as online): core/Services.h registry.
    // Including the module's header already needs the module in the build, and its owner provides it before game code runs.
    template <class T>
    T& get() const {
        return services::get<T>();
    }

    template <class T>
    const T& viewTuning() const {
        MEALKIT_ASSERT(!viewTuningData.data || viewTuningData.type == &reflect::typeOf<T>());
        if (!viewTuningData.data) { // the engine didn't pass it (no ViewTuningType in the game module): the declaration's defaults
            static const T defaults{};
            return defaults;
        }
        return *static_cast<const T*>(viewTuningData.data);
    }
};

// Adding or removing a GameContext member breaks this declaration on purpose: add the service to ContextServices below (and to the
// held list in MealKit/tools/check_context_access.ps1), then update the names below. 11 services + 9 per-frame values (+1 service with audio).
namespace detail {
[[maybe_unused]] inline void checkGameContextMembers(GameContext& c) {
#if MEALKIT_HAS_AUDIO
    auto& [m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19, m20, m21] = c;
    (void)m1; (void)m21;
#else
    auto& [m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19, m20] = c;
    (void)m1;
#endif
    (void)m2; (void)m3; (void)m4; (void)m5; (void)m6; (void)m7; (void)m8; (void)m9; (void)m10; (void)m11; (void)m12; (void)m13; (void)m14; (void)m15; (void)m16; (void)m17; (void)m18; (void)m19; (void)m20;
}
} // namespace detail

// Provides every GameContext member as a service for one scope (game exe main, editor play session), so code that has no
// GameContext (engine modules, tools) finds them with services::get<T>(). Withdrawn in reverse order when the scope ends.
class ContextServices {
public:
    explicit ContextServices(const GameContext& ctx)
        : m_window(ctx.window), m_renderer(ctx.renderer), m_models(ctx.models), m_session(ctx.session), m_match(ctx.match),
#if MEALKIT_HAS_AUDIO
          m_audio(ctx.audio),
#endif
          m_feedback(ctx.feedback), m_actions(ctx.actions), m_strings(ctx.strings), m_ui(ctx.ui),
          m_settings(ctx.settings), m_moderation(ctx.moderation) {}

private:
    ServiceScope<Window> m_window;
    ServiceScope<render::Renderer> m_renderer;
    ServiceScope<asset::ModelCache> m_models;
    ServiceScope<session::Session> m_session;
    ServiceScope<MatchService> m_match;
#if MEALKIT_HAS_AUDIO
    ServiceScope<audio::Engine> m_audio;
#endif
    ServiceScope<feedback::Player> m_feedback;
    ServiceScope<input::Actions> m_actions;
    ServiceScope<const loc::Strings> m_strings;
    ServiceScope<ui::System> m_ui;
    ServiceScope<settings::Service> m_settings;
    ServiceScope<Moderation> m_moderation;
};

} // namespace mealkit::game
