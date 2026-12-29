#include "mealkit/game/Frontend.h"

#if MEALKIT_HAS_AUDIO
#include "mealkit/audio/Audio.h"
#endif
#include "mealkit/asset/ModelCache.h"
#include "mealkit/game/Cook.h"
#include "mealkit/feedback/Feedback.h"
#include "mealkit/platform/Paths.h"
#include "mealkit/platform/Window.h"
#include "mealkit/scene/Scene.h"

namespace mealkit::game {
namespace {

// "Guard: Who goes there?" when the event has a speaker (audio 0.1.10 on) and the strings a name for them: speaker.<name>
template <class Subtitle>
std::string subtitleText(const loc::Strings& strings, const Subtitle& subtitle) {
    if constexpr (requires { subtitle.speaker; })
        if (const std::string name = "speaker." + subtitle.speaker; !subtitle.speaker.empty() && strings.has(name))
            return strings.get(name) + ": " + strings.get(subtitle.key);
    return strings.get(subtitle.key);
}

// The cook step's encoders for audio/encode (audio 0.1.13 on), so MkAudio can play a clip as it is shipped. Development builds only
template <class Audio>
void giveEncoder() {
#if MEALKIT_ASSET_IMPORT
    if constexpr (requires { Audio::setClipEncoder(nullptr); })
        Audio::setClipEncoder([](const std::string& wav, const std::string& codec, std::string& out, std::string& error) {
            SoundCodec parsed;
            if (parseSoundCodec(codec, parsed)) return encodeSound(wav, parsed, out, error);
            error = "codec is none, vorbis 1-10, opus 16-256 or adpcm";
            return false;
        });
#endif
}

} // namespace


#if MEALKIT_HAS_AUDIO
void setSceneSounds(audio::Engine& audio, const scene::Scene& scene, asset::ModelCache& models) {
    audio.setReverbZones(scene);
    audio::SurfaceShapes shapes;
    shapes.modelBounds = [&models](const std::string& path, Vec3& min, Vec3& max) {
        const asset::Model* model = models.get(path);
        if (!model) return false;
        min = model->boundsMin;
        max = model->boundsMax;
        return true;
    };
    shapes.terrainHeight = [&models](const scene::Entity& terrain, f32 x, f32 z, f32& y) {
        const asset::Terrain* t = models.terrain(scene::terrainFile(terrain));
        return t && asset::terrainHeightAt(t->map, terrain.position, terrain.scale, x, z, &y);
    };
    audio.setSurfaces(scene, shapes);
}
#else
void setSceneSounds(audio::Engine&, const scene::Scene&, asset::ModelCache&) {}
#endif

void Frontend::init(const FrontendConfig& config) {
    m_config = config;
#if MEALKIT_HAS_AUDIO
    giveEncoder<audio::Engine>();
#endif
    m_actions.setUserFile(config.bindingsUserFile);
    m_actions.load();
    m_strings.load(config.language.empty() ? config.projectLanguage : config.language, config.projectLanguage);
    m_ui.closeAll();
    m_ui.init(config.renderer, &m_strings);

    settings::Service::Targets t;
    t.window = config.displayWindow;
    t.renderer = config.displayWindow ? config.renderer : nullptr;
    t.limiter = config.displayWindow ? config.limiter : nullptr;
    t.audio = config.audio;
    t.feedback = config.feedback;
    t.strings = &m_strings;
    t.ui = &m_ui;
    t.actions = &m_actions;
    t.projectLanguage = config.language.empty() ? config.projectLanguage : config.language;
    t.lockQuality = config.lockQuality;
    m_settings.init(t, config.settingsFile);

    if (config.viewTuningType) m_viewTuning.open(*config.viewTuningType, config.viewTuningPath);
    else m_viewTuning.close();
    PhotoModeConfig photo = config.photo;
    photo.userFile = config.bindingsUserFile;
    m_photo.init(photo, m_ui, config.renderer);
    m_subtitleScreen = ui::kNoScreen; // closed by closeAll
    m_hasSubtitleScreen = !findAsset(std::string("assets/") + kSubtitleScreen).empty();
}

GameContext Frontend::context(Window& window, render::Renderer& renderer, asset::ModelCache& models, MatchService& match) {
    return GameContext{window, renderer, models, match.session(), match,
#if MEALKIT_HAS_AUDIO
                       *m_config.audio,
#endif
                       *m_config.feedback, m_actions, m_strings, m_ui, m_settings};
}

void Frontend::update(f64 now, f64 dt, const Input& input, bool padAllowed, GameContext& ctx) {
    m_strings.update(dt);
    if (m_config.viewTuningType) {
        m_viewTuning.poll(now);
        ctx.viewTuningData = m_viewTuning.view();
    }
    m_pads.update(dt);
    // Photo mode: the game and its screens see an idle player
    const bool photo = m_photo.holdsInput(), keys = ctx.keyboardAllowed, mouse = ctx.mouseAllowed;
    if (photo) ctx.keyboardAllowed = ctx.mouseAllowed = false;
    // The UI takes mouse/focus first (clicks on the UI aren't received by the game). Keyboard/gamepad navigation uses last frame's ui.* actions.
    // A captured cursor is hidden and held at the window center: it points at nothing, so the UI gets no mouse (a HUD panel in the middle
    // of the screen would otherwise take the mouse and the camera would only turn when a big move carried the pointer off it)
    const bool uiMouse = ctx.mouseAllowed && !ctx.window.cursorCaptured();
    m_ui.update({&input, &m_actions, uiMouse, ctx.keyboardAllowed}, ctx.viewport, dt);
    if (uiMouse && m_ui.wantsMouse()) ctx.mouseAllowed = false;
    if (m_ui.wantsKeyboard()) ctx.keyboardAllowed = false;
    // Typing in a text field: a window with no keyboard (Android) asks for the text itself (Window::setTextInput)
    if (m_ui.wantsKeyboard() && !ctx.window.textInputActive()) {
        std::string text;
        u32 maxChars = 0;
        if (m_ui.editingText(text, maxChars)) ctx.window.setTextInput(true, text, maxChars);
    } else if (!m_ui.wantsKeyboard() && ctx.window.textInputActive()) {
        ctx.window.setTextInput(false, {}, 0);
    }
    m_settings.update(&input, dt, &m_pads.first()); // settings screen actions (before game update)
    // Subtitles (accessibility): the standard subtitle screen while a sound with subtitles is playing
#if MEALKIT_HAS_AUDIO
    const std::vector<audio::Subtitle>& subtitles = m_config.audio->subtitles();
#else
    struct NoSubtitle { std::string key, speaker; };
    const std::vector<NoSubtitle> subtitles; // no sound, so nothing to subtitle
#endif
    const bool showSubtitles = m_hasSubtitleScreen && m_settings.values().gameplay.subtitles && !subtitles.empty();
    if (showSubtitles && !m_ui.isOpen(m_subtitleScreen)) {
        m_subtitleScreen = m_ui.open(kSubtitleScreen, kSubtitleLayer);
        m_ui.bind(m_subtitleScreen, m_subtitleVm);
    } else if (!showSubtitles && m_ui.isOpen(m_subtitleScreen)) {
        m_ui.close(m_subtitleScreen);
        m_subtitleScreen = ui::kNoScreen;
    }
    m_subtitleVm.linesCount = 0;
    const size_t first = subtitles.size() > m_subtitleVm.lines.size() ? subtitles.size() - m_subtitleVm.lines.size() : 0;
    for (size_t i = first; i < subtitles.size(); ++i) m_subtitleVm.lines[m_subtitleVm.linesCount++].text = subtitleText(m_strings, subtitles[i]);
    const PadState pad = padAllowed ? m_pads.first() : PadState{};
    m_actions.update(input, photo ? PadState{} : pad, ctx.keyboardAllowed, ctx.mouseAllowed, dt);
    if (m_photo.enabled()) {
        const settings::ControlSettings& c = m_settings.values().controls;
        const bool toggled = !photo && !m_ui.editingText() && !m_settings.isOpen() && m_actions.pressed("photo.toggle");
        m_photo.update(now, dt, {input, pad, keys, mouse, c.mouseSensitivity, c.padSensitivity, c.invertY, c.padInvertY}, toggled,
                       ctx.session.state() == session::SessionState::Running, ctx.session.isOffline() || ctx.session.isReplay());
        if (m_photo.holdsInput()) ctx.keyboardAllowed = ctx.mouseAllowed = false;
        if (photo && !m_photo.active()) ctx.window.setCursorCaptured(false); // the game takes it again if it wants to
    }
}

void Frontend::afterGameUpdate(Window& window) {
    if (m_photo.active() && window.focused()) window.setCursorCaptured(true);
}

void Frontend::afterBuildFrame(render::FrameParams& frame) {
    m_ui.setCamera(frame.viewProj); // world-space UI: places what buildFrame added via drawAt on screen with this camera
#if MEALKIT_HAS_AUDIO
    m_config.audio->setListener(frame.cameraPos, frame.cameraForward);
#endif
    m_config.feedback->screenTint(frame.tintColor, frame.tintAmount);
    m_config.feedback->postKick(frame.post.bloomIntensity, frame.post.exposure);
    // Event lights after the game's own: the renderer reads this memory during the frame
    m_frameLights.assign(frame.lights, frame.lights + frame.lightCount);
    m_config.feedback->addLights(m_frameLights);
    frame.lights = m_frameLights.data();
    frame.lightCount = static_cast<u32>(m_frameLights.size());
}

void Frontend::renderUi(render::Renderer& renderer) {
    if (!m_photo.hidesUi()) m_ui.render(renderer);
}

} // namespace mealkit::game
