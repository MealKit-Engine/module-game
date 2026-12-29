#include "mealkit/game/PhotoMode.h"

#include "mealkit/game/ProjectSettings.h"
#include "mealkit/platform/Input.h"
#include "mealkit/platform/Paths.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace mealkit::game {
namespace {

constexpr f32 kDegrees = 3.14159265f / 180.0f;
constexpr f32 kTurn = 0.12f * kDegrees; // per pixel at a field of view of 60 degrees; a longer lens turns slower
constexpr f32 kSpeed = 3.0f, kFast = 4.0f; // m/s, times
constexpr f32 kMinFov = 10.0f, kMaxFov = 110.0f;
constexpr f64 kSavedSeconds = 4.0;

} // namespace

PhotoModeConfig photoModeConfig(const ProjectSettings& settings, const std::string& folder) {
    PhotoModeConfig c;
#ifndef __EMSCRIPTEN__ // a browser has no folder for the pictures
    c.enabled = settings.photoMode;
#endif
    c.online = settings.photoModeOnline;
    c.distance = std::max(settings.photoModeDistance, 0.0f);
    c.scale = std::clamp(settings.photoModeScale, 1u, 4u);
    c.folder = folder + "/photos";
    c.blur = settings.depthOfField;
    c.focus = settings.depthOfFieldFocus;
    c.blurRadius = settings.depthOfFieldBlur;
    return c;
}

// ---------------------------------------------------------------- Camera

// viewProj = lookAtLH * perspectiveReversedZ: column 0 is the x axis / (aspect * tan), 1 the y axis / tan, 2 the z axis * a, 3 the z axis
bool PhotoCamera::take(const render::FrameParams& frame) {
    const Mat4& m = frame.viewProj;
    const auto column = [&m](int c) { return Vec3{m.m[0][c], m.m[1][c], m.m[2][c]}; };
    const f32 x = length(column(0)), y = length(column(1));
    const Vec3 ahead = column(3);
    if (length(ahead) < 0.5f || x <= 0.0f || y <= 0.0f) return false;
    const Vec3 f = normalize(ahead);
    position = start = frame.cameraPos;
    yaw = std::atan2(f.x, f.z);
    pitch = std::asin(std::clamp(f.y, -1.0f, 1.0f));
    roll = 0.0f;
    aspect = y / x;
    fov = std::clamp(2.0f * std::atan(1.0f / y) / kDegrees, kMinFov, kMaxFov);
    const f32 a = dot(column(2), f), b = m.m[3][2] + dot(f, position) * a; // depth = a + b / z: 1 at the near plane, 0 at the far one
    nearPlane = b / (1.0f - a);
    farPlane = a < 0.0f ? -b / a : 10000.0f;
    if (!(nearPlane > 0.0f) || !(farPlane > nearPlane)) nearPlane = 0.1f, farPlane = 1000.0f;
    return true;
}

Vec3 PhotoCamera::forward() const { return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)}; }

void PhotoCamera::apply(render::FrameParams& frame) const {
    const Vec3 f = forward(), right = normalize(cross(Vec3{0.0f, 1.0f, 0.0f}, f)), up = cross(f, right);
    frame.viewProj = lookAtLH(position, position + f, up * std::cos(roll) + right * std::sin(roll)) * perspectiveReversedZ(fov * kDegrees, aspect, nearPlane, farPlane);
    frame.cameraPos = position;
    frame.cameraForward = f;
}

bool PhotoCamera::fly(Vec2 turn, Vec3 move, f32 limit) {
    yaw = std::remainder(yaw + turn.x, 2.0f * 3.14159265f);
    pitch = std::clamp(pitch - turn.y, -89.0f * kDegrees, 89.0f * kDegrees);
    const Vec3 f = forward(), right = normalize(cross(Vec3{0.0f, 1.0f, 0.0f}, f));
    position = position + right * move.x + Vec3{0.0f, move.y, 0.0f} + f * move.z;
    const Vec3 away = position - start;
    const f32 distance = length(away);
    if (limit <= 0.0f || distance <= limit) return false;
    position = start + away * (limit / distance);
    return true;
}

// ---------------------------------------------------------------- Mode

void PhotoMode::init(const PhotoModeConfig& config, ui::System& ui, render::Renderer* renderer) {
    m_config = config;
    m_ui = &ui;
    m_renderer = renderer;
    m_screen = ui::kNoScreen; // the owner closed all screens
    m_active = m_closing = false;
    m_actions.setUserFile(config.userFile);
}

void PhotoMode::open() {
    m_actions.load(); // keys the player changed since
    m_active = true;
    m_taken = m_flat = m_hidden = false;
    m_blur = m_config.blur;
    m_focus = m_config.focus;
    m_exposure = 0.0f;
    m_shown = 0.0;
    m_vm = {};
    if (!findAsset(std::string("assets/") + kPhotoScreen).empty()) {
        m_screen = m_ui->open(kPhotoScreen, kPhotoLayer);
        m_ui->bind(m_screen, m_vm);
        m_ui->setSolo(m_screen);
    }
}

void PhotoMode::close() {
    m_active = false;
    m_closing = true;
    if (m_ui->isOpen(m_screen)) m_ui->close(m_screen);
    m_ui->setSolo(ui::kNoScreen);
    m_screen = ui::kNoScreen;
    if (m_renderer) m_renderer->setDepthOfField(m_config.blur, m_config.focus, m_config.blurRadius);
}

void PhotoMode::shoot() {
    if (!m_renderer || m_renderer->photoState() == render::PhotoState::Saving) return;
    createDirectories(m_config.folder);
    u32 last = 0; // photo_0001.png and on
    for (const std::string& f : listFiles(m_config.folder, ".png"))
        if (f.rfind("photo_", 0) == 0) last = std::max(last, static_cast<u32>(std::strtoul(f.c_str() + 6, nullptr, 10)));
    char file[32];
    std::snprintf(file, sizeof(file), "photo_%04u.png", last + 1);
    m_renderer->requestPhoto(m_config.folder + "/" + file, m_config.scale);
    m_vm.file = file;
    m_shown = kSavedSeconds;
}

void PhotoMode::update(f64 now, f64 dt, const Devices& d, bool toggled, bool possible, bool alone) {
    const f64 passed = now - m_last;
    m_last = now;
    if (!m_config.enabled) return;
    const auto read = [&] {
        m_actions.setLookSettings(d.mouseScale, d.padScale, d.invertMouse, d.invertPad);
        m_actions.update(d.input, d.pad, d.keyboard, d.mouse, dt);
    };
    m_step = 0.0;
    if (m_closing) {
        read();
        m_closing = m_actions.down("photo.toggle") || m_actions.down("ui.back");
        return;
    }
    if (!m_active) {
        if (!toggled || !possible || !(alone || m_config.online)) return;
        m_alone = alone;
        open();
        read(); // the press that opened it isn't one to close it
        m_vm.frozen = alone;
        return;
    }
    read();
    if (!possible || (!alone && !m_config.online) || m_actions.pressed("photo.toggle") || m_actions.pressed("ui.back")) {
        if (m_alone) m_stopped += passed;
        close();
        return;
    }
    m_alone = alone;
    if (m_alone) {
        if (m_actions.pressed("photo.step")) m_step = static_cast<f64>(tickDt());
        m_stopped += passed - m_step;
    }

    const f32 seconds = static_cast<f32>(dt), lens = kTurn * m_camera.fov / 60.0f;
    const Vec2 look = m_actions.axis2("photo.look"), turn = m_actions.axis2("photo.turn"), move = m_actions.axis2("photo.move");
    const f32 speed = kSpeed * (m_actions.down("photo.fast") ? kFast : 1.0f) * seconds;
    if (m_taken) {
        m_camera.fov = std::clamp(m_camera.fov - 3.0f * m_actions.axis("photo.zoom"), kMinFov, kMaxFov);
        m_camera.roll = std::clamp(m_camera.roll + 45.0f * kDegrees * seconds * m_actions.axis("photo.roll"), -90.0f * kDegrees, 90.0f * kDegrees);
        m_vm.atLimit = m_camera.fly({(look.x + turn.x) * lens, (look.y + turn.y) * lens}, {move.x * speed, m_actions.axis("photo.height") * speed, move.y * speed},
                                    m_config.distance);
    }
    if (m_actions.pressed("photo.blur")) m_blur = !m_blur;
    m_focus = std::clamp(m_focus * std::exp2(1.5f * seconds * m_actions.axis("photo.focus")), 0.3f, 200.0f);
    m_exposure = std::clamp(m_exposure + 1.5f * seconds * m_actions.axis("photo.exposure"), -3.0f, 3.0f);
    if (m_actions.pressed("photo.hide")) m_hidden = !m_hidden;
    if (m_actions.pressed("photo.shoot")) shoot();

    const render::PhotoState state = m_renderer ? m_renderer->photoState() : render::PhotoState::None;
    m_vm.saving = state == render::PhotoState::Saving;
    if (!m_vm.saving) m_shown = std::max(m_shown - dt, 0.0);
    m_vm.saved = m_shown > 0.0 && state == render::PhotoState::Saved;
    m_vm.failed = m_shown > 0.0 && state == render::PhotoState::Failed;
    m_vm.fov = m_camera.fov;
    m_vm.roll = m_camera.roll / kDegrees;
    m_vm.blur = m_blur;
    m_vm.focus = m_focus;
    m_vm.exposure = m_exposure;
    m_vm.frozen = m_alone;
}

void PhotoMode::apply(render::FrameParams& frame) {
    if (!m_active) return;
    if (!m_taken && !m_flat) (m_camera.take(frame) ? m_taken : m_flat) = true;
    if (m_taken) {
        if (frame.viewport.height > 0.0f) m_camera.aspect = frame.viewport.width / frame.viewport.height; // the window may change its size
        m_camera.apply(frame);
    }
    frame.post.exposure += m_exposure;
    if (!m_renderer) return;
    m_renderer->setDepthOfField(m_blur, m_focus, m_config.blurRadius);
    const bool whole = frame.viewport.width < 1.0f;
    m_vm.width = static_cast<u32>(whole ? static_cast<f32>(m_renderer->width()) : frame.viewport.width) * m_config.scale;
    m_vm.height = static_cast<u32>(whole ? static_cast<f32>(m_renderer->height()) : frame.viewport.height) * m_config.scale;
}

} // namespace mealkit::game
