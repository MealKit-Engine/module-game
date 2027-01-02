#pragma once

#include "mealkit/asset/Stage.h"
#include "mealkit/core/Math.h"
#include "mealkit/feedback/Feedback.h"
#if MEALKIT_HAS_AUDIO
#include "mealkit/audio/Audio.h"
#endif

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace mealkit::scene {
struct Scene;
}

// Plays what a cutscene has on its timeline besides pictures: sounds, voice lines, effects and subtitles (asset/Stage.h). game::Frontend runs one for
// the match, the editor one for its preview; a game does nothing for it. View only.
namespace mealkit::game {

class StageCues {
public:
    // Every frame, with the cutscene of the first view (render::stageOf(frame), nullptr without one: what it held stops).
    // scene: where objects stand that the cutscene doesn't move, may be null. audio: null without the audio module
    void update(const asset::StageFrame* stage, const scene::Scene* scene, feedback::Player& feedback, audio::Engine* audio);
    void stop(feedback::Player& feedback, audio::Engine* audio);

    // Who speaks ("" for nobody) and what (a key of the strings, or the text), in the order they began
    const std::vector<std::pair<std::string, std::string>>& subtitles() const { return m_subtitles; }

private:
    struct Held { // an effect with an end, or a sound: both move with their object
        const asset::StageCue* cue = nullptr;
        feedback::EffectHandle effect;
#if MEALKIT_HAS_AUDIO
        audio::Handle sound;
#endif
    };
    void end(Held& held, feedback::Player& feedback, audio::Engine* audio);

    std::shared_ptr<const asset::Stage> m_stage; // keeps the cues alive that m_held points at
    u32 m_serial = 0;
    f32 m_until = 0.0f; // cues before this have begun
    std::vector<Held> m_held;
    std::vector<std::pair<std::string, std::string>> m_subtitles;
};

} // namespace mealkit::game
