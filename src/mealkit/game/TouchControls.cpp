#include "mealkit/game/TouchControls.h"

#include "mealkit/platform/Input.h"
#include "mealkit/platform/Paths.h"

#include <algorithm>
#include <cmath>

namespace mealkit::game {
namespace {

constexpr u32 kFirstFinger = 0xFFFFFFFFu; // the one that is the mouse
constexpr f32 kStickReach = 0.35f;        // of a stick's box: this far from the middle is full tilt
constexpr f32 kSlack = 0.15f;             // a finger this much of a box outside it still counts: thumbs are wide
constexpr f32 kLookGain = 3.0f;           // a finger's stroke is short compared with a mouse's

struct ButtonName {
    const char* name;
    u16 button; // 0: a trigger
    f32 TouchControlsVm::*field;
};
constexpr ButtonName kButtons[] = {
    {"A", pad::A, &TouchControlsVm::a},
    {"B", pad::B, &TouchControlsVm::b},
    {"X", pad::X, &TouchControlsVm::x},
    {"Y", pad::Y, &TouchControlsVm::y},
    {"LeftShoulder", pad::LeftShoulder, &TouchControlsVm::leftShoulder},
    {"RightShoulder", pad::RightShoulder, &TouchControlsVm::rightShoulder},
    {"LeftTrigger", 0, &TouchControlsVm::leftTrigger},
    {"RightTrigger", 0, &TouchControlsVm::rightTrigger},
    {"LeftThumb", pad::LeftThumb, nullptr},
    {"RightThumb", pad::RightThumb, nullptr},
    {"Start", pad::Start, nullptr},
    {"Back", pad::Back, nullptr},
    {"DPadUp", pad::DPadUp, nullptr},
    {"DPadDown", pad::DPadDown, nullptr},
    {"DPadLeft", pad::DPadLeft, nullptr},
    {"DPadRight", pad::DPadRight, nullptr},
};

const ButtonName* buttonOf(const std::string& name) {
    for (const ButtonName& b : kButtons)
        if (name == b.name) return &b;
    return nullptr;
}
// A stick at rest is never quite at 0
bool used(const PadState& p) {
    const f32 most = std::max({std::fabs(p.leftX), std::fabs(p.leftY), std::fabs(p.rightX), std::fabs(p.rightY), p.leftTrigger, p.rightTrigger});
    return p.connected && (p.buttons != 0 || most > 0.4f);
}
bool isStick(const std::string& name) { return name == "LeftStick" || name == "RightStick"; }

} // namespace

void TouchControls::touch(ui::System& ui, const Input& input, u32 finger, Vec2 at, bool starts) {
    auto held = std::find_if(m_held.begin(), m_held.end(), [&](const Held& h) { return h.finger == finger; });
    if (held == m_held.end()) {
        if (!starts) return;
        Held h;
        h.finger = finger, h.at = at;
        if (!ui.runtime().coveredAt(m_screen, at.x, at.y)) { // no menu in front
            const ui::ScreenInfo info = ui.info(m_screen);
            f32 nearest = 1e9f;
            for (const ui::NodeBox& box : ui.boxes(m_screen)) {
                if (!box.visible || (!isStick(box.name) && !buttonOf(box.name))) continue;
                const Vec2 half{box.w * 0.5f * info.scale, box.h * 0.5f * info.scale};
                const Vec2 center{info.originX + box.x * info.scale + half.x, info.originY + box.y * info.scale + half.y};
                const Vec2 off{std::fabs(at.x - center.x) / std::max(half.x, 1.0f), std::fabs(at.y - center.y) / std::max(half.y, 1.0f)};
                const f32 far = std::max(off.x, off.y);
                if (far > 1.0f + 2.0f * kSlack || far >= nearest) continue;
                nearest = far;
                h.control = box.name, h.center = center, h.scale = info.scale;
                h.reach = std::max(half.x * 2.0f * kStickReach, 1.0f);
            }
            const bool onScreen = finger == kFirstFinger ? ui.wantsMouse() : ui.wantsFinger(finger); // the HUD's own buttons
            h.looks = h.control.empty() && !onScreen;
        }
        m_held.push_back(h);
        held = m_held.end() - 1;
    }
    held->here = true;
    if (held->looks) m_look += (at - held->at) * (kLookGain * 96.0f / std::max(input.dpi(), 1.0f));
    held->at = at;
    if (const ButtonName* b = buttonOf(held->control)) {
        m_pad.buttons = static_cast<u16>(m_pad.buttons | b->button);
        if (held->control == "LeftTrigger") m_pad.leftTrigger = 1.0f;
        if (held->control == "RightTrigger") m_pad.rightTrigger = 1.0f;
        if (b->field) m_vm.*b->field = 1.0f;
    } else if (isStick(held->control)) {
        Vec2 tilt = (at - held->center) * (1.0f / held->reach);
        if (const f32 far = length(tilt); far > 1.0f) tilt = tilt * (1.0f / far);
        const Vec2 knob = tilt * (held->reach / std::max(held->scale, 1e-4f));
        const bool left = held->control == "LeftStick";
        (left ? m_pad.leftX : m_pad.rightX) = tilt.x;
        (left ? m_pad.leftY : m_pad.rightY) = -tilt.y; // up is +
        (left ? m_vm.leftX : m_vm.rightX) = knob.x;
        (left ? m_vm.leftY : m_vm.rightY) = knob.y;
    }
}

void TouchControls::update(ui::System& ui, const Input& input, const PadState& gamepad, bool wanted) {
    if (input.mouseDown(MouseButton::Left) || !input.fingers().empty() || !gamepad.connected) m_gamepadPlays = false;
    else if (used(gamepad)) m_gamepadPlays = true;
    wanted = wanted && !m_gamepadPlays;
    m_pad = {};
    m_look = {};
    m_vm = {};
    if (wanted && !m_looked) {
        m_looked = true;
        m_exists = !findAsset(std::string("assets/") + kTouchScreen).empty();
    }
    if (m_screen != ui::kNoScreen && !ui.isOpen(m_screen)) { // closeAll
        m_screen = ui::kNoScreen;
        ui.setTouchControls({});
    }
    if (!wanted || !m_exists) {
        if (m_screen != ui::kNoScreen) ui.close(m_screen), ui.setTouchControls({});
        m_screen = ui::kNoScreen;
        m_held.clear();
        m_looked = m_looked && wanted; // the next match looks again: the file may be new
        return;
    }
    if (m_screen == ui::kNoScreen) {
        m_screen = ui.open(kTouchScreen, kTouchLayer);
        ui.bind(m_screen, m_vm);
        m_untilNames = 0;
    }
    if (m_untilNames-- == 0) { // what "<action:jump>" in a text shows. Not every frame, for its strings; often until the screen is laid out
        std::vector<std::string> names;
        for (const ui::NodeBox& box : ui.boxes(m_screen))
            if (box.visible && (isStick(box.name) || buttonOf(box.name))) names.push_back(box.name);
        m_untilNames = names.empty() ? 0 : 15;
        ui.setTouchControls(std::move(names));
    }
    m_pad.connected = true;
    for (Held& h : m_held) h.here = false;
    if (input.mouseDown(MouseButton::Left)) touch(ui, input, kFirstFinger, {input.mouseX(), input.mouseY()}, input.mousePressed(MouseButton::Left));
    for (const Finger& f : input.fingers()) touch(ui, input, f.id, {f.x, f.y}, true);
    std::erase_if(m_held, [](const Held& h) { return !h.here; });
}

} // namespace mealkit::game
