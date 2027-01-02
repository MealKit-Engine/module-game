#pragma once

// What particle effects see of a running match: the surfaces they bounce off (`collide world`), the models they start on and are drawn as, and the
// camera and graphics preset that thin them out. The game loop and the editor's play mode call these. View side: the simulation is only read
#include "mealkit/asset/Attached.h"
#include "mealkit/asset/ModelCache.h"
#include "mealkit/feedback/Feedback.h"
#include "mealkit/physics/PhysicsWorld.h"
#include "mealkit/render/ModelDraw.h"
#include "mealkit/render/Renderer.h"
#include "mealkit/scene/Scene.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#if MEALKIT_LIVE
#include "mealkit/live/Server.h"
#endif

namespace mealkit::game {

// models has to outlive the player
inline void setEffectAssets(feedback::Player& feedback, asset::ModelCache& models) {
    feedback.setEffectMeshes([&models](const std::string& file, std::vector<Vec3>& corners) {
        const asset::Model* model = models.get(file);
        if (!model || !model->valid) return false;
        corners = model->collisionTriangles;
        return !corners.empty();
    });
    feedback.setEffectModels([&models](render::DrawList& out, const std::string& file, Vec3 position, Quat rotation, f32 size, Color color) {
        const asset::Model* model = models.get(file);
        if (!model || !model->valid) return;
        render::addModel(out, *model, model->lods[0], {position, color.value, rotation, {size, size, size}});
    });
}

// The particle effects that models have at their attach points (`effect` lines in <model>.import, asset/Attached.h). Drawing a model holds them, this plays
// them: provide it as a service (ServiceScope<asset::EffectSink>) and call update() once a frame, before the frame is built
class AttachedEffects final : public asset::EffectSink {
public:
    // picture: of a trail, relative to assets, as the renderer's texture index. Both have to outlive this
    AttachedEffects(feedback::Player& feedback, std::function<u32(const std::string&)> picture) : m_feedback(feedback), m_picture(std::move(picture)) {}
    void hold(u64 id, const std::string& effect, Vec3 position, Quat rotation) override {
        Held& h = m_held[id];
        if (h.name != effect) { // new, or the model's settings changed
            m_feedback.stopEffect(h.effect);
            h.name = effect;
            h.effect = m_feedback.startEffect(effect, position, rotation);
        } else if (length(position - h.position) > 5.0f) { // const-ok: m in one frame, a respawn: no particles on the way
            m_feedback.placeEffect(h.effect, position, rotation);
        } else {
            m_feedback.moveEffect(h.effect, position, rotation);
        }
        h.position = position;
        h.seen = true;
    }
    u32 picture(const std::string& file) override { return m_picture ? m_picture(file) : ~0u; }
    void update() { // what no model held since the last call fades out
        for (auto it = m_held.begin(); it != m_held.end();) {
            if (std::exchange(it->second.seen, false)) {
                ++it;
                continue;
            }
            m_feedback.stopEffect(it->second.effect);
            it = m_held.erase(it);
        }
    }
    u32 count() const { return static_cast<u32>(m_held.size()); }
    // Forgets everything, particles too: what is held next starts anew. For after the player was cleared (the editor's play starting and stopping),
    // which ends every effect without telling who held it
    void reset() {
        for (const auto& [id, h] : m_held) m_feedback.removeEffect(h.effect);
        m_held.clear();
    }

private:
    struct Held {
        std::string name;
        feedback::EffectHandle effect;
        Vec3 position;
        bool seen = false;
    };
    feedback::Player& m_feedback;
    std::function<u32(const std::string&)> m_picture;
    std::unordered_map<u64, Held> m_held;
};

// The particle effects placed in a level (objects of kind scene::kTypeEffect, field `effect`): held like a model's, so call it every frame before
// update(). One that doesn't loop plays once. hidden: objects left out (the editor's eye icon), may be empty
inline void holdSceneEffects(AttachedEffects& effects, const scene::Scene& scene, const std::function<bool(const scene::Entity&)>& hidden = {}) {
    constexpr u64 kPlaced = u64{1} << 63; // apart from the ids of models' effects
    for (const scene::Entity& e : scene.entities) {
        if (e.type != scene::kTypeEffect || (hidden && hidden(e))) continue;
        for (const auto& [key, value] : e.fields) {
            if (key != "effect" || value.empty()) continue;
            const scene::Transform world = scene::worldTransform(scene, e);
            effects.hold(kPlaced | e.id, value, world.position, world.rotation);
        }
    }
}

// Every frame, so it never points at a finished match. world: null outside a match
inline void setEffectWorld(feedback::Player& feedback, const physics::PhysicsWorld* world) {
    if (!world) {
        feedback.setEffectWorld(nullptr);
        return;
    }
    feedback.setEffectWorld([world](Vec3 from, Vec3 to, Vec3& position, Vec3& normal) {
        physics::RayHit hit;
        const Vec3 way = to - from;
        if (lengthSq(way) < 1e-10f || !world->castRay(from, way, hit)) return false; // const-ok: no way, no hit
        position = from + way * hit.fraction;
        normal = hit.normal;
        return true;
    });
}

// The particles of the frame: only plays the camera sees; what is born next is thinned by its distance and the player's graphics preset
// (split screen: by the distance to the first view)
inline void addEffects(feedback::Player& feedback, const render::Renderer& renderer, const render::FrameParams& frame, render::DrawList& out, u32 view = 0) {
    constexpr f32 kShare[] = {0.4f, 0.7f, 1.0f}; // const-ok: Low, Medium, High
    if (view == 0) feedback.setEffectView(frame.cameraPos, kShare[std::min<u32>(renderer.qualityLevel(), 2)]);
    const render::Frustum frustum = render::Frustum::fromViewProj(frame.viewProj);
    feedback.addParticles(out, [&](Vec3 center, f32 radius) { return frustum.sphereVisible(center, radius); });
}

#if MEALKIT_LIVE
// A point the camera looks at, far enough to see an effect there
inline Vec3 aheadOf(const render::FrameParams& frame) {
    const auto& m = frame.viewProj.m; // clip = v * viewProj: w grows ahead of the camera; without perspective only the reversed depth does
    Vec3 way{m[0][3], m[1][3], m[2][3]};
    if (lengthSq(way) < 1e-6f) way = Vec3{-m[0][2], -m[1][2], -m[2][2]}; // const-ok: no perspective
    return lengthSq(way) > 0.0f ? frame.cameraPos + normalize(way) * 8.0f : frame.cameraPos; // const-ok: m
}

// MkFx shows an effect that isn't saved yet (docs/CONTRACTS.md): POST /<token>/effects/preview?name=<effect>, the text of the .fx file as the body (empty:
// back to the file). It lasts feedback::Player::kEffectPreviewSeconds; and POST /<token>/effects/play?name=<effect> plays it in front of the camera
inline void addEffectService(live::Server& server, feedback::Player& feedback, std::function<Vec3()> place) {
    live::Service s;
    s.name = "effects";
    s.handle = [&feedback, place = std::move(place)](const live::Request& req) {
        live::Response r;
        const auto fail = [&r](int status, const std::string& error) {
            r.status = status;
            r.body = "{\"ok\":false,\"error\":" + live::jsonString(error) + "}";
            return r;
        };
        std::string name;
        if (req.query.rfind("name=", 0) == 0) name = req.query.substr(5); // letters, digits, _, - and /: nothing to decode
        std::string error;
        r.body = "{\"ok\":true}";
        if (req.method == "POST" && req.path == "preview") return feedback.previewEffect(name, req.body, error) ? r : fail(400, error);
        if (req.method == "POST" && req.path == "play" && !name.empty()) {
            feedback.playEffect(name, place());
            return r;
        }
        return fail(404, "unknown request");
    };
    server.addService(std::move(s));
    server.addPreview({".fx", [&feedback](const std::string& path, const std::string* text, std::string& error) { // the same for every tool: assets/preview
        const std::string folder = "effects/";
        if (path.rfind(folder, 0) != 0) return error = "effects are in assets/effects", 400;
        return feedback.previewEffect(path.substr(folder.size(), path.size() - folder.size() - 3), text ? *text : std::string(), error) ? 200 : 400;
    }});
}
#endif

} // namespace mealkit::game
