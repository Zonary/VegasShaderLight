// UNOFFICIAL 2026-11-02 the post-process chain as step tables (EffectChain.h). The two tables at the bottom of this file are the
// order of the frame; each step is one block of what ShaderManager::RenderEffectsPreTonemapping / RenderEffects did inline, moved
// here unchanged (same conditions, calls, timers, PixelInspector / Diagnostics calls, in the same order). A step reads what it
// shares with others from the ChainContext: the lines at the top of a step marked "ctx" are those reads, the "ctx.x = x" lines at
// its end are what it hands on. A static GpuTimer moved into the one step that uses it, with its name unchanged.
//
// The whole frame, in order (step -> what it does -> when it does something):
//
// Pre-tonemap chain (ShaderManager::RenderEffectsPreTonemapping, after its early returns; HDR scene in, before the game's tonemap)
//   1  FrameQuad                        Frame quad: the effects' vertex stream and FVF
//                                       when: always
//   2  SceneInProbes                    PixelInspector capture + Diagnostics stage mark of the scene as the game drew it
//                                       when: always (the tools do nothing while off)
//   3  DepthAndNormals                  RenderDepthAndNormals: TESR_DepthBuffer + TESR_NormalsBuffer
//                                       when: always
//   4  ObjectMotion                     Object motion: the world-space move of what moved, for TAA / FSR
//                                       when: ObjectMotion::Live
//   6  DepthNormalProbes                PixelInspector captures of the linear depth and the view normal
//                                       when: always (nothing while off)
//   8  OrthoProbe                       Test tools: the depth the effects read, after an ortho dump
//                                       when: NVR_TEST_TOOLS builds
//  10  BackDepth                        Back depth (the near objects' back faces)
//                                       when: always (nothing unless on)
//  13  ChainBegin                       FrameChain::Begin (or the legacy copy into RenderedSurface); arms Chain.End() for the end of the call
//                                       when: always
//  14  MaterialCapture                  MaterialAware reflections: the materials in the scene's alpha copied out
//                                       when: always (nothing without it)
//  15  SkinScattering                   Screen-space skin blur, on the scene exactly as drawn
//                                       when: SkinScattering effect + Skin shaders active
//  16  SkyViewTable                     Physical sky table (read by the sky shader next frame)
//                                       when: SkyView->ShouldRender()
//  17  VolumetricClouds                 Volumetric clouds over the sky
//                                       when: wouldRender(VolumetricClouds)
//  18  AmbientLightTakeover             AmbientLight on: AmbientOcclusion and BounceLight switched off until the call returns
//                                       when: always (sets ambientLight); sets ambientLight
//  19  HiZ                              Hi-Z pyramid (NVR DXVK compute) for AmbientLight
//                                       when: DxvkCompute::PassesOn() && ambientLight && HiZWanted
//  20  CompositePlan                    Whether the AO is applied by the fog composite or by its own pass; FlickerWatch flags
//                                       when: always (sets context flags); sets AO, Fog, aoApplies, composite
//  22  CoverMapUpdate                   Persistent wetness and snow: the cover map update
//                                       when: TheCoverMap && (wet || snow)
//  23  SnowAccumulation                 Snow accumulation (CapturedNormals off in an upscaled-before-effects frame; jitter)
//                                       when: always called (the effect decides)
//  24  AmbientOcclusion                 AO (deferred combine for the composite), the composite's fallback
//                                       when: always called
//  25  SpecularBouncePlan               specularRenders / bounceIntoSpecular: the bounce combine folded into the specular's
//                                       when: always (sets context flags); sets specularRenders, bounceIntoSpecular
//  26  AmbientLight                     AmbientLight: prepare, the AO sky pass, AO + bounce in one pass
//                                       when: ambientLight
//  27  LitProbes                        FlickerWatch Lit probe; SettingShots stage shot (test tools)
//                                       when: FlickerWatch on outdoors / NVR_TEST_TOOLS
//  28  BounceLight                      Bounce light (deferred combine when it goes into the specular)
//                                       when: BounceLight->Enabled
//  29  BloodFlow                        Blood flow
//                                       when: always called (nothing with no blood near)
//  30  WetFlashlightSpecularUnderwater  wetness reflections, the HUD raindrops' wetness, wet world, flashlight beam + flashlight, specular (with the bounce combine), underwater
//                                       when: each as its effect decides
//  31  SpillSelfTest                    NeonSpillSelfTest capture
//                                       when: NVR_TEST_TOOLS builds
//  32  Reflections                      Screen-space reflections (Hi-Z, buffers, composite) or the surroundings cube alone
//                                       when: wouldRender(Reflections) / CubeWanted
//  33  VolumetricLightGrid              Froxel grid of the volumetric light, for the fog
//                                       when: CompositeTechnique() == 8 && wouldRender(VolumetricLight) (sets lightGrid); sets lightGrid
//  34  VolumetricFog                    Volumetric fog, with the composite AO apply and its fallback
//                                       when: always called
//  35  VolumetricLight                  Volumetric light composite (if the fog did not), or its own buffers + composite
//                                       when: lightGrid / wouldRender(VolumetricLight)
//  35b DustMotes                        Dust specks in lit air: half-res pass into its buffer, additive pass into the current image
//                                       when: DustMotes on for the cell type, a lamp within reach or the sun's grid (ShouldRender)
//  36  Sandstorm                        Sandstorm (fast path or the original)
//                                       when: always called (nothing outside a storm)
//  37  GodRays                          God rays
//                                       when: always called
//  37b SunGlare                         The sun's lens glare (halo, starburst, streak) on the HDR picture
//                                       when: SunGlare on, outdoors by day, the sun in front of the camera (ShouldRender)
//  38  RayReconstruction                DLSS Ray Reconstruction point
//                                       when: Effects.TAA (off: nothing)
//  39  LumaExposureBloom                Average luma (compute or D3D9), exposure, bloom buffers
//                                       when: avglumaRequired / not identity exposure
//  40  LensAndPreTonemapLUT             Lens, and the LUT when it runs before the tonemap
//                                       when: LUT: Settings.PreTonemapping
//
// Post-tonemap chain (ShaderManager::RenderEffects, after its early returns; the tonemapped picture in, the screen out)
//   1  FrameQuad              Frame quad stream + FVF; the render target
//                             when: always
//   2  ChainBegin             FrameChain::Begin (or the legacy copy); arms Chain.End() for the end of the call
//                             when: always
//   3  TonemapProbes          PixelInspector + Diagnostics stage mark of the tonemapped picture; the clip view's start capture
//                             when: always (tools off: nothing)
//   4  FusedPassPlan          colorLUT / cinemaDither: Coloring+LUT and Cinema+SkyDither in one pass
//                             when: always (sets context flags); sets colorLUT, cinemaDither
//   5  FinalEffect            FrameChain::SetFinalEffect: the effect that renders last writes the game target
//                             when: always
//   6  TAA                    TAA (and its upscaler paths)
//                             when: always called (off by default)
//   7  WeatherAndLegacyBloom  Rain, snow, GPU particles, legacy bloom
//                             when: always called
//   8  HeatHaze               Heat haze
//                             when: always called
//   9  VolumetricSmoke        GunFX volumetric smoke
//                             when: always called
//  10  BarrelHaze             GunFX barrel haze
//                             when: always called
//  11  ColoringLUT            Coloring, and the LUT (or both in one pass)
//                             when: LUT: not PreTonemapping and not fused
//  12  DepthOfField           Depth of field (distant-only technique when autofocus is off)
//                             when: always called
//  13  MotionBlur             Motion blur
//                             when: always called
//  14  LensOverlays           Blood lens, water lens, LowHF
//                             when: always called
//  15  DitherBuster           Dither buster
//                             when: always called
//  16  SMAA                   SMAA
//                             when: always called
//  17  FXAA                   FXAA
//                             when: always called
//  18  Sharpening             Sharpening
//                             when: always called
//  19  Cinema                 Cinema (with the sky dither when fused)
//                             when: always called
//  20  ImageAdjust            Image adjust
//                             when: always called
//  21  Bodycam                Body camera look
//                             when: always called
//  22  Dream                  Dream (a "fun" trip look, off by default)
//                             when: always called
//  23  SkyDither              Sky dither
//                             when: !cinemaDither
//  25  GBufferView            [Main.Main.Quality] GBufferView (test only)
//                             when: always called (nothing otherwise)
//  26  Debug                  Debug effect + the clipping view
//                             when: always called
//  27  CoverMapDebug          Cover map debug view
//                             when: TheCoverMap
//  28  FlickerWatch           FlickerWatch frame check (or its flags cleared)
//                             when: FlickerWatch on outdoors

#include "OrthoProbe.h"	// UNOFFICIAL 2026-10-17 test tools (AfterCombine)
#include "ShelvedEffects.h"	// UNOFFICIAL 2026-11-16 BloodFlow and DustMotes: not in release builds (no step, no slot)
#include "CapturedNormals.h"	// UNOFFICIAL 2026-10-28 CapturedNormals (TESR_CapturedNormalsData)
#include "ObjectMotion.h"	// UNOFFICIAL 2026-10-29 ObjectMotion (TESR_ObjectMotionData)
#include "Diagnostics.h"	// UNOFFICIAL 2026-11-01 the flash detector's stage probes (StageMark), the report burst's VL stages
#include "FlickerWatch.h"	// UNOFFICIAL 2026-10-23 test only
#include "GpuProfiler.h"
#include "PixelInspector.h"	// UNOFFICIAL 2026-10-26 (debugging tool)
#include "BackDepth.h"	// UNOFFICIAL 2026-10-31 BackDepth
#include "EffectSelfTest.h"
#include "../effects/GpuParticles/GpuParticles.h"	// UNOFFICIAL 2026-10-26 (NVR DXVK 1.5-particles)
#include "../effects/CoverMap/CoverMap.h"	// UNOFFICIAL 2026-10-27 Persistent wetness and snow
#include "Upscaler.h"	// UNOFFICIAL 2026-10-30 DLSS Ray Reconstruction
#include "DistantLandProto.h"
#include "EffectChain.h"


// The scope guards, as the two functions' local structs did it.
ChainContext::ChainGuard::~ChainGuard() { if (armed) TheShaderManager->Chain.End(); }
ChainContext::EnabledGuard::~EnabledGuard() { if (effect) effect->Enabled = was; }

// Was the lambda wouldRender in RenderEffectsPreTonemapping (same body).
static bool wouldRender(EffectRecord* effect) { return effect && effect->Enabled && effect->Effect && effect->ShouldRender(); }
// Was the lambda renders in RenderEffects (same body).
static bool renders(EffectRecord* effect) { return effect && effect->Enabled && effect->Effect && effect->ShouldRender(); }

// ---------------------------------------------------------------------------------------------------------------------------
// Pre-tonemap steps (were RenderEffectsPreTonemapping's body)
// ---------------------------------------------------------------------------------------------------------------------------

void ShaderManager::PreStep_FrameQuad(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	// prepare device for effects
	Device->SetStreamSource(0, FrameVertex, 0, sizeof(FrameVS));
	Device->SetFVF(FrameFVF);
}

void ShaderManager::PreStep_SceneInProbes(ChainContext& ctx) {
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	// UNOFFICIAL 2026-10-26 pixel inspector (core\PixelInspector.h, off by default): the scene as the game drew it, before any NVR effect.
	PixelInspector::CaptureIf("Scene in (HDR, before Vegas Shaders)", RenderTarget);
	Diagnostics::StageMark(Diagnostics::SceneMarkName, RenderTarget);	// UNOFFICIAL 2026-11-01: the flash detector's first stage (core/Diagnostics.h)
}

void ShaderManager::PreStep_DepthAndNormals(ChainContext& ctx) {
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	// render post process normals for use by shaders
	RenderDepthAndNormals(RenderTarget);
}

void ShaderManager::PreStep_ObjectMotion(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	// UNOFFICIAL 2026-10-29 [Main.Main.Quality] ObjectMotion (core/ObjectMotion.h): the world-space move of what moved since last frame, for
	// every temporal reader (TAA, FSR's motion vectors). Off: nothing runs (TESR_ObjectMotionData.x = 0).
	if (ObjectMotion::Live) {
		static GpuTimer objectMotionTimer("Object motion");
		GpuProfileScope gpu(objectMotionTimer, Device);
		ObjectMotion::Render(Device, Effects.CombineDepth->Textures.CombinedDepthTexture);
		Device->SetRenderTarget(0, RenderTarget);
		Device->SetStreamSource(0, FrameVertex, 0, sizeof(FrameVS));
		Device->SetFVF(FrameFVF);
	}
}

void ShaderManager::PreStep_DepthNormalProbes(ChainContext& ctx) {
	// UNOFFICIAL 2026-10-26 pixel inspector: the linear depth and the view normal every effect reads.
	PixelInspector::CaptureIf("Depth (TESR_DepthBuffer, linear / farZ)", Effects.CombineDepth->Textures.CombinedDepthTexture, PixelInspector::Depth);
	PixelInspector::CaptureIf("View normal (TESR_NormalsBuffer)", Effects.Normals->Textures.NormalsTexture, PixelInspector::Normal);
}

void ShaderManager::PreStep_OrthoProbe(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
#if NVR_TEST_TOOLS
	OrthoProbe::AfterCombine(Device);	// UNOFFICIAL 2026-10-17 test tools: the depth the effects read, after an ortho dump
#endif
}

void ShaderManager::PreStep_BackDepth(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	// The depth and normals exist; indoors and outdoors.
	BackDepth::Render(Device);	// UNOFFICIAL 2026-10-31 BackDepth: the near objects' back faces, for the effects' thickness (off)
}

void ShaderManager::PreStep_ChainBegin(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* RenderedSurface = ctx.RenderedSurface;
	// Start the copy-free chain (FrameChain), or seed the rendered texture for the legacy path in
	// which every effect keeps it equal to the render target. TESR_SourceBuffer is refreshed by
	// each effect that actually samples it (EffectRecord::usesSourceBuffer). Effects are handed
	// TheTextureManager->RenderedSurface at call time because the chain swaps it.
	ctx.chainGuard.armed = true;	// (was the local ChainGuard here: ChainContext ends the chain when RenderEffectsPreTonemapping returns)
	if (!Chain.Begin(RenderTarget))
		Device->StretchRect(RenderTarget, NULL, RenderedSurface, NULL, D3DTEXF_NONE);
}

void ShaderManager::PreStep_MaterialCapture(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	// UNOFFICIAL 2026-10-20 MaterialAware reflections (core/ReflMaterial.h): the materials the world scene left in the scene's alpha,
	// copied out before the first effect draws over it.
	Effects.Reflections->CaptureMaterial(Device);
	Device->SetRenderTarget(0, RenderTarget);
}

void ShaderManager::PreStep_SkinScattering(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	// UNOFFICIAL the screen-space skin blur ([Shaders.Skin.Scattering] ScreenSpace, SkinScattering.h): first, on the scene exactly as
	// drawn: it recognises skin by comparing each pixel with the colour the skin shader wrote, which any effect before it would
	// change. Shadows, AO and fog then apply to the scattered skin like everything else. Nothing runs with it off.
	if (Effects.SkinScattering && Shaders.Skin && Shaders.Skin->Active()) {	// Render checks the rest (ShouldRender resolves the targets: once)
		static GpuTimer skinScatterTimer("Skin scattering");
		GpuProfileScope gpu(skinScatterTimer, Device);
		{ Effects.SkinScattering->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.SkinScattering); }	// pass 2 reads the unblurred scene
	}
}

void ShaderManager::PreStep_SkyViewTable(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	// UNOFFICIAL physical sky: its table for the sky shader (read next frame), first, so the clouds can use it this frame too.
	if (Effects.SkyView && Effects.SkyView->ShouldRender()) {
		static GpuTimer skyViewTimer("Physical sky table");
		GpuProfileScope gpu(skyViewTimer, Device);
		Effects.SkyView->RenderTable(Device, RenderTarget);
	}
}

void ShaderManager::PreStep_VolumetricClouds(ChainContext& ctx) {
	static GpuTimer cloudsTimer("Volumetric clouds");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	// UNOFFICIAL, optional: volumetric clouds over the sky (VolumetricClouds.h). First, so the shadow and AO applies and
	// the fog all see them as part of the sky, and the composite apply below is not affected.
	if (wouldRender(Effects.VolumetricClouds)) {
		GpuProfileScope gpu(cloudsTimer, Device);
		Effects.VolumetricClouds->RenderClouds(Device, RenderTarget, TheTextureManager->RenderedSurface, SourceSurface);
	}
}

void ShaderManager::PreStep_AmbientLightTakeover(ChainContext& ctx) {
	// UNOFFICIAL AmbientLight (AmbientLight.h): AO and bounce light in one pass. While it renders it replaces AmbientOcclusion and
	// BounceLight: both are switched off for the rest of this call (and back as they were when it returns), so every path below
	// (the merged shadow + AO apply, the bounce folded into the specular) sees them off.
	const bool ambientLight = wouldRender(Effects.AmbientLight);
	ctx.aoGuard.effect = ambientLight ? Effects.AmbientOcclusion : nullptr;	// (was the local EnabledGuard aoGuard: ChainContext restores it when the call returns)
	ctx.aoGuard.was = Effects.AmbientOcclusion->Enabled;
	ctx.bounceGuard.effect = ambientLight ? Effects.BounceLight : nullptr;	// (was the local EnabledGuard bounceGuard)
	ctx.bounceGuard.was = Effects.BounceLight->Enabled;
	if (ambientLight) Effects.AmbientOcclusion->Enabled = Effects.BounceLight->Enabled = false;
	ctx.ambientLight = ambientLight;
}

void ShaderManager::PreStep_CompositePlan(ChainContext& ctx) {
	const bool ambientLight = ctx.ambientLight;
	// Composite apply: the AO combine is a per-pixel operation on the scene, applied just before fog. When no effect that normally
	// runs between them would render this frame, the fog reconstruct applies it in the same pass (same maths), saving a
	// full-resolution read/write pass of the HDR frame. (Native D3D9 fork, 2026-11-27: the sun shadow and the interior darkening it
	// also applied were removed with the shadows.)
	AmbientOcclusionEffect* AO = Effects.AmbientOcclusion;
	VolumetricFogEffect* Fog = Effects.VolumetricFog;
	const bool aoApplies = wouldRender(AO);
	const bool effectsBetween = wouldRender(Effects.SnowAccumulation) || wouldRender(Effects.WetWorld) ||
		wouldRender(Effects.Specular) || wouldRender(Effects.Underwater) ||
		wouldRender(Effects.BounceLight) || wouldRender(Effects.Reflections) || ambientLight; // must see the scene with its AO applied
	bool composite = aoApplies && !effectsBetween && Fog->CanComposite(AO->NextResultSurface());
	AO->deferredReady = false;
	AO->skyReady = false;	// UNOFFICIAL Skylighting v2: set again by this frame's AO render
	if (GameState.isExterior) {	// UNOFFICIAL 2026-10-23 FlickerWatch (test only)
		if (GameState.isCellChanged) FlickerWatch::Flags |= FlickerWatch::kCellChanged;
		FlickerWatch::Hour = ShaderConst.GameTime.y;
		FlickerWatch::SunZ = Ortho->Constants.SmoothedSunDir.z;
	}
	ctx.AO = AO;
	ctx.Fog = Fog;
	ctx.aoApplies = aoApplies;
	ctx.composite = composite;
}

void ShaderManager::PreStep_CoverMapUpdate(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	// UNOFFICIAL 2026-10-27 Persistent wetness and snow (CoverMap.h): the cover map's update (its own targets), before its readers
	// SnowAccumulation and WetWorld; then they draw with its technique while it holds data. Both settings off: nothing here runs.
	if (TheCoverMap && (TheCoverMap->Settings.wet || TheCoverMap->Settings.snow)) {
		static GpuTimer coverMapTimer("Cover map update");
		GpuProfileScope gpu(coverMapTimer, Device);
		TheCoverMap->RenderUpdate(Device, RenderTarget);
	}
}

void ShaderManager::PreStep_SnowAccumulation(ChainContext& ctx) {
	static GpuTimer snowAccumulationTimer("Snow accumulation");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		GpuProfileScope gpu(snowAccumulationTimer, Device);
		// UNOFFICIAL 2026-10-28 CapturedNormals: a frame already upscaled to the screen before the effects (RenderScale with LowResEffects
		// off) no longer matches the normals drawn at the internal resolution: the readers keep the depth-rebuilt normal then. (With
		// LowResEffects on the effects run in the drawn rect before the upscale, as the normals were drawn: they match.)
		if (TAAEffect::UpscaledBeforeEffects()) CapturedNormals::Data.x = 0.0f;
		// UNOFFICIAL 2026-10-28: the frame's jitter in an FSR / DLSS LowResEffects frame (0 otherwise): snow builds its world positions along
		// the jittered pixel's own ray (SnowAccumulation.fx.hlsl SnowRay), as the clouds' composite reads at it.
		{
			const D3DXVECTOR2 jitterUV = Effects.TAA && Effects.SnowAccumulation->FollowJitter ? Effects.TAA->LowResJitterUV() : D3DXVECTOR2(0.0f, 0.0f);
			Effects.SnowAccumulation->Extra.z = jitterUV.x;
			Effects.SnowAccumulation->Extra.w = jitterUV.y;
		}
		{
			Effects.SnowAccumulation->Render(Device, RenderTarget, TheTextureManager->RenderedSurface,
				Effects.SnowAccumulation->Technique(TheCoverMap ? TheCoverMap->SnowTechnique(Effects.SnowAccumulation) : 0), false, SourceSurface);	// UNOFFICIAL 2026-10-28 Look
			PixelInspector::AfterFrame(Effects.SnowAccumulation);
		}
	}
}

void ShaderManager::PreStep_AmbientOcclusion(ChainContext& ctx) {
	static GpuTimer aoTimer("Ambient occlusion");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	AmbientOcclusionEffect* AO = ctx.AO;
	VolumetricFogEffect* Fog = ctx.Fog;
	const bool aoApplies = ctx.aoApplies;
	bool& composite = ctx.composite;	// (written by the AO step: the composite falls back)
	{
		GpuProfileScope gpu(aoTimer, Device);
		AO->deferCombine = composite && aoApplies;
		{ AO->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(AO); }
		AO->deferCombine = false;
		if (composite && aoApplies && !AO->deferredReady) {
			// Dedicated AO was unavailable or failed. Restore the original order before
			// its legacy path reads the scene for luminance-dependent AO strength.
			composite = false;
			{ AO->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(AO); }
		}
	}
}

void ShaderManager::PreStep_SpecularBouncePlan(ChainContext& ctx) {
	// UNOFFICIAL: the bounce light's full-resolution combine goes into the specular's, one pass for both, when nothing renders
	// between them (the wet world and the flashlight read and change the image there).
	const bool specularRenders = wouldRender(Effects.Specular) && Effects.Specular->Textures.LightSurface;
	// (Not with the bounce light's NeonSpill on: its own combine has the spill's debug views and street smoothing.)
	const bool bounceIntoSpecular = specularRenders && wouldRender(Effects.BounceLight) && !wouldRender(Effects.WetWorld) &&
		Effects.Specular->CanTakeBounce() && !Effects.BounceLight->SpillOn() &&
		!Effects.BounceLight->HardEdgesOn();
	ctx.specularRenders = specularRenders;
	ctx.bounceIntoSpecular = bounceIntoSpecular;
}

void ShaderManager::PreStep_AmbientLight(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	const bool ambientLight = ctx.ambientLight;
	AmbientOcclusionEffect* AO = ctx.AO;
	if (ambientLight) {
		// UNOFFICIAL: AO and bounce light in one pass, where the bounce light ran.
		static GpuTimer ambientLightTimer("Ambient light (AO + bounce)");
		GpuProfileScope gpu(ambientLightTimer, Device);
		// UNOFFICIAL 2026-10-20 (skyamb) Skylighting (AmbientOcclusion.h): the AO's sky pass first, at AmbientLight's half resolution;
		// AmbientLight's Apply takes its factor.
		// UNOFFICIAL 2026-10-21 (alrocks): AmbientLight's Prepare and its normal smoothing first, so the sky test reads the smoothed normal.
		Effects.AmbientLight->RenderPrepare(Device);
		if (AmbientOcclusionEffect::SkyV2Active() && AO->Effect) {
			AO->lastLowRes = false;
			AO->RenderSkyVisibility(Device, Effects.AmbientLight->SmoothedNormals());
			Device->SetRenderTarget(0, RenderTarget);
		}
		{ Effects.AmbientLight->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.AmbientLight); }
	}
}

void ShaderManager::PreStep_LitProbes(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	if (FlickerWatch::Forced && GameState.isExterior) {	// (2026-10-25) test only: after the AO / AmbientLight step
		FlickerWatch::OnProbe(FlickerWatch::Lit, Device, TheTextureManager->RenderedSurface);
		Device->SetRenderTarget(0, RenderTarget);
	}
#if NVR_TEST_TOOLS
	SettingShots::CaptureStage(Device, TheTextureManager->RenderedSurface);	// UNOFFICIAL, test only: 'stage' shots (ambfix 2026-10-18)
#endif
}

void ShaderManager::PreStep_BounceLight(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	const bool bounceIntoSpecular = ctx.bounceIntoSpecular;
	Effects.BounceLight->deferredReady = false;
	if (Effects.BounceLight->Enabled) {
		// UNOFFICIAL, optional: one bounce of screen-space indirect light, on the shadowed and AO'd scene.
		static GpuTimer bounceLightTimer("Bounce light");
		GpuProfileScope gpu(bounceLightTimer, Device);
		Effects.BounceLight->deferCombine = bounceIntoSpecular;
		{ Effects.BounceLight->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.BounceLight); }
		Effects.BounceLight->deferCombine = false;
	}
}

void ShaderManager::PreStep_WetFlashlightSpecularUnderwater(ChainContext& ctx) {
	static GpuTimer materialEffectsTimer("Wet + light materials");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	const bool specularRenders = ctx.specularRenders;
	{
		GpuProfileScope gpu(materialEffectsTimer, Device);
		// UNOFFICIAL 2026-11-04 Wetness Effects' reflections (after the shadows, AO and bounce light, so what wet surfaces reflect is
		// shaded as it is seen), and the wetness the HUD raindrops read next frame (as Physically-Based-Reloaded).
		{	// (2026-11-18 DeferredBumpedNormals: its normal-mapped normal on stage 4, cleared after)
			Effects.WetnessReflections->BindShadingNormals(Device);
			Effects.WetnessReflections->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface);
			Effects.WetnessReflections->ClearPassTextures();
			PixelInspector::AfterFrame(Effects.WetnessReflections);
		}
		Effects.HudRaindrops->UpdateWetness(Device);
		Device->SetRenderTarget(0, RenderTarget);
		// UNOFFICIAL 2026-11-04 Wetness Effects ([Shaders.WetnessEffects.Status], restart): the surface shaders make the world wet in its
		// place, so WetWorld's screen pass is not drawn. Its rain tracking (UpdateConstants) still runs: the persistent wet cover, PBR's
		// rain and the heat haze read it.
		if (!(Shaders.Wetness && Shaders.Wetness->Enabled)) {
			Effects.WetWorld->BindShadingNormals(Device);	// (2026-11-18 DeferredBumpedNormals: stage 15, cleared after)
			Effects.WetWorld->Render(Device, RenderTarget, TheTextureManager->RenderedSurface,
				TheCoverMap ? TheCoverMap->WetTechnique(Effects.WetWorld, Effects.WetWorld->MainTechnique()) : Effects.WetWorld->MainTechnique(), false, SourceSurface);
			Effects.WetWorld->ClearPassTextures();
			PixelInspector::AfterFrame(Effects.WetWorld);
		}
		// (2026-11-04: the flashlight and its beam shaft were drawn here; the flashlight is the deferred light now, core/FlashlightDeferred.h)
		// Specular's two quarter-resolution steps (the blocks' normals, then the light they reflect) into its own buffers,
		// then its main technique adds that to the image in the chain.
		if (specularRenders) {
			RenderEffectToRT(Effects.Specular->Textures.NormalsSurface, Effects.Specular, false, 1);
			Effects.Specular->BindExtras(Device, true);	// UNOFFICIAL 2026-10-19: sky visibility + SunFar for the light step
			RenderEffectToRT(Effects.Specular->Textures.LightSurface, Effects.Specular, false, 2);
			Effects.Specular->BindExtras(Device, false);
			Device->SetRenderTarget(0, RenderTarget);
		}
		bool specularDone = false;
		if (Effects.BounceLight->deferredReady) {
			static GpuTimer mergedCombineTimer("  Bounce + specular combine (merged)");
			{
				GpuProfileScope gpuMerged(mergedCombineTimer, Device);
				specularDone = Effects.Specular->RenderWithBounce(Device, RenderTarget, TheTextureManager->RenderedSurface,
					Effects.BounceLight->deferredTexture, Effects.BounceLight->Constants.Data, Effects.BounceLight->deferredLayout);
			}
			if (!specularDone) {
				// The two as before, in their order: the bounce light's combine (alone, from its result), then the specular.
				Effects.BounceLight->combineOnly = true;
				{ Effects.BounceLight->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.BounceLight); }
				Effects.BounceLight->combineOnly = false;
			}
			Effects.BounceLight->deferredReady = false;
		}
		if (!specularDone) { Effects.Specular->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Specular); }
		{ Effects.Underwater->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Underwater); }
	}
}

void ShaderManager::PreStep_SpillSelfTest(ChainContext& ctx) {
#if NVR_TEST_TOOLS
	EffectSelfTest::Capture(EffectSelfTest::AfterSpill, TheTextureManager->RenderedSurface);	// UNOFFICIAL, diagnostic: NeonSpillSelfTest
#endif
}

void ShaderManager::PreStep_Reflections(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		// UNOFFICIAL: screen-space reflections on the ground, of the scene with every light, shadow and highlight on it,
		// before the fog (which then hazes the reflection with the surface). Half-resolution passes into the effect's own
		// buffers, then its composite in the chain.
		static GpuTimer reflectionsTimer("Reflections (SSR)");
		GpuProfileScope gpu(reflectionsTimer, Device);
		if (wouldRender(Effects.Reflections)) {
			Effects.Reflections->RenderBuffers(Device);
			Device->SetRenderTarget(0, RenderTarget);
			Effects.Reflections->BindMaterial();	// UNOFFICIAL 2026-10-20 MaterialAware (stage 15; nothing without it)
			{ Effects.Reflections->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Reflections); }
			Effects.Reflections->ClearPassTextures();
		}
		else if (Effects.Reflections->CubeStandaloneRunnable()) {
			// No floor reflects (or floor SSR is off), but metal and the env maps read the surroundings cube: keep it up.
			Effects.Reflections->RenderCubeOnly(Device);
			Device->SetRenderTarget(0, RenderTarget);
		}
	}
}

void ShaderManager::PreStep_VolumetricLightGrid(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	VolumetricFogEffect* Fog = ctx.Fog;
	// UNOFFICIAL 2026-10-14 froxel grid ([Shaders.VolumetricLight.Main] Froxels): the volumetric light's grid is built before
	// the fog, which reads it (its sunlight shaded along the view) and does the volumetric light's composite in its own last
	// pass; the volumetric light below then only draws its composite if the fog could not.
	const bool lightGrid = Effects.VolumetricLight->CompositeTechnique() == 8 && wouldRender(Effects.VolumetricLight);
	if (lightGrid) {
		Effects.VolumetricLight->RenderBuffers(Device);
		Device->SetRenderTarget(0, RenderTarget);
	}
	Fog->gridTexture = lightGrid ? Effects.VolumetricLight->Textures.GridTexture : nullptr;
	Fog->gridApplied = false;
	ctx.lightGrid = lightGrid;
}

void ShaderManager::PreStep_VolumetricFog(ChainContext& ctx) {
	static GpuTimer fogTimer("Volumetric fog");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	AmbientOcclusionEffect* AO = ctx.AO;
	VolumetricFogEffect* Fog = ctx.Fog;
	bool& composite = ctx.composite;	// (written by the AO step: the composite falls back)
	{
		GpuProfileScope gpu(fogTimer, Device);
		Fog->compositeAO = composite && AO->deferredReady;
		Fog->compositeAOTexture = AO->ResultTexture();
		Fog->compositeSkyTexture = Fog->compositeAO ? AO->SkyTexture() : nullptr;	// UNOFFICIAL Skylighting v2 (null unless on)
		Fog->compositeApplied = false;
		{ Fog->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Fog); }
		Fog->compositeSkyTexture = nullptr;
		const bool applied = Fog->compositeApplied;
		Fog->compositeAO = Fog->compositeApplied = false;
		if (composite && !applied) {
			// Failed composite fog leaves the scene untouched. Restore AO -> fog.
			if (AO->deferredReady) {
				AO->combineOnly = true;
				{ AO->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(AO); }
				AO->combineOnly = false;
			}
			{ Fog->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Fog); }
		}
		AO->deferredReady = false;
	}
}

void ShaderManager::PreStep_VolumetricLight(ChainContext& ctx) {
	static GpuTimer volumetricLightTimer("Volumetric light");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	VolumetricFogEffect* Fog = ctx.Fog;
	const bool lightGrid = ctx.lightGrid;
	{
		// UNOFFICIAL: volumetric sun light, after the fog (it darkens the fog's evenly lit air where the sun is shaded).
		// The half-resolution march, history and blur into the effect's own buffers, then the composite in the chain.
		GpuProfileScope gpu(volumetricLightTimer, Device);
		if (lightGrid) {
			if (!Fog->gridApplied)
				{ Effects.VolumetricLight->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 8, false, SourceSurface); PixelInspector::AfterFrame(Effects.VolumetricLight); }
		}
		else if (wouldRender(Effects.VolumetricLight)) {
			Effects.VolumetricLight->RenderBuffers(Device);
			Device->SetRenderTarget(0, RenderTarget);
			// UNOFFICIAL 2026-11-01 the report burst's VL stages (core/Diagnostics.cpp): the frame right before and after the composite
			if (Diagnostics::VLCapturing) Effects.VolumetricLight->ReportComposite(Device, false);
			{ Effects.VolumetricLight->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, Effects.VolumetricLight->CompositeTechnique(), false, SourceSurface); PixelInspector::AfterFrame(Effects.VolumetricLight); }
			if (Diagnostics::VLCapturing) Effects.VolumetricLight->ReportComposite(Device, true);
		}
		Fog->gridTexture = nullptr;
	}
	DistantLandProto::Render(Device, RenderTarget);
}

void ShaderManager::PreStep_DustMotes(ChainContext& ctx) {
#if !NVR_SHELVED_OUT	// UNOFFICIAL 2026-11-16 ShelvedEffects.h: release builds have no DustMotes (and no step row below)
	static GpuTimer dustMotesTimer("Dust motes");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	{
		// UNOFFICIAL 2026-11-03: dust specks in the lit air (effects/DustMotes), after the fog and the sun shafts so they sit in front
		// of the lit air, before the exposure and bloom. Half-resolution pass into its own buffer, then added to the current image in
		// place (no copy). ctx.lightGrid: the shafts' froxel grid was built this frame (the sun's lit air, read when SunShare > 0).
		GpuProfileScope gpu(dustMotesTimer, Device);
		Effects.DustMotes->RenderFrame(Device, RenderTarget, ctx.lightGrid);
	}
#endif
}

void ShaderManager::PreStep_Sandstorm(ChainContext& ctx) {
	static GpuTimer sandstormTimer("Sandstorm");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		// UNOFFICIAL (from Physically-Based-Reloaded, Balebandro / Alejandro Martinez; ported again 2026-10-18, sandport): dust
		// storms, after the fog (which it thickens into dust), in HDR before the god rays, exposure and bloom, so the sun shafts shine
		// through and the dust is lit and blooms with the scene. Nothing is drawn outside a storm (SandstormEffect::ShouldRender).
		GpuProfileScope gpu(sandstormTimer, Device);
		// UNOFFICIAL 2026-10-18 (sandfast): FastPath (the default) draws the dust grid and the half-resolution streaks and glow into
		// the effect's own buffers, then its composite (technique 5) in the chain; otherwise the full-resolution original (technique 0).
		if (wouldRender(Effects.Sandstorm) && Effects.Sandstorm->UseFastPath()) {
			Effects.Sandstorm->RenderBuffers(Device);
			Device->SetRenderTarget(0, RenderTarget);
			{ Effects.Sandstorm->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 5, false, SourceSurface); PixelInspector::AfterFrame(Effects.Sandstorm); }
		}
		else { Effects.Sandstorm->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Sandstorm); }
	}
}

void ShaderManager::PreStep_GodRays(ChainContext& ctx) {
	static GpuTimer godRaysTimer("God rays");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		GpuProfileScope gpu(godRaysTimer, Device);
		{ Effects.GodRays->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, true, SourceSurface); PixelInspector::AfterFrame(Effects.GodRays); }
	}
}

// UNOFFICIAL 2026-11-13 (modern lighting): the sun's lens glare, one pass into the current image (effects/SunGlare).
void ShaderManager::PreStep_SunGlare(ChainContext& ctx) {
	static GpuTimer sunGlareTimer("Sun glare");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	if (!Effects.SunGlare) return;
	{
		GpuProfileScope gpu(sunGlareTimer, Device);
		{ Effects.SunGlare->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, true, SourceSurface); PixelInspector::AfterFrame(Effects.SunGlare); }
	}
}

void ShaderManager::PreStep_RayReconstruction(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	// UNOFFICIAL 2026-10-30 the DLSS Ray Reconstruction point ([Shaders.TAA.DLSS] RayReconstruction, off by default; effects/TAAFSR.cpp,
	// docs/next/FORK2-DLSS-RR.md): every RT composite is in the picture now, and the fog, the volumetric light, the sandstorm and the god
	// rays (drawn with this frame's jittered depth: RR resolves them with the rest); nothing of exposure, bloom, lens and LUT yet. DLSS-D
	// denoises and anti-aliases it here, and TAA's resolve after the tonemap skips the frame. Off, or whenever it cannot run this frame
	// (logged once): nothing happens.
	if (Effects.TAA) {
		if (!Effects.TAA->RayReconstruct(Device, RenderTarget)) {
			if (Effects.TAA->PreTonemapNativeAA(Device, RenderTarget))
				PixelInspector::AfterFrame(Effects.TAA);
		}
	}
}

void ShaderManager::PreStep_LumaExposureBloom(ChainContext& ctx) {
	static GpuTimer hdrTimer("Luma + exposure + bloom");
	static GpuTimer avgLumaTimer("  Average luma");
	static GpuTimer exposureTimer("  Exposure");
	static GpuTimer bloomTimer("  Bloom buffers");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		GpuProfileScope gpu(hdrTimer, Device);
		// calculate average luma for use by shaders
		if (avglumaRequired) {
			GpuProfileScope gpuLuma(avgLumaTimer, Device);
			// UNOFFICIAL 2026-10-23 (NVR DXVK): the compute version when AvgLumaCompute is on and the NVR DXVK extension is
			// present (effects\AvgLuma.cpp); otherwise, and when it fails, the D3D9 pass as before.
			// UNOFFICIAL GT7 adaptation ([Shaders.Exposure.Main] Mode 1): technique 1 of AvgLuma.fx keeps a different state in the 1x1 texel
			// (log2 adaptation levels and a colour temperature); it is cleared when the mode changes so neither technique reads the other's.
			static int lumaMode = -1;
			const int exposureMode = Effects.Exposure ? Effects.Exposure->Settings.Mode : 0;
			if (exposureMode != lumaMode) {
				if (Effects.AvgLuma->Textures.AvgLumaSurface) Device->ColorFill(Effects.AvgLuma->Textures.AvgLumaSurface, NULL, D3DCOLOR_ARGB(0, 0, 0, 0));
				lumaMode = exposureMode;
			}
			const bool computed = Effects.AvgLuma->RenderCompute(Device);
			if (!computed) {
				RenderEffectToRT(Effects.AvgLuma->Textures.AvgLumaSurface, Effects.AvgLuma, NULL, Effects.Exposure ? Effects.Exposure->Technique() : 0);
				Device->SetRenderTarget(0, RenderTarget); 	// restore device used for effects
			}
			Effects.AvgLuma->CheckCompute(Device, !computed && TheSettingManager->SettingsMain.Main.AvgLumaComputeCheck > 0 && exposureMode == 0);	// test tool, off by default
		}
		{
			GpuProfileScope gpuExposure(exposureTimer, Device);
			// UNOFFICIAL (postchain): with MaxBrightness 0 (the Night default) the pass returns delinearize(linearize(c)), which is c
			// again at the buffer's precision (c is a half float; the round trip's 1e-6 error rounds back to it): a full-screen
			// read and write for nothing. Skipped, the image is left where it is (no chain commit).
			// (UNOFFICIAL GT7 adaptation, Mode 1: its technique 1; skipped only with both its strengths at 0, Exposure::IsIdentity.)
			if (!(TheSettingManager->SettingsMain.Main.SkipIdentityExposure && Effects.Exposure->IsIdentity()))
				{ Effects.Exposure->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, Effects.Exposure->Technique(), false, SourceSurface); PixelInspector::AfterFrame(Effects.Exposure); }
		}
		{
			// 2026-11-04 local exposure (effects/LocalExposure, off by default): each neighbourhood's brightness, measured on the
			// exposed image the tone mapper gets, into its 1/16 buffer (the tone mapper reads it; the image itself is not changed).
			static GpuTimer localExposureTimer("  Local exposure");
			GpuProfileScope gpuLocal(localExposureTimer, Device);
			Effects.LocalExposure->RenderFrame(Device, RenderTarget);
		}
		{
			GpuProfileScope gpuBloom(bloomTimer, Device);
			Effects.Bloom->RenderBloomBuffer(RenderTarget);
		}
	}
}

void ShaderManager::PreStep_LensAndPreTonemapLUT(ChainContext& ctx) {
	static GpuTimer preColorTimer("Pre-tonemap lens + LUT");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		GpuProfileScope gpu(preColorTimer, Device);
		{ Effects.Lens->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Lens); }
		if (Effects.LUT->Settings.PreTonemapping)
			{ Effects.LUT->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.LUT); }
	}
}

// ---------------------------------------------------------------------------------------------------------------------------
// Post-tonemap steps (were RenderEffects' body)
// ---------------------------------------------------------------------------------------------------------------------------

void ShaderManager::PostStep_FrameQuad(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	Device->SetStreamSource(0, FrameVertex, 0, sizeof(FrameVS));
	Device->SetFVF(FrameFVF);

	// prepare device for effects
	Device->SetRenderTarget(0, RenderTarget);
}

void ShaderManager::PostStep_ChainBegin(ChainContext& ctx) {
	static GpuTimer postCopyTimer("Post-tonemap copies");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* RenderedSurface = ctx.RenderedSurface;
	// copy the source render target to both the rendered and source textures (rendered gets updated after every pass, source once per effect)
	{
		GpuProfileScope gpu(postCopyTimer, Device);
		if (!Chain.Begin(RenderTarget))
			Device->StretchRect(RenderTarget, NULL, RenderedSurface, NULL, D3DTEXF_NONE);
	}
	ctx.chainGuard.armed = true;	// (was the local ChainGuard here: ChainContext ends the chain when RenderEffects returns)
}

void ShaderManager::PostStep_TonemapProbes(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	// UNOFFICIAL 2026-10-26 pixel inspector: the picture out of the tonemapper, before NVR's post effects.
	PixelInspector::CaptureIf("Tonemapped (before the post effects)", TheTextureManager->RenderedSurface);
	Diagnostics::StageMark(Diagnostics::TonemapMarkName, TheTextureManager->RenderedSurface);	// UNOFFICIAL 2026-11-01 stage probe (the chain re-bases here)
	// UNOFFICIAL: the clipping view's modes 2 and 3 compare with the picture as it arrives here, straight out of the tonemapper.
	Effects.Debug->CaptureClipStart(Device, RenderTarget);
}

void ShaderManager::PostStep_FusedPassPlan(ChainContext& ctx) {
	// UNOFFICIAL 2026-10-14: neighbouring per-pixel passes in one. Coloring then the LUT (Coloring.fx.hlsl's ColoringLUT), and Cinema
	// then the sky dither (Cinema.fx.hlsl's CinemaSkyDither) when nothing renders between them (image adjust idle, no body camera).
	// Same maths; the colour is just not rounded to the buffer's precision in between.
	const bool colorLUT = renders(Effects.Coloring) && !Effects.LUT->Settings.PreTonemapping && renders(Effects.LUT) &&
		Effects.Coloring->Effect->GetTechniqueByName("ColoringLUT");
	const bool cinemaDither = renders(Effects.Cinema) && renders(Effects.SkyDither) && !renders(Effects.ImageAdjust) &&
		!renders(Effects.Bodycam) && !renders(Effects.Dream) && Effects.Cinema->Effect->GetTechniqueByName("CinemaSkyDither");
	ctx.colorLUT = colorLUT;
	ctx.cinemaDither = cinemaDither;
}

void ShaderManager::PostStep_FinalEffect(ChainContext& ctx) {
	const bool colorLUT = ctx.colorLUT;
	const bool cinemaDither = ctx.cinemaDither;
	// Name the effect that will render last so its final pass writes the game target directly and
	// the chain ends without a copy (FrameChain::SetFinalEffect). Same order as the calls below; the
	// tests are the ones EffectRecord::Render applies. A wrong guess is repaired in FrameChain::Owns.
	{
		EffectRecord* const order[] = {
			Effects.Rain, Effects.Snow, Effects.BloomLegacy, Effects.HeatHaze, Effects.VolumetricSmoke, Effects.BarrelHaze, Effects.Coloring, Effects.LUT, Effects.DepthOfField,
			Effects.MotionBlur, Effects.WaterLens, Effects.LowHF, Effects.DitherBuster,
			Effects.SMAA, Effects.FXAA, Effects.Sharpening, Effects.Cinema, Effects.ImageAdjust, Effects.Bodycam, Effects.Dream, Effects.SkyDither, Effects.Debug,
			TheCoverMap };	// UNOFFICIAL 2026-10-27: the cover map's debug view (PersistentDebugView), last
		EffectRecord* last = nullptr;
		for (EffectRecord* effect : order)
			if (effect && effect->Enabled && effect->Effect && effect->ShouldRender() &&
				!(colorLUT && effect == Effects.LUT) && !(cinemaDither && effect == Effects.SkyDither)) last = effect;
		if (Effects.Debug->ClipViewActive()) last = Effects.Debug; // UNOFFICIAL: the clipping view draws after everything
		Chain.SetFinalEffect(last);
	}
}

void ShaderManager::PostStep_TAA(ChainContext& ctx) {
	static GpuTimer taaTimer("TAA");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	// UNOFFICIAL TAA (upstream #78, via Physically-Based-Reloaded; off by default) first: after tonemapping, so it resolves
	// LDR values that cannot ghost as HDR highlights do, and ahead of everything below. Rain and snow are particles with no
	// depth of their own to reproject by, DoF and motion blur want the stable image as input, and the lens effects and
	// cinema overlay are fixed to the screen. TAAEffect::Render manages its own targets and syncs the frame chain first.
	{
		GpuProfileScope gpu(taaTimer, Device);
		{ Effects.TAA->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.TAA); }
	}
}

void ShaderManager::PostStep_WeatherAndLegacyBloom(ChainContext& ctx) {
	static GpuTimer weatherTimer("Weather + legacy bloom");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		GpuProfileScope gpu(weatherTimer, Device);
		{ Effects.Rain->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Rain); }
		{ Effects.Snow->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, Effects.Snow->Technique(), false, SourceSurface); PixelInspector::AfterFrame(Effects.Snow); }
		// UNOFFICIAL 2026-10-26: GPU-simulated rain / snow drops (off by default; needs NVR DXVK 1.5-particles, nothing without it)
		{
			static GpuTimer gpuParticlesTimer("GPU particles (sim + draw)");
			GpuProfileScope gpuParticles(gpuParticlesTimer, Device);
			GpuParticles::Render(Device, RenderTarget);
		}
		{ Effects.BloomLegacy->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.BloomLegacy); }
	}
}

void ShaderManager::PostStep_HeatHaze(ChainContext& ctx) {
	static GpuTimer heatHazeTimer("Heat haze");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		// UNOFFICIAL (from Physically-Based-Reloaded): distant ground shimmering on hot afternoons. Before the gun smoke,
		// so the smoke near the camera is not pulled into the shimmer of what is behind it.
		GpuProfileScope gpu(heatHazeTimer, Device);
		{ Effects.HeatHaze->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.HeatHaze); }
	}
}

void ShaderManager::PostStep_VolumetricSmoke(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	// GunFX: volumetric smoke first, then the heat haze distorts the result.
	{ Effects.VolumetricSmoke->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, nullptr); PixelInspector::AfterFrame(Effects.VolumetricSmoke); }
}

void ShaderManager::PostStep_BarrelHaze(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	{ Effects.BarrelHaze->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, nullptr); PixelInspector::AfterFrame(Effects.BarrelHaze); }
}

void ShaderManager::PostStep_ColoringLUT(ChainContext& ctx) {
	static GpuTimer colorTimer("Coloring + LUT");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	const bool colorLUT = ctx.colorLUT;
	// screenspace coloring/blurring effects get rendered last
	{
		GpuProfileScope gpu(colorTimer, Device);
		{ Effects.Coloring->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, colorLUT ? 1 : 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Coloring); }
		if (!Effects.LUT->Settings.PreTonemapping && !colorLUT)
			{ Effects.LUT->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.LUT); }
	}
}

void ShaderManager::PostStep_DepthOfField(ChainContext& ctx) {
	static GpuTimer dofTimer("Depth of field");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		GpuProfileScope gpu(dofTimer, Device);
		// Distant blur does not need the six-pass autofocus/bokeh pipeline.
		const UINT technique = !Effects.DepthOfField->Constants.Enabled && Effects.DepthOfField->Constants.Blur.x ? 1 : 0;
		// The distant-only technique reads TESR_RenderedBuffer and never TESR_SourceBuffer, so it
		// skips the full-resolution copy the full pipeline needs.
		{ Effects.DepthOfField->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, technique, false, technique == 1 ? nullptr : SourceSurface); PixelInspector::AfterFrame(Effects.DepthOfField); }
	}
}

void ShaderManager::PostStep_MotionBlur(ChainContext& ctx) {
	static GpuTimer motionBlurTimer("Motion blur");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		GpuProfileScope gpu(motionBlurTimer, Device);
		{ Effects.MotionBlur->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.MotionBlur); }
	}
}

void ShaderManager::PostStep_LensOverlays(ChainContext& ctx) {
	static GpuTimer lensTimer("Lens overlays");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	// lens effects
	{
		GpuProfileScope gpu(lensTimer, Device);
		{ Effects.WaterLens->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.WaterLens); }
		{ Effects.LowHF->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.LowHF); }
	}
}

void ShaderManager::PostStep_DitherBuster(ChainContext& ctx) {
	static GpuTimer ditherTimer("Dither buster");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		GpuProfileScope gpu(ditherTimer, Device);
		{ Effects.DitherBuster->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, Effects.DitherBuster->TechniqueIndex(), false, SourceSurface); PixelInspector::AfterFrame(Effects.DitherBuster); }
	}
}

void ShaderManager::PostStep_SMAA(ChainContext& ctx) {
	static GpuTimer smaaTimer("SMAA");
	// UNOFFICIAL 2026-11-12 [Shaders.SMAA.Main] WithTAA (off): TAA is on by default now (FSR 3.1 at native size under the DXVK build, its own
	// resolve on plain Direct3D 9). SMAA stays enabled as the fallback and stands aside while TAA runs: one anti-aliasing at a time.
	if (Effects.TAA && Effects.TAA->Enabled) {
		SettingManager::Configuration::ConfigNode node;
		if (!(TheSettingManager->Config.FillNode(&node, "Shaders.SMAA.Main", "WithTAA") && node.BoolValue)) return;
	}
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		GpuProfileScope gpu(smaaTimer, Device);
		{ Effects.SMAA->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.SMAA); }
	}
}

void ShaderManager::PostStep_FXAA(ChainContext& ctx) {
	static GpuTimer fxaaTimer("FXAA");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		GpuProfileScope gpu(fxaaTimer, Device);
		{ Effects.FXAA->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.FXAA); }
	}
}

void ShaderManager::PostStep_Sharpening(ChainContext& ctx) {
	static GpuTimer sharpenTimer("Sharpening");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		GpuProfileScope gpu(sharpenTimer, Device);
		{ Effects.Sharpening->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Sharpening); }
	}
}

void ShaderManager::PostStep_Cinema(ChainContext& ctx) {
	static GpuTimer cinemaTimer("Cinema");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	const bool cinemaDither = ctx.cinemaDither;
	{
		GpuProfileScope gpu(cinemaTimer, Device);
		{ Effects.Cinema->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, cinemaDither ? 1 : 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Cinema); }
	}
}

void ShaderManager::PostStep_ImageAdjust(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	GpuTimer& imageAdjustTimer = *ctx.imageAdjustTimer;	// (one timer for two steps: declared in RenderEffects)
	{
		GpuProfileScope gpu(imageAdjustTimer, Device);
		{ Effects.ImageAdjust->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.ImageAdjust); }
	}
}

void ShaderManager::PostStep_Bodycam(ChainContext& ctx) {
	static GpuTimer bodycamTimer("Bodycam");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		// UNOFFICIAL, testbed: the body-camera look, on the finished picture (the sky dither still comes after it).
		GpuProfileScope gpu(bodycamTimer, Device);
		{ Effects.Bodycam->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Bodycam); }
	}
}

void ShaderManager::PostStep_Dream(ChainContext& ctx) {
	static GpuTimer dreamTimer("Dream");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	{
		// The "fun" trip look (src/effects/Dream, off by default), on the finished picture after the body camera (the sky dither still
		// comes after it). Its own Render runs one or two passes (Dream.cpp).
		GpuProfileScope gpu(dreamTimer, Device);
		{ Effects.Dream->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Dream); }
	}
}

void ShaderManager::PostStep_SkyDither(ChainContext& ctx) {
	static GpuTimer skyDitherTimer("Sky dither");
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	const bool cinemaDither = ctx.cinemaDither;
	{
		// UNOFFICIAL: the last colour change before the 8-bit screen, so its noise breaks up the sky's bands exactly
		// where they form (anything after it, e.g. sharpening, would amplify the noise).
		GpuProfileScope gpu(skyDitherTimer, Device);
		if (!cinemaDither) { Effects.SkyDither->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.SkyDither); }
	}
}

void ShaderManager::PostStep_GBufferView(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	CapturedNormals::ViewRender(Device, RenderTarget);	// UNOFFICIAL 2026-11-14 [Main.Main.Quality] GBufferView (test only; nothing otherwise)
}

void ShaderManager::PostStep_Debug(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	GpuTimer& imageAdjustTimer = *ctx.imageAdjustTimer;	// (one timer for two steps: declared in RenderEffects)
	{
		GpuProfileScope gpu(imageAdjustTimer, Device);
		{ Effects.Debug->Render(Device, RenderTarget, TheTextureManager->RenderedSurface, 0, false, SourceSurface); PixelInspector::AfterFrame(Effects.Debug); }
		Effects.Debug->RenderClipView(Device, RenderTarget); // UNOFFICIAL: [Shaders.Debug.Main] ClipView
	}
}

void ShaderManager::PostStep_CoverMapDebug(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	IDirect3DSurface9* SourceSurface = ctx.SourceSurface;
	if (TheCoverMap) TheCoverMap->RenderDebug(Device, RenderTarget, SourceSurface);	// UNOFFICIAL 2026-10-27 (PersistentDebugView; does nothing when 0)
}

void ShaderManager::PostStep_FlickerWatch(ChainContext& ctx) {
	IDirect3DDevice9* Device = ctx.Device;
	IDirect3DSurface9* RenderTarget = ctx.RenderTarget;
	if (FlickerWatch::Forced)	// UNOFFICIAL 2026-10-23 test only (core\FlickerWatch.h): shot list 'flickerwatch' (2026-10-25)
		FlickerWatch::OnFrame(Device, RenderTarget, 0.06f);	// (the old [Shaders.ShadowsExteriors.TerrainShadows] FlickerThreshold default)
	else FlickerWatch::Flags = 0;
}

// ---------------------------------------------------------------------------------------------------------------------------
// The order: one table per stage. A new effect is a step function above plus a line here.
// ---------------------------------------------------------------------------------------------------------------------------

static const EffectChain::Step PreTonemapSteps[] = {
	{ "FrameQuad", EffectChain::PreTonemap, &ShaderManager::PreStep_FrameQuad },
	{ "SceneInProbes", EffectChain::PreTonemap, &ShaderManager::PreStep_SceneInProbes },
	{ "DepthAndNormals", EffectChain::PreTonemap, &ShaderManager::PreStep_DepthAndNormals },
	{ "ObjectMotion", EffectChain::PreTonemap, &ShaderManager::PreStep_ObjectMotion },
	{ "DepthNormalProbes", EffectChain::PreTonemap, &ShaderManager::PreStep_DepthNormalProbes },
	{ "OrthoProbe", EffectChain::PreTonemap, &ShaderManager::PreStep_OrthoProbe },
	{ "BackDepth", EffectChain::PreTonemap, &ShaderManager::PreStep_BackDepth },
	{ "ChainBegin", EffectChain::PreTonemap, &ShaderManager::PreStep_ChainBegin },
	{ "MaterialCapture", EffectChain::PreTonemap, &ShaderManager::PreStep_MaterialCapture },
	{ "SkinScattering", EffectChain::PreTonemap, &ShaderManager::PreStep_SkinScattering },
	{ "SkyViewTable", EffectChain::PreTonemap, &ShaderManager::PreStep_SkyViewTable },
	{ "VolumetricClouds", EffectChain::PreTonemap, &ShaderManager::PreStep_VolumetricClouds },
	{ "AmbientLightTakeover", EffectChain::PreTonemap, &ShaderManager::PreStep_AmbientLightTakeover },
	{ "CompositePlan", EffectChain::PreTonemap, &ShaderManager::PreStep_CompositePlan },
	{ "CoverMapUpdate", EffectChain::PreTonemap, &ShaderManager::PreStep_CoverMapUpdate },
	{ "SnowAccumulation", EffectChain::PreTonemap, &ShaderManager::PreStep_SnowAccumulation },
	{ "AmbientOcclusion", EffectChain::PreTonemap, &ShaderManager::PreStep_AmbientOcclusion },
	{ "SpecularBouncePlan", EffectChain::PreTonemap, &ShaderManager::PreStep_SpecularBouncePlan },
	{ "AmbientLight", EffectChain::PreTonemap, &ShaderManager::PreStep_AmbientLight },
	{ "LitProbes", EffectChain::PreTonemap, &ShaderManager::PreStep_LitProbes },
	{ "BounceLight", EffectChain::PreTonemap, &ShaderManager::PreStep_BounceLight },
	{ "WetFlashlightSpecularUnderwater", EffectChain::PreTonemap, &ShaderManager::PreStep_WetFlashlightSpecularUnderwater },
	{ "SpillSelfTest", EffectChain::PreTonemap, &ShaderManager::PreStep_SpillSelfTest },
	{ "Reflections", EffectChain::PreTonemap, &ShaderManager::PreStep_Reflections },
	{ "VolumetricLightGrid", EffectChain::PreTonemap, &ShaderManager::PreStep_VolumetricLightGrid },
	{ "VolumetricFog", EffectChain::PreTonemap, &ShaderManager::PreStep_VolumetricFog },
	{ "VolumetricLight", EffectChain::PreTonemap, &ShaderManager::PreStep_VolumetricLight },
#if !NVR_SHELVED_OUT	// UNOFFICIAL 2026-11-16 ShelvedEffects.h
	{ "DustMotes", EffectChain::PreTonemap, &ShaderManager::PreStep_DustMotes },
#endif
	{ "Sandstorm", EffectChain::PreTonemap, &ShaderManager::PreStep_Sandstorm },
	{ "GodRays", EffectChain::PreTonemap, &ShaderManager::PreStep_GodRays },
	{ "SunGlare", EffectChain::PreTonemap, &ShaderManager::PreStep_SunGlare },
	{ "RayReconstruction", EffectChain::PreTonemap, &ShaderManager::PreStep_RayReconstruction },
	{ "LumaExposureBloom", EffectChain::PreTonemap, &ShaderManager::PreStep_LumaExposureBloom },
	{ "LensAndPreTonemapLUT", EffectChain::PreTonemap, &ShaderManager::PreStep_LensAndPreTonemapLUT },
};

static const EffectChain::Step PostTonemapSteps[] = {
	{ "FrameQuad", EffectChain::PostTonemap, &ShaderManager::PostStep_FrameQuad },
	{ "ChainBegin", EffectChain::PostTonemap, &ShaderManager::PostStep_ChainBegin },
	{ "TonemapProbes", EffectChain::PostTonemap, &ShaderManager::PostStep_TonemapProbes },
	{ "FusedPassPlan", EffectChain::PostTonemap, &ShaderManager::PostStep_FusedPassPlan },
	{ "FinalEffect", EffectChain::PostTonemap, &ShaderManager::PostStep_FinalEffect },
	{ "TAA", EffectChain::PostTonemap, &ShaderManager::PostStep_TAA },
	{ "WeatherAndLegacyBloom", EffectChain::PostTonemap, &ShaderManager::PostStep_WeatherAndLegacyBloom },
	{ "HeatHaze", EffectChain::PostTonemap, &ShaderManager::PostStep_HeatHaze },
	{ "VolumetricSmoke", EffectChain::PostTonemap, &ShaderManager::PostStep_VolumetricSmoke },
	{ "BarrelHaze", EffectChain::PostTonemap, &ShaderManager::PostStep_BarrelHaze },
	{ "ColoringLUT", EffectChain::PostTonemap, &ShaderManager::PostStep_ColoringLUT },
	{ "DepthOfField", EffectChain::PostTonemap, &ShaderManager::PostStep_DepthOfField },
	{ "MotionBlur", EffectChain::PostTonemap, &ShaderManager::PostStep_MotionBlur },
	{ "LensOverlays", EffectChain::PostTonemap, &ShaderManager::PostStep_LensOverlays },
	{ "DitherBuster", EffectChain::PostTonemap, &ShaderManager::PostStep_DitherBuster },
	{ "SMAA", EffectChain::PostTonemap, &ShaderManager::PostStep_SMAA },
	{ "FXAA", EffectChain::PostTonemap, &ShaderManager::PostStep_FXAA },
	{ "Sharpening", EffectChain::PostTonemap, &ShaderManager::PostStep_Sharpening },
	{ "Cinema", EffectChain::PostTonemap, &ShaderManager::PostStep_Cinema },
	{ "ImageAdjust", EffectChain::PostTonemap, &ShaderManager::PostStep_ImageAdjust },
	{ "Bodycam", EffectChain::PostTonemap, &ShaderManager::PostStep_Bodycam },
	{ "Dream", EffectChain::PostTonemap, &ShaderManager::PostStep_Dream },
	{ "SkyDither", EffectChain::PostTonemap, &ShaderManager::PostStep_SkyDither },
	{ "GBufferView", EffectChain::PostTonemap, &ShaderManager::PostStep_GBufferView },
	{ "Debug", EffectChain::PostTonemap, &ShaderManager::PostStep_Debug },
	{ "CoverMapDebug", EffectChain::PostTonemap, &ShaderManager::PostStep_CoverMapDebug },
	{ "FlickerWatch", EffectChain::PostTonemap, &ShaderManager::PostStep_FlickerWatch },
};

void EffectChain::Run(ShaderManager* manager, Stage stage, ChainContext& ctx) {
	TheTextureManager->TargetsFrame();	// UNOFFICIAL 2026-11-12 (memleak) idle targets: an effect switched on since the frame began
	const Step* steps = stage == PreTonemap ? PreTonemapSteps : PostTonemapSteps;
	const size_t count = stage == PreTonemap ? _countof(PreTonemapSteps) : _countof(PostTonemapSteps);
	for (size_t i = 0; i < count && !ctx.stop; i++) {
		SessionLog::StageScope stage(steps[i].name);	// UNOFFICIAL 2026-11-07 (perf-ptcost): the step's name for the CRASH and STALL lines
		(manager->*steps[i].function)(ctx);
	}
}
