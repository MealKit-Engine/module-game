#pragma once

#include "mealkit/asset/Budget.h"
#include "mealkit/asset/NavMeshSettings.h"
#include "mealkit/core/Reflect.h"
#include "mealkit/session/Session.h"
#include "mealkit/platform/Paths.h"

#include <algorithm>

#include <string>

// Project settings: mealkit.project at the top of the project folder (docs/CODING_MODEL.md "Per-project settings").
// Common engine items are ProjectSettings; items the game adds are the game's MEALKIT_STRUCT (GameClass::ProjectSettingsType),
// stored in the file with a "game." prefix. The format is "path value" lines like .tuning (old "key=value" lines are also read).
//
//   name sandbox
//   engine D:\MealKit
//   engineVersion 0.4.1
//   scene scenes/arena.scene
//   game.defaultPort 27015
//
// Game executables, the general-purpose editor, and tools (new_project, upgrade_project, build.bat) all read this one file.
// Only items that touch the simulation go into the content hash: declare items to exclude with MEALKIT_VIEW_FIELD (or kFieldView).
namespace mealkit::game {

inline constexpr const char* kProjectFileName = "mealkit.project";
inline constexpr const char* kGameSettingsPrefix = "game.";

// Lighting model (style preset, same order as render::LightingModel): the biggest switch of the game's art direction. game::applyRenderStyle passes it to the renderer
MEALKIT_ENUM(LightingModelSetting, u8, Pbr, Toon, Unlit);
MEALKIT_ENUM(ForwardPlusSetting, u8, Off, On, Auto);
MEALKIT_ENUM(UpscalerSetting, u8, Bilinear, Edge, Temporal); // render::Upscaler, same order

// Field descriptions are editor text, so written in English with Korean in engine/res/strings/ko.txt (docs/CODING_MODEL.md "Editor UI strings and languages")
MEALKIT_STRUCT(ProjectSettings) {
    MEALKIT_FIELD_FLAGS(std::string, name, {}, "Game name (exe name)", reflect::kFieldView | reflect::kFieldReadOnly);
    MEALKIT_FIELD_FLAGS(std::string, engine, {}, "Engine folder", reflect::kFieldView | reflect::kFieldReadOnly);
    MEALKIT_FIELD_FLAGS(std::string, engineVersion, {}, "Engine version", reflect::kFieldView | reflect::kFieldReadOnly);
    // Engine modules the shipping exe links (docs/ENGINE_MODULES.md "Module selection and versions"): a preset (standard, solo), additions,
    // removals; per-module versions are engineModuleVersion lines (kept as unknown lines).
    // Read by the build (cmake/MealKit.cmake), so changing them rebuilds the game; the editor always has every module
    MEALKIT_FIELD_FLAGS(std::string, enginePreset, "standard", "Engine preset (standard, solo)", reflect::kFieldView | reflect::kFieldReadOnly);
    MEALKIT_FIELD_FLAGS(std::string, engineModules, {}, "Engine modules added to the preset (separated by spaces)",
                        reflect::kFieldView | reflect::kFieldReadOnly);
    MEALKIT_FIELD_FLAGS(std::string, engineWithout, {}, "Engine modules taken out of the preset (separated by spaces)",
                        reflect::kFieldView | reflect::kFieldReadOnly);
    MEALKIT_VIEW_FIELD(std::string, scene, "scenes/arena.scene", "Start scene (under assets)");
    // Game version: shown in the window title, title screen, and lobby, and part of the simulation version (at build time; no connecting with other versions)
    MEALKIT_VIEW_FIELD(std::string, version, "0.1.0", "Game version (shown to players, compared when joining)");
    // Pack files (game/Cook.h): the cook step starts from the start scene and these scenes, follows references, and packs only what's reached.
    // packFolders are the game's own data outside assets/ (opened by project path, e.g. findAsset("content")): every file goes in as it is.
    // Assets opened only by a path in code go in packInclude (files or folders under assets; the cook warns about code paths it didn't reach)
    MEALKIT_VIEW_FIELD(std::string, scenes, {}, "Other scenes to ship (under assets, separated by spaces)");
    MEALKIT_VIEW_FIELD(std::string, packInclude, {}, "Always put in the pack (files or folders under assets, separated by spaces)");
    MEALKIT_VIEW_FIELD(std::string, packFolders, {}, "Project folders outside assets to pack as they are (separated by spaces)");
    // Sprite images under these are BC7 compressed, a quarter of the memory (render/Sprites.h setCompressedSprites). Not for pictures the UI
    // shows: it unpacks them into its atlas, so they save no memory there and lose a little quality. The cook leaves those a .ui file names
    // as PNGs, but can't see paths made in code
    MEALKIT_VIEW_FIELD(std::string, compressedSprites, {}, "Compressed sprite images: PNG folders or files under assets drawn only as sprites (separated by spaces)");
    // Browser cook (--cook-web): PNGs under these get half the pixels per side; sprites still report the original size (render/Sprites.h)
    MEALKIT_VIEW_FIELD(std::string, webHalfTextures, {}, "Browser build: PNG folders or files under assets packed at half size (separated by spaces)");
    // Browser cook: asset folders whose files go in chunk files downloaded after the game starts (game/Cook.h, platform/Pack.h)
    MEALKIT_VIEW_FIELD(std::string, webChunks, {},
                       "Browser build: asset folders downloaded after the game starts, in this order; folder/* makes one per subfolder, "
                       "subfolders of the same name share one (separated by spaces)");
    // Relay multiplayer (net/Relay.h): the relay server players meet at (the engine's tools/relay.py). A desktop build with an
    // address hosts its rooms there too (browser and desktop players meet), and still joins IP addresses directly
    MEALKIT_VIEW_FIELD(std::string, relayUrl, {}, "Browser build: multiplayer relay server (wss://host:port)");
    MEALKIT_VIEW_FIELD(std::string, relayNativeUrl, {}, "Desktop builds: the same relay server without TLS (ws://host:port)");
    MEALKIT_VIEW_FIELD(std::string, sharedBuildFolder, {}, "Shared folder for built game code (PCs without a compiler get it from here)");
    MEALKIT_VIEW_FIELD(bool, exportVersionFolder, false, "Put the version in the export folder name (export/<name>-<version>)");
    // Shown by the project manager. Choosing an image for the icon in the manager copies it as a PNG into the project folder
    MEALKIT_VIEW_FIELD(std::string, icon, "icon.png", "Game icon (PNG, project folder)");
    // 2D game (side view on the XY plane): the editor's scene view opens orthographic, looking along +z, without rotating
    MEALKIT_VIEW_FIELD(bool, view2d, false, "2D game (the editor shows the XY plane from the front, orthographic)");
    MEALKIT_FIELD_FLAGS(std::string, templateName, {}, "Project template it was made from (arena, empty, empty2d, coop)",
                        reflect::kFieldView | reflect::kFieldReadOnly);
    MEALKIT_FIELD_FLAGS(std::string, created, {}, "Development started (YYYY-MM-DD)",
                        reflect::kFieldView | reflect::kFieldReadOnly);
    MEALKIT_VIEW_FIELD(u32, audioVoices, 32, "Sound voices mixed at once");
    // Surface shader budgets (render/SurfaceParams.h SurfaceStats): the editor warns above them
    MEALKIT_VIEW_FIELD(u32, surfaceInstructionBudget, 300, "Surface shader budget: instructions added by surf() (0: no limit)");
    MEALKIT_VIEW_FIELD(u32, surfaceSampleBudget, 4, "Surface shader budget: texture samples added by surf() (0: no limit)");
    // Cook (game/Cook.h): WAVs are packed as Ogg Vorbis at this quality (1-10); 0 packs them unchanged. Not the browser cook (ADPCM)
    MEALKIT_VIEW_FIELD(u32, shippedSoundQuality, 5, "Shipped sound: Ogg Vorbis quality 1-10 (0: keep WAV)");
    // Cook: another codec per platform than the line above and the browser's ADPCM: "none", "vorbis 1-10", "opus 16-256" (kbit/s; the game links
    // mealkit_audio_opus) or "adpcm". An event's `compress` line goes before them; music never becomes Opus
    MEALKIT_VIEW_FIELD(std::string, soundCodecDesktop, {}, "Sound codec for desktop: none, vorbis 5, opus 64, adpcm (empty: Vorbis at the quality above)");
    MEALKIT_VIEW_FIELD(std::string, soundCodecAndroid, {}, "Sound codec for Android (empty: as on desktop)");
    MEALKIT_VIEW_FIELD(std::string, soundCodecWeb, {}, "Sound codec for browsers (empty: adpcm)");
    // Cook: clips named "voices/..." in sounds.events are packed from the folders assets/voices/<language>/ of these languages
    MEALKIT_VIEW_FIELD(std::string, voiceLanguages, {}, "Voice languages to ship (folders of assets/voices/, separated by spaces; empty: all)");
    // Replays (game/InputRecord.h): keeps input recordings in the user folder replays/ per match (4 players 30 min about 2 MB). 0 keeps none
    MEALKIT_VIEW_FIELD(u32, keepReplays, 20, "Replays kept in the user folder (0: do not record)");
    // Photo mode (game/PhotoMode.h): the photo.* actions of input.bindings, a panel in ui/photo.ui, pictures in the user folder photos/
    MEALKIT_VIEW_FIELD(bool, photoMode, false, "Photo mode (the action photo.toggle stops solo games and replays and frees the camera)");
    MEALKIT_VIEW_FIELD(bool, photoModeOnline, false, "Photo mode in matches with other players too (the match goes on; the camera can look around corners)");
    MEALKIT_VIEW_FIELD(f32, photoModeDistance, 10.0f, "Photo mode: how far the camera may leave its start (m, 0: no limit)");
    MEALKIT_VIEW_FIELD(u32, photoModeScale, 2, "Photo mode: size of a picture, times the window's (1-4)");
    // Bug report bundles (game/BugReport.h): F9 makes a zip of input recording/log/screenshot in the user folder bugreports/. Included in shipping builds too
    MEALKIT_VIEW_FIELD(bool, bugReports, true, "F9 saves a bug report (input recording, log, screenshot)");
    // Style presets (docs/CODING_MODEL.md "Shader code"): only the view changes, so outside the hash. Material features are in the model's glTF extras
    MEALKIT_VIEW_FIELD(LightingModelSetting, lightingModel, LightingModelSetting::Pbr, "Lighting model (Pbr, Toon, Unlit)");
    MEALKIT_VIEW_FIELD(std::string, toonRamp, {}, "Toon ramp image (under assets, left is shadow, right is lit, empty for 3 steps)");
    // Simulation tick rate (goes into the content hash). Time values are written in seconds in data, so changing it doesn't require editing tuning/tables.
    // 60 improves responsiveness/collisions but doubles simulation CPU and input packets (not for games with thousands of objects)
    MEALKIT_FIELD(u32, tickRate, 30, "Simulation ticks per second (30 or 60)");
    // How "Bake Navigation Mesh" makes assets/navmesh/<scene>.navmesh (asset/SceneNavMesh.h). Outside the hash: the baked file is in it
    MEALKIT_VIEW_FIELD(asset::NavMeshBakeSettings, navmesh, {}, "Navigation mesh");
    MEALKIT_VIEW_FIELD(std::string, language, "ko", "Default language (assets/strings/<language>.txt)");
    // Automatic input delay adjustment (decided by the host; doesn't need to match per peer, so outside the hash). Currently PC (wired) values; other platforms per kind in stage 5
    // Crossplay (docs/ROADMAP.md stage 5): off = the host only takes players using its input kind (keyboard/mouse, gamepad, touch). Decided by the host, outside the hash
    MEALKIT_VIEW_FIELD(bool, mixInputKinds, true, "Players with different input devices can play together");
    // Direct UDP packets are encrypted and authenticated (net/Secure.h); outside the hash. Peers must agree: off on one side stops them from connecting
    MEALKIT_VIEW_FIELD(bool, netEncrypt, true, "Encrypt direct network connections (Steam and EOS relays already are)");
    // A phone player's app goes to the background in a match (net/Lockstep.h "Away"). The host decides, outside the hash
    MEALKIT_VIEW_FIELD(f32, awayPauseSeconds, 5.0f, "When a phone player leaves the app, the match waits this long for them (s, 0: it goes on at once, at most 60)");
    MEALKIT_VIEW_FIELD(bool, inputDelayAuto, true, "Choose the input delay from the players' ping");
    MEALKIT_VIEW_FIELD(u32, inputDelayMinMs, 60, "Shortest input delay (ms)");
    MEALKIT_VIEW_FIELD(u32, inputDelayMaxMs, 270, "Longest input delay (ms, slower players are warned in the lobby)");
    // GPU targets (the sum is the frame GPU target). The defaults are what the default preset costs on the reference PC (Intel Xe integrated, 1280x720, 60 fps),
    // not a limit: there is no minimum spec (docs/DECISIONS.md 2026-11-25). The benchmark report and [Performance] compare per-pass GPU times with them and mark "over target";
    // nothing is blocked or lowered because of it unless the game turns dynamicResolution on. A game that aims at stronger hardware raises these values
    MEALKIT_VIEW_FIELD(f32, gpuBudgetOpaqueMs, 3.0f, "GPU budget: opaque objects (ms)");
    MEALKIT_VIEW_FIELD(f32, gpuBudgetShadowMs, 1.5f, "GPU budget: shadows (ms)");
    MEALKIT_VIEW_FIELD(f32, gpuBudgetPostMs, 1.0f, "GPU budget: post processing (ms)");
    MEALKIT_VIEW_FIELD(f32, gpuBudgetVfxMs, 1.0f, "GPU budget: effects and transparency (ms)");
    MEALKIT_VIEW_FIELD(f32, gpuBudgetUiMs, 0.5f, "GPU budget: UI (ms)");
    MEALKIT_VIEW_FIELD(f32, gpuBudgetLightCullMs, 0.5f, "GPU budget: light culling (ms, counted only with Forward+)");
    MEALKIT_VIEW_FIELD(f32, gpuBudgetSpareMs, 1.0f, "GPU budget: spare (ms)");
    // Dynamic resolution (render::ResolutionSettings), off by default (docs/DECISIONS.md 2026-12-17): the engine never lowers a game's picture on its own.
    // When on and GPU frame time exceeds the sum of the targets above, it lowers 3D resolution down to this scale (UI unchanged)
    MEALKIT_VIEW_FIELD(bool, dynamicResolution, false, "Dynamic resolution (lower 3D resolution over the GPU budget)");
    MEALKIT_VIEW_FIELD(f32, dynamicResolutionMinScale, 0.5f, "Dynamic resolution: lowest scale (0.25-1)");
    MEALKIT_VIEW_FIELD(f32, upscaleSharpness, 0.5f, "Upscale sharpening (0-1)");
    // How a reduced 3D picture is brought back to full size (render::Upscaler). Edge goes with TAA; Temporal replaces TAA and needs the scene depth
    MEALKIT_VIEW_FIELD(UpscalerSetting, upscaler, UpscalerSetting::Bilinear, "Upscaling (Bilinear, Edge: sharp edges with TAA, Temporal: built from several frames)");
    // Reflection probes (docs/ROADMAP.md stage 2): number used per scene (extra probes are dropped) and cube face size (rounded down to a power of two)
    MEALKIT_VIEW_FIELD(u32, probeMaxCount, 8, "Reflection probes per scene (max)");
    MEALKIT_VIEW_FIELD(u32, probeSize, 128, "Reflection probe size (px)");
    MEALKIT_VIEW_FIELD(f32, probeBlendDistance, 0.0f, "Reflection probes fade into each other over this distance (m, 0: one probe per object)");
    // Mods (docs/DECISIONS.md 2026-12-16): mount the *.pak files in <user folder>/mods after the game's own packs. They change what the simulation
    // reads only if both sides have them (the content hash decides); skins and sounds need no match
    MEALKIT_VIEW_FIELD(bool, modsFolder, true, "Load packs from the mods folder");
    MEALKIT_VIEW_FIELD(bool, workshopMods, true, "Load the Steam Workshop mods the player subscribed to (needs modsFolder and the Steam backend)");
    // Model streaming (asset::ModelCache::view, docs/DECISIONS.md 2026-12-16): models the view draws are read on a worker and uploaded within this budget
    // per frame, a box shows until one is ready. Models the simulation uses are still read at match start. Off: drawing waits for each model
    MEALKIT_VIEW_FIELD(bool, modelStreaming, true, "Load models in the background (a box shows until ready)");
    MEALKIT_VIEW_FIELD(f32, modelStreamBudgetMs, 2.0f, "Model streaming: GPU upload time per frame (ms)");
    // The same for the pictures of UI screens (ui::System::setImageStreaming; the budget above counts for them on its own) and for sounds and music
    // (audio::EngineDesc::background). Off: the first frame that shows a picture waits for it, and the start of the game for all sounds without a bank
    MEALKIT_VIEW_FIELD(bool, uiImageStreaming, true, "Load UI pictures in the background (their place is empty until ready)");
    MEALKIT_VIEW_FIELD(bool, soundStreaming, true, "Load sounds and music in the background (one that isn't ready starts a moment later)");
    // Point lights (docs/ROADMAP.md stage 2): lights used per object (1..8). More makes the pixel shader heavier
    MEALKIT_VIEW_FIELD(u32, pointLightsPerObject, 4, "Point lights per object (1-8)");
    // Sun shadows (docs/ROADMAP.md stage 2, render::ShadowSettings): cascade count, map size of one cascade, shadow distance from the camera
    MEALKIT_VIEW_FIELD(bool, shadows, true, "Sun shadows");
    MEALKIT_VIEW_FIELD(u32, shadowCascades, 2, "Shadow cascades (1-4: more stay sharp farther away, at one more depth pass each)");
    MEALKIT_VIEW_FIELD(u32, shadowMapSize, 1024, "Shadow map size (px)");
    MEALKIT_VIEW_FIELD(f32, shadowDistance, 40.0f, "Shadow distance (m)");
    // Spot and point light shadows (render::ShadowSettings::localSlots/localSize): tiles of the local shadow atlas (0 = none, no cost), a spot light with castShadow takes 1, a point light 6
    MEALKIT_VIEW_FIELD(u32, shadowLocalSlots, 0, "Local light shadow tiles (0-24; spot 1, point 6)");
    MEALKIT_VIEW_FIELD(u32, shadowLocalSize, 512, "Local light shadow tile size (px)");
    MEALKIT_VIEW_FIELD(f32, shadowSunSoftness, 0.0f, "Soft sun shadow edges: sun angular radius (degrees, 0: off, about 1.5 looks soft)");
    MEALKIT_VIEW_FIELD(f32, shadowCascadeBlend, 0.0f, "Shadow cascades: crossfade between them (0: a sharp switch, about 0.15; 0-0.5)");
    MEALKIT_VIEW_FIELD(f32, shadowSplitLambda, 0.8f, "Shadow cascades, 3 or 4: split evenly (0) to short near the camera (1)");
    MEALKIT_VIEW_FIELD(bool, shadowSmoothFilter, false, "Smoother hard shadow edges that crawl less (more shadow reads per pixel)");
    // Physically based shading (render::Renderer::setPhysicalShading): the PBR lighting model only. Off by default: the picture changes
    MEALKIT_VIEW_FIELD(bool, physicalShading, false, "Physically based shading (truer metal and rough surfaces, occlusion maps, clear coat; PBR only)");
    // Automatic exposure (render::PostParams::autoExposure): the scene's own exposure stays on top as compensation. Needs compute (not in browsers)
    MEALKIT_VIEW_FIELD(bool, autoExposure, false, "Automatic exposure (brightness adapts like an eye)");
    MEALKIT_VIEW_FIELD(f32, autoExposureMin, -3.0f, "Automatic exposure: darkest correction (EV)");
    MEALKIT_VIEW_FIELD(f32, autoExposureMax, 3.0f, "Automatic exposure: brightest correction (EV)");
    MEALKIT_VIEW_FIELD(f32, autoExposureSpeedBright, 3.0f, "Automatic exposure: speed when it gets brighter (1/s)");
    MEALKIT_VIEW_FIELD(f32, autoExposureSpeedDark, 1.0f, "Automatic exposure: speed when it gets darker (1/s)");
    // Procedural sky (render::ProceduralSky): drawn and lighting the scene from the sun's direction, in scenes without a sky HDRI
    MEALKIT_VIEW_FIELD(bool, proceduralSky, false, "Procedural sky (follows the sun and lights the scene; scenes without a sky HDRI)");
    MEALKIT_VIEW_FIELD(f32, proceduralSkyIntensity, 1.0f, "Procedural sky: brightness");
    MEALKIT_VIEW_FIELD(f32, proceduralSkyHaze, 1.0f, "Procedural sky: haze (0 clear, 1 ordinary, 10 milky)");
    MEALKIT_VIEW_FIELD(f32, proceduralSkySunSize, 0.53f, "Procedural sky: sun disk (degrees, 0: none)");
    MEALKIT_VIEW_FIELD(bool, proceduralSkyFog, true, "Procedural sky: distance fog takes the horizon's color");
    // Forward+ (docs/DECISIONS.md 2026-12-17, render::ForwardPlusSettings): a compute pass lists the point lights of each cluster of the view, so a
    // scene can have thousands of lights instead of the nearest few per object (without it: 255 per frame, forwardPlusMaxLights with it). Off = never,
    // On = always, Auto (default) = only in frames with more than forwardPlusAutoLights lights (it leaves below 90% of that), so a scene with few
    // lights pays nothing. Ignored where Renderer::forwardPlusSupported() is false (the limits stay 255 per frame and pointLightsPerObject per object;
    // the renderer logs a warning when lights are dropped). Files written before 2026-12-17 with `forwardPlus true/false` must say On/Off
    MEALKIT_VIEW_FIELD(ForwardPlusSetting, forwardPlus, ForwardPlusSetting::Auto, "Forward+ (Off, On, Auto: clustered lights above a count)");
    MEALKIT_VIEW_FIELD(u32, forwardPlusAutoLights, 64, "Forward+ Auto: lights per frame above which it switches on");
    MEALKIT_VIEW_FIELD(u32, forwardPlusMaxLights, 4096, "Forward+: most lights used per frame (1-16384)");
    MEALKIT_VIEW_FIELD(u32, forwardPlusMaxPerCluster, 32, "Forward+: lights kept per cluster (4-256)");
    // Soft particles (docs/ROADMAP.md visual feedback C): particles whose .fx has softDepth fade out where they meet a surface. Needs the scene depth
    // to be read, so it is off by default; ignored where Renderer::softParticlesSupported() is false
    MEALKIT_VIEW_FIELD(bool, softParticles, false, "Soft particles (fade where particles meet surfaces)");
    // Decals (docs/ROADMAP.md visual feedback A): game.feedback rows with a `decal` image leave pictures projected onto the surfaces at the event
    // position. Costs one draw call and one box per decal, and keeps the scene depth like soft particles do, so it is off by default; ignored where
    // Renderer::decalsSupported() is false
    MEALKIT_VIEW_FIELD(bool, decals, false, "Decals (feedback pictures projected on surfaces)");
    // Ambient occlusion (docs/ROADMAP.md visual feedback B): darkens creases and contact points in the main view (half resolution, four fullscreen draws,
    // about 0.7 ms at 720p on integrated graphics with the default 8 samples). Keeps the scene depth like decals do, so it is off by default; ignored where
    // Renderer::ambientOcclusionSupported() is false. The radius is in world units
    MEALKIT_VIEW_FIELD(bool, ambientOcclusion, false, "Ambient occlusion (darker creases and contact points)");
    MEALKIT_VIEW_FIELD(f32, ambientOcclusionRadius, 0.6f, "Ambient occlusion: radius (world units)");
    MEALKIT_VIEW_FIELD(f32, ambientOcclusionStrength, 1.0f, "Ambient occlusion: strength (0-4)");
    MEALKIT_VIEW_FIELD(u32, ambientOcclusionSamples, 8, "Ambient occlusion: samples per pixel (4-16; about 0.06 ms each at 720p)");
    // Dynamic global illumination (render::Renderer::setDynamicGi): off by default; light probes around the camera, nothing to place. Takes the place of the probe volume
    // below and of gi_volume objects. probeGiPerFrame counts for it too. Needs compute, quality High only, not in browsers
    MEALKIT_VIEW_FIELD(bool, dynamicGi, false, "Dynamic global illumination (surfaces light and color each other around the camera, follows moving lights and objects, no volumes needed; quality High only)");
    MEALKIT_VIEW_FIELD(f32, dynamicGiDistance, 48.0f, "Dynamic global illumination: how far from the camera (m, 12-240; shorter is finer: small rooms want 24)");
    MEALKIT_VIEW_FIELD(f32, dynamicGiIntensity, 1.0f, "Dynamic global illumination: strength (0-4)");
    // Probe volume global illumination (render::Renderer::setProbeGi): off by default; a fixed 8 x 6 x 8 grid of light probes over the box around the center
    // (half sizes below, in meters). Surfaces inside the box take their ambient light from it. Needs compute
    MEALKIT_VIEW_FIELD(bool, probeGi, false, "Probe volume GI (colored bounce light and darker covered corners in a box around the center; nothing while the scene stands still)");
    MEALKIT_VIEW_FIELD(f32, probeGiCenterX, 0.0f, "Probe GI: box center x (m)");
    MEALKIT_VIEW_FIELD(f32, probeGiCenterY, 2.0f, "Probe GI: box center y (m)");
    MEALKIT_VIEW_FIELD(f32, probeGiCenterZ, 0.0f, "Probe GI: box center z (m)");
    MEALKIT_VIEW_FIELD(f32, probeGiHalfX, 12.0f, "Probe GI: box half size x (m)");
    MEALKIT_VIEW_FIELD(f32, probeGiHalfY, 3.0f, "Probe GI: box half size y (m)");
    MEALKIT_VIEW_FIELD(f32, probeGiHalfZ, 12.0f, "Probe GI: box half size z (m)");
    MEALKIT_VIEW_FIELD(u32, probeGiPerFrame, 2, "Probe GI: probes refreshed per frame (1-16; each is six small scene draws)");
    MEALKIT_VIEW_FIELD(f32, probeGiIntensity, 1.0f, "Probe GI: strength of the bounce light (0-4)");
    // The player's graphics preset (settings screen: Low, Medium, High) cuts the opt-in features below down per frame (render::Renderer::setQualityLevel); High is every
    // feature as set here. A game where shadows or fog decide what a player sees locks the preset so every peer sees the same
    MEALKIT_VIEW_FIELD(bool, qualityLock, false, "Lock the graphics preset at High (the player's Low and Medium choices are ignored)");
    // Volumetric fog (render::Renderer::setVolumetricFog): off by default. Needs compute; adds to the classic fog, so keep that thin
    MEALKIT_VIEW_FIELD(bool, volumetricFog, false, "Volumetric fog (light scattering through haze: sun shafts, glowing lights; about +0.4 ms)");
    MEALKIT_VIEW_FIELD(f32, volumetricFogDensity, 0.02f, "Volumetric fog: density (1/m, 0.01-0.05 is light haze)");
    MEALKIT_VIEW_FIELD(f32, volumetricFogDistance, 60.0f, "Volumetric fog: distance covered (m)");
    MEALKIT_VIEW_FIELD(f32, volumetricFogHeightFalloff, 0.0f, "Volumetric fog: thinning with height (1/m, 0: uniform)");
    // Shadow cache (render::Renderer::setShadowCache): off by default. Skips a shadow atlas whose casters, lights and camera did not change
    MEALKIT_VIEW_FIELD(bool, shadowCache, false, "Shadow cache (reuses the shadow maps of a still scene, local light shadows while the camera moves; costs about 0.1 ms per 10000 instances)");
    // Screen space reflections (render::Renderer::setScreenSpaceReflections): off by default. Skinned and translucent meshes do not reflect, quality Medium and Low switch it off
    MEALKIT_VIEW_FIELD(bool, screenSpaceReflections, false, "Screen space reflections (shiny surfaces mirror what is on screen; about +1 ms)");
    MEALKIT_VIEW_FIELD(f32, screenSpaceReflectionsIntensity, 1.0f, "Screen space reflections: strength (0-2)");
    MEALKIT_VIEW_FIELD(f32, screenSpaceReflectionsDistance, 20.0f, "Screen space reflections: how far a reflection reaches (m)");
    // Screen space traced GI (render::Renderer::setScreenSpaceGi): off by default, PBR only, quality High only, not in browsers
    MEALKIT_VIEW_FIELD(bool, screenSpaceGi, false, "Screen space global illumination (lit surfaces color their surroundings, no volumes needed; quality High only, a costly effect)");
    MEALKIT_VIEW_FIELD(f32, screenSpaceGiIntensity, 1.0f, "Screen space global illumination: strength (0-4)");
    MEALKIT_VIEW_FIELD(f32, screenSpaceGiRadius, 4.0f, "Screen space global illumination: how far light bounces (m)");
    MEALKIT_VIEW_FIELD(u32, screenSpaceGiRays, 2, "Screen space global illumination: rays per pixel (1-4)");
    // Virtual sun shadows (render::Renderer::setVirtualShadows): off by default, drawn on top of the cascades; quality Low switches them off, not in browsers
    MEALKIT_VIEW_FIELD(bool, virtualShadows, false, "Virtual sun shadows (sharp near the camera and far away; uses more video memory)");
    MEALKIT_VIEW_FIELD(f32, virtualShadowTexel, 0.006f, "Virtual sun shadows: finest detail (m per texel)");
    MEALKIT_VIEW_FIELD(u32, virtualShadowLevels, 4, "Virtual sun shadows: detail levels (1-6, each reaches twice as far as the one before)");
    MEALKIT_VIEW_FIELD(u32, virtualShadowPages, 64, "Virtual sun shadows: most pages kept (1-256, about 1 MB of video memory each)");
    // GPU culling (render::Renderer::setGpuCulling): off by default, the picture stays the same; not in browsers
    MEALKIT_VIEW_FIELD(bool, gpuCulling, false, "GPU culling (the graphics card leaves out objects outside the view; helps scenes with thousands of objects)");
    MEALKIT_VIEW_FIELD(bool, gpuOcclusionCulling, true, "GPU culling: also leave out objects hidden behind others");
    // Camera motion blur (render::Renderer::setMotionBlur): off by default. Moving objects blur too when the view code sets their previous transform (render::setPreviousTransform)
    MEALKIT_VIEW_FIELD(bool, motionBlur, false, "Camera motion blur (smears the picture along camera movement; about +0.3 ms)");
    MEALKIT_VIEW_FIELD(f32, motionBlurShutter, 0.5f, "Motion blur: fraction of the motion blurred (0-2)");
    // Depth of field (render::Renderer::setDepthOfField): off by default. The focus distance is a fixed value here; a game that follows its player calls setDepthOfField itself
    MEALKIT_VIEW_FIELD(bool, depthOfField, false, "Depth of field (blur in front of and behind the focus distance; about +0.5 ms)");
    MEALKIT_VIEW_FIELD(f32, depthOfFieldFocus, 8.0f, "Depth of field: focus distance (m)");
    MEALKIT_VIEW_FIELD(f32, depthOfFieldBlur, 6.0f, "Depth of field: largest blur radius (px, 1-24)");
    // Temporal anti-aliasing (render::Renderer::setTaa): off by default. Camera motion only (objects moving on their own trail slightly); skipped under dynamic resolution
    MEALKIT_VIEW_FIELD(bool, taa, false, "Temporal anti-aliasing (steadier edges and thin lines; about +0.3 ms)");
    MEALKIT_VIEW_FIELD(f32, taaFeedback, 0.9f, "TAA history weight (0-0.98: higher is smoother and ghosts more)");
    MEALKIT_VIEW_FIELD(bool, ambientOcclusionGtao, false, "Ambient occlusion: ground truth AO (horizon based, cleaner than the default estimator)");
    // Sun light shafts (docs/ROADMAP.md visual feedback E): glow around objects in front of the sun, in the main view, only while the sun is on screen
    // or just off it. Two fullscreen draws; keeps the scene depth like decals do, so it is off by default; ignored where Renderer::lightShaftsSupported() is false
    MEALKIT_VIEW_FIELD(bool, lightShafts, false, "Light shafts (glow around objects in front of the sun)");
    MEALKIT_VIEW_FIELD(f32, lightShaftsIntensity, 0.5f, "Light shafts: intensity (0-4)");
    MEALKIT_VIEW_FIELD(f32, lightShaftsLength, 0.8f, "Light shafts: how far toward the sun each ray reaches (0.1-1)");
    // Edge outline (Renderer::setEdgeOutline, shaders/Outline.hlsl): ink on silhouettes and convex creases found in the scene depth, one fullscreen draw. Keeps the scene depth
    // like decals do, so it is off by default; ignored where Renderer::edgeOutlineSupported() is false. Particles, sprites and decals are not outlined
    MEALKIT_VIEW_FIELD(bool, edgeOutline, false, "Edge outline (ink lines on silhouettes and creases)");
    MEALKIT_VIEW_FIELD(f32, edgeOutlineWidth, 1.0f, "Edge outline: width in pixels (1-4)");
    MEALKIT_VIEW_FIELD(f32, edgeOutlineThreshold, 0.5f, "Edge outline: how sharp a crease must be (0.05-4, higher: fewer inner lines)");
    MEALKIT_VIEW_FIELD(f32, edgeOutlineOpacity, 1.0f, "Edge outline: opacity (0-1)");
    // Contact shadows (Renderer::setContactShadows, shaders/ContactShadows.hlsl): a short screen space ray toward the sun from every sun facing pixel, for small sharp shadows the
    // cascaded shadow maps are too coarse for. One fullscreen draw; keeps the scene depth like decals do, so it is off by default; ignored where Renderer::contactShadowsSupported() is false
    MEALKIT_VIEW_FIELD(bool, contactShadows, false, "Contact shadows (small sharp shadows near objects)");
    MEALKIT_VIEW_FIELD(f32, contactShadowsLength, 0.6f, "Contact shadows: ray length in meters (0.05-4)");
    MEALKIT_VIEW_FIELD(f32, contactShadowsStrength, 0.7f, "Contact shadows: darkness (0-1)");
    MEALKIT_VIEW_FIELD(u32, contactShadowsSteps, 12u, "Contact shadows: samples per ray (2-32)");
    // Hatching (Renderer::setHatching): screen space diagonal lines over the dark steps of the toon ramp, so Toon shadows look drawn. Toon lighting only; no extra pass
    MEALKIT_VIEW_FIELD(bool, hatching, false, "Hatching (drawn lines in Toon shadows)");
    MEALKIT_VIEW_FIELD(f32, hatchingSpacing, 4.0f, "Hatching: distance between lines in pixels (2-32)");
    MEALKIT_VIEW_FIELD(f32, hatchingStrength, 0.7f, "Hatching: how dark the lines are (0-1)");
    MEALKIT_VIEW_FIELD(f32, hatchingThreshold, 0.6f, "Hatching: toon ramp value under which lines appear (0-1; half of it adds a second direction)");
    // Small-object distance cull (asset::ModelKindSettings::cullSize; kind = folder under assets/models/): screen size below which instances aren't drawn, 0 = off
    MEALKIT_VIEW_FIELD(f32, cullCharactersSize, asset::kDefaultKindSettings[0].cullSize, "Cull below screen size: characters");
    MEALKIT_VIEW_FIELD(f32, cullPropsSize, asset::kDefaultKindSettings[1].cullSize, "Cull below screen size: props");
    MEALKIT_VIEW_FIELD(f32, cullEnvironmentSize, asset::kDefaultKindSettings[2].cullSize, "Cull below screen size: environment");
};

struct ProjectFile {
    ProjectSettings settings;
    // "game." lines (paths with the prefix removed). Code that doesn't know the game type (the editor before loading the game DLL) doesn't lose them on save.
    reflect::TextFields gameFields;
    reflect::TextFields unknownFields; // lines this engine doesn't know (items written by a newer engine). Written back as is
    std::string header;                // comment lines before the first key ("# ..."), kept as is on save
};

// false and a reason on failure. Unknown keys warn and go into unknownFields.
bool loadProjectFile(const std::string& path, ProjectFile& out, std::string* error = nullptr);
bool saveProjectFile(const std::string& path, const ProjectFile& project);

// Puts gameFields into the game type value (undeclared paths warn).
void applyGameSettings(const ProjectFile& project, const reflect::TypeInfo& gameType, void* gameData);

// For game executables: finds and reads mealkit.project in the executable folder (shipping) or above it (development) and puts game items into gameData.
// If the file is missing, leaves defaults as is and returns false (warning log).
bool loadGameProject(ProjectFile& out, const reflect::TypeInfo* gameType = nullptr, void* gameData = nullptr);

// `--project-set <key> <value>` (benchmarks, A/B cost comparison): loadGameProject applies these over the file's values (a "game." key
// reaches the game's own settings). The file isn't changed. Unknown keys warn and are ignored. Call before loadGameProject.
void addProjectOverride(const std::string& key, const std::string& value);

// Sets the project's tick rate as the process tick rate (reflect::setTickRate, 10..120). Call before reading time fields (Ticks).
// Called by loadGameProject, loadMatchData, and the editor's project open
void applyTickRate(const ProjectSettings& settings);
// Length of one tick (seconds, process tick rate)
inline f32 tickDt() { return 1.0f / static_cast<f32>(reflect::tickRate()); }
// Milliseconds to ticks (rounded, at least 1)
inline u32 msToTicks(u32 ms) { return std::max(1u, static_cast<u32>(static_cast<f32>(ms) * static_cast<f32>(reflect::tickRate()) / 1000.0f + 0.5f)); }

// The project setting's input delay range in ticks (tickMs: ms per tick)
session::AutoDelay autoDelayOf(const ProjectSettings& settings, f32 tickMs);

// Per-kind model draw settings (passed to ModelCache::setKindSettings)
inline void modelKindSettings(const ProjectSettings& s, asset::ModelKindSettings (&out)[asset::kModelKindCount]) {
    out[0] = {s.cullCharactersSize};
    out[1] = {s.cullPropsSize};
    out[2] = {s.cullEnvironmentSize};
}

// findAsset path of the start scene ("assets/scenes/arena.scene")
inline std::string startSceneAsset(const ProjectSettings& settings) { return assetFilePath(settings.scene); }
// Per-player file folder (rebound keys, settings, saves): user app data folder/<game name>. Unrelated to the content hash.
std::string userFolder(const ProjectSettings& settings);
// A random number this copy of the game keeps in <userFolder>/install.id, made the first time: a host that removed this player knows them by
// it after a restart (net::LockstepSession::setInstallId). It says nothing about the person or the computer. 0 without a user folder
u64 installId(const std::string& userFolder);

} // namespace mealkit::game
