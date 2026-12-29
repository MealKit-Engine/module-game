#pragma once

#include "mealkit/core/Reflect.h"
#include "mealkit/core/Types.h"
#include "mealkit/input/Actions.h"
#include "mealkit/render/Renderer.h"
#include "mealkit/ui/Ui.h"

#include <string>

namespace mealkit {
class Input;
}

// Photo mode (project setting photoMode, docs/CODING_MODEL.md "Photo mode"): the player stops the game, flies a camera of their own around, sets
// zoom, tilt, depth of field and exposure, and saves pictures larger than the window. View only: the simulation never hears of it.
// Solo play and replays stand still meanwhile and can go on tick by tick. A match with other players can't wait for one of them, so there it
// needs the setting photoModeOnline (it shows what the player's own camera would not) and the match goes on.
// Frontend owns it and gives it the player's input instead of the game; the shipping exe and editor play ask it for the game's time.
// Its keys are the photo.* actions of assets/input.bindings: toggle move height fast look turn zoom roll focus blur exposure step hide shoot.
namespace mealkit::game {

struct ProjectSettings;

// The panel (assets/ui/photo.ui, if present; the only screen drawn meanwhile). Never on a picture
MEALKIT_VIEWMODEL(PhotoVm) {
    MEALKIT_FIELD(f32, fov, 60.0f, "Field of view (degrees)");
    MEALKIT_FIELD(f32, roll, 0.0f, "Tilt (degrees)");
    MEALKIT_FIELD(bool, blur, false, "Depth of field is on");
    MEALKIT_FIELD(f32, focus, 8.0f, "Focus distance (m)");
    MEALKIT_FIELD(f32, exposure, 0.0f, "Exposure (stops, 0: the game's)");
    MEALKIT_FIELD(u32, width, 0, "Width of a picture (px)");
    MEALKIT_FIELD(u32, height, 0, "Height of a picture (px)");
    MEALKIT_FIELD(bool, frozen, false, "The game stands still (solo play, replays)");
    MEALKIT_FIELD(bool, atLimit, false, "The camera is as far from the start as the game allows");
    MEALKIT_FIELD(bool, saving, false, "A picture is being saved");
    MEALKIT_FIELD(bool, saved, false, "The last picture was saved (for a few seconds)");
    MEALKIT_FIELD(bool, failed, false, "The last picture could not be saved (for a few seconds)");
    MEALKIT_FIELD(std::string, file, {}, "File name of the last picture");
};
inline constexpr const char* kPhotoScreen = "ui/photo.ui"; // relative to assets
inline constexpr i32 kPhotoLayer = 90;

struct PhotoModeConfig {
    bool enabled = false;
    bool online = false;   // also in a match with other players
    f32 distance = 0.0f;   // m the camera may leave where it started (0: no limit)
    u32 scale = 2;         // pictures: times the window's size
    std::string folder;    // where they go
    std::string userFile;  // the player's key file (FrontendConfig::bindingsUserFile)
    bool blur = false;     // the project's depth of field, which comes back at the end
    f32 focus = 8.0f, blurRadius = 6.0f;
};
// From the project's settings; `folder` is the user folder (the pictures go to photos/ in it)
PhotoModeConfig photoModeConfig(const ProjectSettings& settings, const std::string& folder);

// The free camera. Its start comes from the game's frame; on its own so tests need no window
struct PhotoCamera {
    Vec3 position, start;
    f32 yaw = 0.0f, pitch = 0.0f, roll = 0.0f; // radians
    f32 fov = 60.0f;                           // vertical, degrees
    f32 nearPlane = 0.1f, farPlane = 500.0f, aspect = 1.0f;

    // False (and nothing taken) for an orthographic camera: a 2D game keeps its own
    bool take(const render::FrameParams& frame);
    void apply(render::FrameParams& frame) const;
    // turn: radians right and down; move: meters right, up, forward. True: held back at `limit` m from the start (0: none)
    bool fly(Vec2 turn, Vec3 move, f32 limit);
    Vec3 forward() const;
};

class PhotoMode {
public:
    void init(const PhotoModeConfig& config, ui::System& ui, render::Renderer* renderer);

    struct Devices {
        const Input& input;
        const PadState& pad;
        bool keyboard = false, mouse = false;
        f32 mouseScale = 1.0f, padScale = 1.0f; // the player's look settings
        bool invertMouse = false, invertPad = false;
    };
    // Once per frame after the game's actions. `possible`: a match is running; `alone`: nobody waits for this player
    void update(f64 now, f64 dt, const Devices& devices, bool toggled, bool possible, bool alone);

    void stop() { if (m_active) close(); } // the owner goes away in the middle of it: the renderer gets its settings back

    bool enabled() const { return m_config.enabled; }
    bool active() const { return m_active; }
    // The player's input isn't the game's: while active, and after it until the keys that closed it are up
    bool holdsInput() const { return m_active || m_closing; }
    bool frozen() const { return m_active && m_alone; }
    // This frame's time for the game (0 while it stands still, a tick for a step), and the clock for GameInstance::buildFrame without the time stood still
    f64 gameDt(f64 dt) const { return frozen() ? m_step : dt; }
    f64 gameTime(f64 now) const { return now - m_stopped; }

    // After the game's buildFrame: the photo camera instead of the game's, and its depth of field and exposure
    void apply(render::FrameParams& frame);
    bool hidesUi() const { return m_active && (m_hidden || !m_ui || !m_ui->isOpen(m_screen)); }

private:
    void open();
    void close();
    void shoot();

    PhotoModeConfig m_config;
    ui::System* m_ui = nullptr;
    render::Renderer* m_renderer = nullptr;
    input::Actions m_actions; // its own: the game's see released keys
    PhotoVm m_vm;
    ui::ScreenId m_screen = ui::kNoScreen;
    PhotoCamera m_camera;
    bool m_active = false, m_closing = false, m_alone = false, m_hidden = false;
    bool m_taken = false, m_flat = false; // the camera has its start; the game's is orthographic
    bool m_blur = false;
    f32 m_focus = 8.0f, m_exposure = 0.0f;
    f64 m_step = 0.0, m_stopped = 0.0, m_last = 0.0, m_shown = 0.0; // m_shown: seconds left of "saved"
};

} // namespace mealkit::game
