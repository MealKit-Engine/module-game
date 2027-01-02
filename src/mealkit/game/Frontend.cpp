// Vendored copy of module-game v0.2.108; change it in that repo (tools\module.ps1 update), not here.
#include "mealkit/game/Frontend.h"

#include "mealkit/render/ModelDraw.h"

#if MEALKIT_HAS_AUDIO
#include "mealkit/audio/Audio.h"
#endif
#include "mealkit/asset/ModelCache.h"
#include "mealkit/game/Cook.h"
#include "mealkit/feedback/Feedback.h"
#include "mealkit/platform/Paths.h"
#include "mealkit/platform/System.h"
#include "mealkit/platform/Window.h"
#include "mealkit/game/Views.h"
#include "mealkit/scene/Scene.h"
#include "mealkit/session/Session.h"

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

// A cutscene's: who speaks goes by "speaker.<name>" or as it is, the line is a key or the text itself
std::string stagedText(const loc::Strings& strings, const std::pair<std::string, std::string>& line) {
    const std::string text = strings.has(line.second) ? strings.get(line.second) : line.second;
    if (line.first.empty()) return text;
    const std::string name = "speaker." + line.first;
    return (strings.has(name) ? strings.get(name) : line.first) + ": " + text;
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

std::string startLanguage(const std::vector<std::string>& wanted, const std::vector<std::string>& available, const std::string& fallback) {
    const auto normal = [](std::string code) { // "ko_KR", "ko-KR" -> "ko-kr"
        for (char& c : code) c = c == '_' ? '-' : static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        return code;
    };
    for (const std::string& w : wanted) {
        const std::string full = normal(w);
        // "zh-hant-tw", then "zh-hant", then "zh"
        for (std::string code = full; !code.empty(); code.resize(code.find('-') == std::string::npos ? 0 : code.rfind('-')))
            for (const std::string& a : available)
                if (normal(a) == code) return a;
        // "pt" or "pt-PT" is served by a game that has only "pt-BR"
        const std::string language = full.substr(0, full.find('-'));
        for (const std::string& a : available)
            if (!language.empty() && normal(a).rfind(language + "-", 0) == 0) return a;
    }
    return fallback;
}

void Frontend::init(const FrontendConfig& config) {
    m_config = config;
#if MEALKIT_HAS_AUDIO
    giveEncoder<audio::Engine>();
#endif
    m_actions.setUserFile(config.bindingsUserFile);
    m_actions.load();
    m_guestsLoaded = false;
    // The player's own choice in the settings screen comes over it (settings::Service)
    const std::string start = config.language.empty() ? startLanguage(systemLanguages(), m_strings.languages(), config.projectLanguage) : config.language;
    m_strings.load(start, config.projectLanguage);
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
    t.projectLanguage = config.projectLanguage;
    t.startLanguage = start;
    t.lockQuality = config.lockQuality;
    m_settings.init(t, config.settingsFile);
    m_moderation.init(config.userFolder);
    m_moderation.setFilter(m_settings.values().gameplay.chatFilter);

    if (config.viewTuningType) m_viewTuning.open(*config.viewTuningType, config.viewTuningPath);
    else m_viewTuning.close();
    PhotoModeConfig photo = config.photo;
    photo.userFile = config.bindingsUserFile;
    m_photo.init(photo, m_ui, config.renderer);
    m_subtitleScreen = ui::kNoScreen; // closed by closeAll
    m_hasSubtitleScreen = !findAsset(std::string("assets/") + kSubtitleScreen).empty();
}

GameContext Frontend::context(Window& window, render::Renderer& renderer, asset::ModelCache& models, MatchService& match) {
    GameContext ctx{window, renderer, models, match.session(), match,
#if MEALKIT_HAS_AUDIO
                       *m_config.audio,
#endif
                       *m_config.feedback, m_actions, m_strings, m_ui, m_settings, m_moderation};
    for (u32 p = 1; p < kMaxLocalPlayers; ++p) ctx.guestActions[p] = &m_guests[p - 1];
    return ctx;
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
    // The other players on this PC: a gamepad each, for the game and for screens
    const u32 players = std::clamp(ctx.session.localPlayerCount(), 1u, kMaxLocalPlayers);
    if (players > 1 && !m_guestsLoaded) {
        m_guestsLoaded = true;
        for (input::Actions& a : m_guests) a.setUserFile(m_config.bindingsUserFile), a.load();
    }
#if MEALKIT_HAS_AUDIO
    m_config.audio->setMaxListeners(players); // here, so that it is in the lobby that the device opens again and not under the match's first sounds
#endif
    ui::FrameInput who[kMaxLocalPlayers];
    who[0] = {&input, &m_actions, uiMouse, ctx.keyboardAllowed};
    for (u32 p = 1; p < players; ++p) who[p] = {nullptr, &m_guests[p - 1], false, ctx.keyboardAllowed};
    const bool wasTyping = m_ui.editingText(), menuKeys = ctx.keyboardAllowed;
    const SafeArea& safe = input.safeArea(); // a phone's notch and home bar
    m_ui.setSafeArea(safe.top, safe.right, safe.bottom, safe.left);
    m_ui.update(who, players, ctx.viewport, dt);
#if MEALKIT_HAS_AUDIO
    for (const ui::SoundCue& s : m_ui.sounds()) m_config.audio->play2D(s.event);
#endif
    if (uiMouse && m_ui.wantsMouse()) ctx.mouseAllowed = false;
    if (players > 1 ? m_ui.wantsKeyboard(0) : m_ui.wantsKeyboard()) ctx.keyboardAllowed = false;
    // Typing in a text field: a window with no keyboard (Android) asks for the text itself (Window::setTextInput)
    if (m_ui.wantsKeyboard() && !ctx.window.textInputActive()) {
        std::string text;
        u32 maxChars = 0;
        if (m_ui.editingText(text, maxChars)) ctx.window.setTextInput(true, text, maxChars);
    } else if (!m_ui.wantsKeyboard() && ctx.window.textInputActive()) {
        ctx.window.setTextInput(false, {}, 0);
    }
    if (players > 1) {
        bool connected[Gamepads::kSlots];
        for (u32 s = 0; s < Gamepads::kSlots; ++s) connected[s] = m_pads.state(s).connected;
        assignPads(connected, players, m_padOf);
    } else {
        for (i32& slot : m_padOf) slot = -1;
        for (u32 s = 0; s < Gamepads::kSlots && m_padOf[0] < 0; ++s)
            if (m_pads.state(s).connected) m_padOf[0] = static_cast<i32>(s);
    }
    const PadState none;
    const auto padOf = [&](u32 p) -> const PadState& { return m_padOf[p] >= 0 ? m_pads.state(static_cast<u32>(m_padOf[p])) : none; };
    m_settings.update(&input, dt, &m_pads.first()); // settings screen actions (before game update)
    m_moderation.setFilter(m_settings.values().gameplay.chatFilter);
    // Subtitles (accessibility): the standard subtitle screen while a sound with subtitles is playing
#if MEALKIT_HAS_AUDIO
    const std::vector<audio::Subtitle>& subtitles = m_config.audio->subtitles();
#else
    struct NoSubtitle { std::string key, speaker; };
    const std::vector<NoSubtitle> subtitles; // no sound, so nothing to subtitle
#endif
    const bool showSubtitles = m_hasSubtitleScreen && m_settings.values().gameplay.subtitles && (!subtitles.empty() || !m_stageCues.subtitles().empty());
    if (showSubtitles && !m_ui.isOpen(m_subtitleScreen)) {
        m_subtitleScreen = m_ui.open(kSubtitleScreen, kSubtitleLayer);
        m_ui.bind(m_subtitleScreen, m_subtitleVm);
    } else if (!showSubtitles && m_ui.isOpen(m_subtitleScreen)) {
        m_ui.close(m_subtitleScreen);
        m_subtitleScreen = ui::kNoScreen;
    }
    m_subtitleVm.raised = false;
    if (showSubtitles) // a sound's caption would cover the line somebody says (the dialogue module's screen, by its file name)
        for (const ui::ScreenId s : m_ui.screens()) m_subtitleVm.raised |= m_ui.info(s).path.ends_with("/dialogue_box.ui");
    m_subtitleVm.linesCount = 0;
    const auto& staged = m_stageCues.subtitles(); // the running cutscene's, below those of sounds
    const size_t all = subtitles.size() + staged.size(), most = m_subtitleVm.lines.size();
    for (size_t i = all > most ? all - most : 0; i < all; ++i)
        m_subtitleVm.lines[m_subtitleVm.linesCount++].text =
            i < subtitles.size() ? subtitleText(m_strings, subtitles[i]) : stagedText(m_strings, staged[i - subtitles.size()]);
    // A phone: the fingers on the game's on-screen controls are a gamepad, until a real one is used
    m_touch.update(m_ui, input, padOf(0), input.touch() && uiMouse && players == 1 && !m_settings.isOpen() &&
                                              ctx.session.state() == session::SessionState::Running && !ctx.session.isReplay());
    if (m_touch.active()) {
        ctx.mouseAllowed = false;
        m_actions.addLook(m_touch.look());
    }
    // Whose pad feels which player's events (afterGameUpdate rumbles them). Not in a replay or photo mode, or without the window
    m_rumblePlayers = 0;
    if (padAllowed && !photo && ctx.session.state() == session::SessionState::Running && !ctx.session.isReplay()) {
        m_rumblePlayers = players;
        for (u32 p = 0; p < players; ++p) m_rumblePlayer[p] = ctx.session.localPlayerAt(p);
    }
    const PadState pad = !padAllowed ? none : m_touch.active() ? m_touch.pad() : padOf(0);
    // With the focus on a screen the game gets no keys, but the ui.* actions that move the focus do, except while typing
    m_actions.update(input, photo ? none : pad, ctx.keyboardAllowed, ctx.mouseAllowed, dt, menuKeys && !wasTyping && !m_ui.editingText(), m_ui.takesConfirm());
    for (u32 p = 1; p < players; ++p) {
        const settings::ControlSettings& c = m_settings.values().controls; // one set of look settings and keys for this PC
        input::Actions& a = m_guests[p - 1];
        a.setLookSettings(c.mouseSensitivity, c.padSensitivity, c.invertY, c.padInvertY);
        a.setToggleHolds(c.toggleHolds);
        a.update(input, photo || !padAllowed ? none : padOf(p), false, false, dt, false, m_ui.takesConfirm(p));
    }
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
    rumblePads(*m_config.feedback);
}

// Every pad, every frame: what the feedback table asks for the player who holds it, else still (also one that was just handed over)
template <class Feedback>
void Frontend::rumblePads(const Feedback& feedback) {
    if constexpr (requires { feedback.rumble(u8{0}); }) { // feedback 0.9.2
        for (u32 s = 0; s < Gamepads::kSlots; ++s) {
            f32 low = 0.0f, high = 0.0f;
            for (u32 p = 0; p < m_rumblePlayers; ++p) {
                if (m_padOf[p] != static_cast<i32>(s)) continue;
                const auto r = feedback.rumble(m_rumblePlayer[p]);
                low = r.low, high = r.high;
            }
            m_pads.rumble(s, low, high);
        }
    }
}

void Frontend::playStage(const render::FrameParams& frame, const scene::Scene* scene) {
#if MEALKIT_HAS_AUDIO
    audio::Engine* audio = m_config.audio;
#else
    audio::Engine* audio = nullptr;
#endif
    m_stageCues.update(render::stageOf(frame), scene, *m_config.feedback, audio);
}

void Frontend::afterBuildFrame(render::FrameParams& frame, u32 view, u32 count) {
    if (count > 1) m_ui.setCamera(view, frame.viewProj, frame.viewport);
    else m_ui.setCamera(frame.viewProj); // world-space UI: places what buildFrame added via drawAt on screen with this camera
#if MEALKIT_HAS_AUDIO
    if (view == 0) m_ears.clear();
    m_ears.emplace_back(frame.cameraPos, frame.cameraForward);
    if (count <= 1) m_config.audio->setListener(frame.cameraPos, frame.cameraForward);
    else if (view + 1 == count) { // a sound is heard by the nearest view
        std::vector<audio::ListenerPose> poses;
        for (const auto& [position, forward] : m_ears) poses.push_back({position, forward});
        m_config.audio->setListeners(poses);
    }
#endif
    m_config.feedback->screenTint(frame.tintColor, frame.tintAmount);
    m_config.feedback->postKick(frame.post.bloomIntensity, frame.post.exposure);
    // Event lights after the game's own: the renderer reads this memory during the frame
    std::vector<render::PointLight>& lights = m_frameLights[view];
    lights.assign(frame.lights, frame.lights + frame.lightCount);
    m_config.feedback->addLights(lights);
    frame.lights = lights.data();
    frame.lightCount = static_cast<u32>(lights.size());
}

void Frontend::renderUi(render::Renderer& renderer) {
    if (!m_photo.hidesUi()) m_ui.render(renderer);
}

} // namespace mealkit::game
