#include "mealkit/game/StageCues.h"

#include "mealkit/scene/Scene.h"

#include <cmath>

namespace mealkit::game {
namespace {

constexpr f32 kSoundFade = 0.15f; // const-ok: seconds, so that a sound cut off doesn't click

// Where an actor or object is now. false: nothing has that name
bool placeOf(const asset::StageFrame& now, const scene::Scene* scene, const std::string& name, asset::StageKey& out) {
    if (const asset::StageObject* o = now.stage->find(name); o && o->place(now.seconds, out)) return true;
    if (!scene) return false;
    for (const scene::Entity& e : scene->entities)
        if (e.name == name) {
            const scene::Transform world = scene::worldTransform(*scene, e);
            out.position = world.position, out.rotation = world.rotation;
            return true;
        }
    return false;
}

} // namespace

void StageCues::end(Held& h, feedback::Player& feedback, audio::Engine* audio) {
    if (h.effect) feedback.stopEffect(h.effect);
#if MEALKIT_HAS_AUDIO
    if (audio && h.cue->kind == asset::StageCue::Kind::Sound) audio->stop(h.sound, kSoundFade);
#else
    (void)audio;
#endif
}

void StageCues::stop(feedback::Player& feedback, audio::Engine* audio) {
    for (Held& h : m_held) // what plays to its own end goes on
        if (h.cue->seconds > 0.0f) end(h, feedback, audio);
    m_held.clear();
    m_subtitles.clear();
    m_stage = nullptr;
}

void StageCues::update(const asset::StageFrame* now, const scene::Scene* scene, feedback::Player& feedback, audio::Engine* audio) {
    if (!now || !now->stage || (m_stage && now->serial != m_serial)) stop(feedback, audio);
    if (!now || !now->stage) return;
    if (!m_stage) m_stage = now->stage, m_serial = now->serial, m_until = 0.0f;
    m_subtitles.clear();
    const f32 seconds = now->seconds;
    for (size_t i = 0; i < m_held.size();) {
        Held& h = m_held[i];
        bool over = h.cue->seconds > 0.0f && seconds >= h.cue->at + h.cue->seconds;
        if (over) end(h, feedback, audio);
#if MEALKIT_HAS_AUDIO
        else if (!h.effect) over = !audio || !audio->playing(h.sound);
#endif
        asset::StageKey at;
        if (over) {
            m_held.erase(m_held.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        if (!h.cue->object.empty() && placeOf(*now, scene, h.cue->object, at)) {
            if (h.effect) feedback.moveEffect(h.effect, at.position, at.rotation);
#if MEALKIT_HAS_AUDIO
            else if (audio) audio->setPosition(h.sound, at.position);
#endif
        }
        ++i;
    }
    for (const asset::StageCue& c : m_stage->cues) {
        if (c.at > seconds) break;
        if (c.kind == asset::StageCue::Kind::Subtitle) {
            if (seconds < c.at + c.seconds) m_subtitles.emplace_back(c.object, c.name);
            continue;
        }
        if (c.at < m_until) continue;
        asset::StageKey at;
        const bool placed = !c.object.empty() && placeOf(*now, scene, c.object, at);
        Held h;
        h.cue = &c;
        if (c.kind == asset::StageCue::Kind::Effect) {
            if (c.seconds <= 0.0f) feedback.playEffect(c.name, at.position);
            else if ((h.effect = feedback.startEffect(c.name, at.position, at.rotation))) m_held.push_back(h);
            continue;
        }
#if MEALKIT_HAS_AUDIO
        if (!audio) continue;
        if (c.kind == asset::StageCue::Kind::Voice) {
            if (placed) audio->say(c.name, at.position);
            else audio->say2D(c.name);
        } else {
            h.sound = placed ? audio->play(c.name, at.position) : audio->play2D(c.name);
            m_held.push_back(h);
        }
#else
        (void)placed;
#endif
    }
    m_until = std::nextafter(seconds, seconds + 1.0f); // a cue at exactly this moment has begun
}

} // namespace mealkit::game
