#pragma once

#include "mealkit/core/Math.h"
#include "mealkit/core/Reflect.h"
#include "mealkit/core/Types.h"
#include "mealkit/platform/Gamepad.h"
#include "mealkit/ui/Ui.h"

#include <string>
#include <vector>

namespace mealkit {
class Input;
}

// On-screen controls for phones and tablets: a screen of the game, assets/ui/touch.ui, whose boxes are the parts of a gamepad. A box
// named LeftStick or RightStick is a stick, one named A, B, X, Y, LeftShoulder, RightShoulder, LeftTrigger, RightTrigger, LeftThumb, RightThumb,
// Start, Back, DPadUp, DPadDown, DPadLeft or DPadRight is that button: the names of "pad" in input.bindings. So what the controls do is written in
// the bindings already, and every game that can be played with a gamepad needs only the screen. A finger that comes down beside them turns the camera
// (input::Actions::addLook), if no screen is there.
// The Frontend shows the screen during a match while the pointer is a finger. A gamepad hides it when it is used, not by being connected (the iOS
// Simulator always has one), and the next touch brings it back. Without the file nothing changes:
// the first finger is the left mouse button. "<action:jump>" in a text names the box for the action, as the theme's "prompt touch.A <text>" says. To try it on a PC: --touch (the mouse is the finger).
namespace mealkit::game {

inline constexpr const char* kTouchScreen = "ui/touch.ui"; // relative to assets
inline constexpr i32 kTouchLayer = 0;                      // with the HUD, so a dialogue box (layer 1) is in front of it, like the menus

// What touch.ui can show: bind "offsetField leftX leftY" on a stick's knob and "opacityField a" on the look of a held button
MEALKIT_VIEWMODEL(TouchControlsVm) {
    MEALKIT_FIELD(f32, leftX, 0.0f, "Left stick: how far its knob is from the middle");
    MEALKIT_FIELD(f32, leftY, 0.0f, "Left stick: how far its knob is from the middle, down");
    MEALKIT_FIELD(f32, rightX, 0.0f, "Right stick: how far its knob is from the middle");
    MEALKIT_FIELD(f32, rightY, 0.0f, "Right stick: how far its knob is from the middle, down");
    MEALKIT_FIELD(f32, a, 0.0f, "A is held (0 or 1)");
    MEALKIT_FIELD(f32, b, 0.0f, "B is held (0 or 1)");
    MEALKIT_FIELD(f32, x, 0.0f, "X is held (0 or 1)");
    MEALKIT_FIELD(f32, y, 0.0f, "Y is held (0 or 1)");
    MEALKIT_FIELD(f32, leftShoulder, 0.0f, "Left shoulder button is held (0 or 1)");
    MEALKIT_FIELD(f32, rightShoulder, 0.0f, "Right shoulder button is held (0 or 1)");
    MEALKIT_FIELD(f32, leftTrigger, 0.0f, "Left trigger is held (0 or 1)");
    MEALKIT_FIELD(f32, rightTrigger, 0.0f, "Right trigger is held (0 or 1)");
};

class TouchControls {
public:
    // After the screens' update, once a frame. gamepad: the real one; wanted: a match runs and the pointer is a finger. Opens and closes the screen
    void update(ui::System& ui, const Input& input, const PadState& gamepad, bool wanted);
    bool active() const { return m_screen != ui::kNoScreen; } // the fingers are the gamepad: the game gets no mouse
    const PadState& pad() const { return m_pad; }
    Vec2 look() const { return m_look; } // what the other fingers moved this frame, in pixels as at 96 dots an inch

private:
    struct Held {
        u32 finger = 0;
        bool here = false;
        bool looks = false;
        std::string control; // empty: none (it is on a screen, or it turns the camera)
        Vec2 center{};       // pixels
        f32 reach = 1.0f;    // of a stick, pixels
        f32 scale = 1.0f;    // pixels in a unit of the screen
        Vec2 at{};
    };
    void touch(ui::System& ui, const Input& input, u32 finger, Vec2 at, bool starts);

    ui::ScreenId m_screen = ui::kNoScreen;
    bool m_gamepadPlays = false; // it was used after the last touch
    i32 m_untilNames = 0; // frames
    bool m_looked = false, m_exists = false; // whether the game has the file
    TouchControlsVm m_vm;
    PadState m_pad;
    Vec2 m_look{};
    std::vector<Held> m_held;
};

} // namespace mealkit::game
