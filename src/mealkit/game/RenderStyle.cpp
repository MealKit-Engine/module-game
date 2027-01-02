#include "mealkit/game/RenderStyle.h"

#include "mealkit/core/Log.h"
#include "mealkit/platform/Image.h"
#include "mealkit/platform/Paths.h"
#include "mealkit/render/Sprites.h"

namespace mealkit::game {

namespace {
constexpr u32 kMaxRampWidth = 1024; // only the first row of the ramp is used. Larger images are downscaled on read
} // namespace

bool applyRenderStyle(const ProjectSettings& settings, render::Renderer& renderer, RenderStyleState& state) {
    render::setCompressedSprites(settings.compressedSprites);
    renderer.setTaa(settings.taa, settings.taaFeedback);
    renderer.setProbeGi(settings.probeGi, {settings.probeGiCenterX, settings.probeGiCenterY, settings.probeGiCenterZ}, {settings.probeGiHalfX, settings.probeGiHalfY, settings.probeGiHalfZ},
                        settings.probeGiPerFrame, settings.probeGiIntensity);
    renderer.setDynamicGi(settings.dynamicGi, settings.dynamicGiDistance, settings.dynamicGiIntensity);
    renderer.setVolumetricFog(settings.volumetricFog, settings.volumetricFogDensity, 0.5f, settings.volumetricFogDistance, settings.volumetricFogHeightFalloff);
    renderer.setShadowCache(settings.shadowCache);
    renderer.setScreenSpaceReflections(settings.screenSpaceReflections, settings.screenSpaceReflectionsIntensity, settings.screenSpaceReflectionsDistance);
    renderer.setScreenSpaceGi(settings.screenSpaceGi, settings.screenSpaceGiIntensity, settings.screenSpaceGiRadius, settings.screenSpaceGiRays);
    renderer.setVirtualShadows({settings.virtualShadows, settings.virtualShadowTexel, settings.virtualShadowLevels, settings.virtualShadowPages});
    renderer.setGpuCulling(settings.gpuCulling, settings.gpuOcclusionCulling);
    renderer.setMotionBlur(settings.motionBlur, settings.motionBlurShutter);
    renderer.setDepthOfField(settings.depthOfField, settings.depthOfFieldFocus, settings.depthOfFieldBlur);
    renderer.setLightsPerObject(settings.pointLightsPerObject); // just a few values, so passed every time
    renderer.setShadows({settings.shadows, settings.shadowCascades, settings.shadowMapSize, settings.shadowDistance, settings.shadowLocalSlots, settings.shadowLocalSize, settings.shadowSunSoftness,
                         settings.shadowCascadeBlend, settings.shadowSplitLambda, settings.shadowSmoothFilter});
    renderer.setPhysicalShading(settings.physicalShading);
    renderer.setUpscaler(static_cast<render::Upscaler>(settings.upscaler));
    renderer.setProbeBlend(settings.probeBlendDistance);
    renderer.setSoftParticles(settings.softParticles && renderer.softParticlesSupported());
    renderer.setDecals(settings.decals); // no supported() test: drawDecals does nothing without the scene depth (WebGPU), and the scene may not exist yet here
    renderer.setAmbientOcclusion(settings.ambientOcclusion, settings.ambientOcclusionRadius, settings.ambientOcclusionStrength, settings.ambientOcclusionSamples, settings.ambientOcclusionGtao); // like decals: no supported() test
    renderer.setLightShafts(settings.lightShafts, settings.lightShaftsIntensity, settings.lightShaftsLength);
    renderer.setContactShadows(settings.contactShadows, settings.contactShadowsLength, settings.contactShadowsStrength, settings.contactShadowsSteps);
    renderer.setHatching(settings.hatching, settings.hatchingSpacing, settings.hatchingStrength, settings.hatchingThreshold);
    renderer.setEdgeOutline(settings.edgeOutline, settings.edgeOutlineWidth, settings.edgeOutlineThreshold, {0.02f, 0.02f, 0.03f}, settings.edgeOutlineOpacity);
    render::ForwardPlusSettings forwardPlus;
    const bool supported = renderer.forwardPlusSupported();
    forwardPlus.enabled = supported && settings.forwardPlus == ForwardPlusSetting::On;
    forwardPlus.automatic = supported && settings.forwardPlus == ForwardPlusSetting::Auto;
    forwardPlus.autoLights = settings.forwardPlusAutoLights;
    forwardPlus.maxLights = settings.forwardPlusMaxLights;
    forwardPlus.maxPerCluster = settings.forwardPlusMaxPerCluster;
    renderer.setForwardPlus(forwardPlus);
    const f32 gpuBudgetMs = settings.gpuBudgetOpaqueMs + settings.gpuBudgetShadowMs + settings.gpuBudgetPostMs + settings.gpuBudgetVfxMs +
                            settings.gpuBudgetUiMs + settings.gpuBudgetSpareMs + (forwardPlus.enabled || (forwardPlus.automatic && renderer.forwardPlusActive()) ? settings.gpuBudgetLightCullMs : 0.0f);
    renderer.setDynamicResolution(settings.dynamicResolution, settings.dynamicResolutionMinScale, gpuBudgetMs, settings.upscaleSharpness);
    const std::string rampFile = settings.toonRamp.empty() ? std::string() : findAssetFile(settings.toonRamp);
    const unsigned long long rampTime = rampFile.empty() ? 0 : fileWriteTime(rampFile);
    if (state.applied && state.lightingModel == settings.lightingModel && state.toonRamp == settings.toonRamp &&
        state.rampTime == rampTime)
        return false;

    const bool modelChanged = !state.applied || state.lightingModel != settings.lightingModel;
    renderer.setLightingModel(static_cast<render::LightingModel>(settings.lightingModel));
    if (!state.applied || state.toonRamp != settings.toonRamp || state.rampTime != rampTime) {
        Image ramp;
        if (settings.toonRamp.empty()) {
            renderer.setToonRamp(nullptr);
        } else if (!rampFile.empty() && loadImage(rampFile, kMaxRampWidth, ramp)) {
            renderer.setToonRamp(&ramp);
        } else {
            MEALKIT_WARN("Toon ramp assets/%s: cannot read the image, using the default 3 steps", settings.toonRamp.c_str());
            renderer.setToonRamp(nullptr);
        }
    }
    if (modelChanged && state.applied)
        MEALKIT_INFO("Lighting model: %s", reflect::enumName(settings.lightingModel).c_str());
    state.applied = true;
    state.lightingModel = settings.lightingModel;
    state.toonRamp = settings.toonRamp;
    state.rampTime = rampTime;
    return true;
}

void applyViewStyle(const ProjectSettings& settings, render::FrameParams& frame) {
    frame.proceduralSky.enabled = settings.proceduralSky;
    frame.proceduralSky.intensity = settings.proceduralSkyIntensity;
    frame.proceduralSky.haze = settings.proceduralSkyHaze;
    frame.proceduralSky.sunDiskSize = settings.proceduralSkySunSize;
    frame.proceduralSky.fog = settings.proceduralSkyFog;
    frame.post.autoExposure = settings.autoExposure;
    frame.post.autoExposureMin = settings.autoExposureMin;
    frame.post.autoExposureMax = settings.autoExposureMax;
    frame.post.autoExposureSpeedBright = settings.autoExposureSpeedBright;
    frame.post.autoExposureSpeedDark = settings.autoExposureSpeedDark;
}

} // namespace mealkit::game
