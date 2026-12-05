#include "OrthoProbe.h"	// UNOFFICIAL 2026-10-17 test tools (AfterCombine)
#include "FrameWorker.h"	// UNOFFICIAL 2026-11-03 SkyOnWorker
#include "RegisterClash.h"	// UNOFFICIAL 2026-10-31
#include "CapturedNormals.h"	// UNOFFICIAL 2026-10-28 CapturedNormals (TESR_CapturedNormalsData)
#include "ObjectMotion.h"	// UNOFFICIAL 2026-10-29 ObjectMotion (TESR_ObjectMotionData)
#include "ViewModelMotion.h"	// UNOFFICIAL 2026-11-21 ViewModelMotion (TESR_ViewModelMotionData)
#include "TemporalBackbone.h"	// UNOFFICIAL 2026-11-01 the temporal backbone (TESR_FrameNoise, [Main.Main.Quality] SharedNoise)
#include "AlphaHash.h"	// UNOFFICIAL 2026-11-03 SmoothCutouts (TESR_AlphaHash)
#include "Diagnostics.h"	// UNOFFICIAL 2026-11-01 the report burst's VL stages (Diagnostics::VLCapturing)
#include "PortalVisibility.h"	// UNOFFICIAL 2026-11-24 PortalVisibility (zero-cost visible-room lamp ranking)
#include "BeatSeries.h"	// UNOFFICIAL 2026-11-11 the beat detector's per-frame series
#include "FlickerWatch.h"	// UNOFFICIAL 2026-10-23 test only
#include "GpuProfiler.h"
#include "PixelInspector.h"	// UNOFFICIAL 2026-10-26 (debugging tool)
#include "Diagnostics.h"	// UNOFFICIAL 2026-11-01 the flash detector's stage probes (StageMark)
#include "GamePass.h"	// the game's render pass record (was PointShadowForward.h)
#include "DeferredLamps.h"	// UNOFFICIAL 2026-10-31 DeferredLamps (the deferred records)
#include "DeferredDepth.h"	// UNOFFICIAL 2026-11-14 DeferredDepth
#include "DeferredSun.h"	// UNOFFICIAL 2026-11-14 DeferredSun
#include "LightFreeRecords.h"	// UNOFFICIAL 2026-11-14 full deferred renderer phase 0 (the lighting-free records)
#include "DeferredRenderer.h"	// UNOFFICIAL 2026-11-14 full deferred renderer phase 2
#include "DeferredSkin.h"	// UNOFFICIAL 2026-11-15 full deferred renderer phase 4 skin
#include "DeferredFirstPerson.h"	// UNOFFICIAL 2026-11-15 first person through the deferred renderer (+ GearWeather)
#include "WorldSurface.h"	// UNOFFICIAL 2026-11-24 world-space detail & weathering over deferred objects & terrain
#include "DeferredTransparents.h"	// UNOFFICIAL 2026-11-15 forward+ for the blended list
#include "BackDepth.h"	// UNOFFICIAL 2026-10-31 BackDepth (ROOT-ASSUMPTIONS-PLAN B3)
#include "EffectPrecompile.h"	// UNOFFICIAL 2026-10-28 the effects compiled in parallel at startup
#include "EffectSelfTest.h"
#include "../effects/GpuParticles/GpuParticles.h"	// UNOFFICIAL 2026-10-26 (NVR DXVK 1.5-particles)
#include "../effects/CoverMap/CoverMap.h"	// UNOFFICIAL 2026-10-27 Persistent wetness and snow
#include "Upscaler.h"	// UNOFFICIAL 2026-10-30 DLSS Ray Reconstruction (RayReconstructionFrameBegin)
#include "EffectChain.h"	// UNOFFICIAL 2026-11-02 the post-process chain as step tables
#include "ScopeOverlay.h"	// UNOFFICIAL 2026-11-12 [Main.Main.Scope] (its settings, read below)
#include "ScopeCamera.h"	// UNOFFICIAL 2026-11-12 [Main.Main.Scope] the picture-in-picture scope (its settings; BeginExtraCamera below)
#include "FailOnce.h"	// UNOFFICIAL 2026-11-02 RetryFailedEffects: the cell serial its latches wait for
#include "ShaderFallback.h"	// UNOFFICIAL 2026-11-12 ShaderFallback (the family's members loaded again after a drop)
#include "GameShaderPairs.h"	// UNOFFICIAL 2026-11-13 [Main.Main.Misc] GameShaderPairCheck / GameShaderPairRepair (its settings, read below)
#include "ShelvedEffects.h"	// UNOFFICIAL 2026-11-16 BloodFlow and DustMotes are left out of release builds
#include "ShaderPrecompile.h"	// UNOFFICIAL 2026-11-16 fast-restart
#include <unordered_map>	// UNOFFICIAL 2026-10-27 RenderScale v2 (RenderRect::RescaleRegistered)
extern D3DXVECTOR4 NvrGameMultisample;	// UNOFFICIAL 2026-11-04 Hooks/Settings.cpp (TESR_GameMultisample)

/**
* Initializes the Shader Manager Singleton.
* The Shader Manager creates and holds onto the Effects activated in the Settings Manager, and sets the constants.
*/
static void LoadEarlyShaders(ShaderManager* Manager);	// UNOFFICIAL 2026-10-27 (below LoadShader)

// Enrolls one effect or shader collection by type and slot, in the order the calls are made.
template <typename T, typename Slot> static void EnrollEffect(ShaderManager* Manager, Slot& Destination) {
	Manager->RegisterEffect<T>(&Destination);
}
template <typename T, typename Slot> static void EnrollCollection(ShaderManager* Manager, Slot& Destination) {
	Manager->RegisterShaderCollection<T>(&Destination);
}

struct ConstantBinding { const char* Name; D3DXVECTOR4* Value; };

void ShaderManager::Initialize() {
	TimeLogger startClock;

	Logger::Log("Starting the shaders manager...");
	ShaderManager* sm = new ShaderManager();
	TheShaderManager = sm;
	sm->FrameVertex = NULL;
	sm->EffectReloadQueued = false;

	memset(sm->WaterVertexShaders, NULL, sizeof(WaterVertexShaders));
	memset(sm->WaterPixelShaders, NULL, sizeof(WaterPixelShaders));

	sm->CreateFrameVertex(TheRenderManager->width, TheRenderManager->height, &sm->FrameVertex);

	sm->PreviousCell = nullptr;
	sm->IsMenuSwitch = false;

	// Cache folders the shader and effect code writes into, created in this order; a failure is logged and skipped.
	// The folders are Paths.h's (Data\Shaders\VegasShaders, Data\Textures\VegasShaders, or the old ones of an older install).
	struct CacheFolder { std::string Path; const char* FailureText; };
	const CacheFolder folders[] = {
		{ std::string(ShadersPath) + "Cache\\Bink", "Failed to create shader cache directory: %s" },
		{ std::string(ShadersPath) + "Cache\\Shadows", "Failed to create shader cache directory: %s" },
		{ std::string(EffectsPath) + "Cache", "Failed to create effect cache directory: %s" },
		{ std::string(Paths::LutDir()), "Failed to create LUT directory: %s" },
	};
	for (const CacheFolder& folder : folders) {
		std::error_code failure;
		std::filesystem::create_directories(folder.Path, failure);
		if (failure) Logger::Log(folder.FailureText, failure.message().c_str());
	}

	// initializing the list of effect names
	EffectPrecompile::Start();	// UNOFFICIAL 2026-10-28 ParallelShaderCompile: every effect prepared on worker threads; each LoadEffect waits for its own
	// Native D3D9 fork (2026-11-28): the top-down ortho map (core/OrthoMap.h), what is left of ShadowsExteriors: before the effects that read it.
	sm->Ortho = new OrthoMap();
	sm->Ortho->UpdateSettings();
	sm->Ortho->RegisterConstants();
	sm->Ortho->RegisterTextures();
	EnrollEffect<AvgLumaEffect>(sm, sm->Effects.AvgLuma);
	EnrollEffect<SkyViewEffect>(sm, sm->Effects.SkyView);
	EnrollEffect<AmbientLightEffect>(sm, sm->Effects.AmbientLight);
	EnrollEffect<AmbientOcclusionEffect>(sm, sm->Effects.AmbientOcclusion);
	EnrollEffect<SkinScatteringEffect>(sm, sm->Effects.SkinScattering);	// UNOFFICIAL Conor's skin shader
	EnrollEffect<BloomEffect>(sm, sm->Effects.Bloom);
	EnrollEffect<BloomLegacyEffect>(sm, sm->Effects.BloomLegacy);
	EnrollEffect<ColoringEffect>(sm, sm->Effects.Coloring);
	EnrollEffect<LUTEffect>(sm, sm->Effects.LUT);
	EnrollEffect<CinemaEffect>(sm, sm->Effects.Cinema);
	EnrollEffect<CombineDepthEffect>(sm, sm->Effects.CombineDepth);
	EnrollEffect<DepthOfFieldEffect>(sm, sm->Effects.DepthOfField);
	EnrollEffect<DebugEffect>(sm, sm->Effects.Debug);
	EnrollEffect<ExposureEffect>(sm, sm->Effects.Exposure);
	EnrollEffect<FlashlightEffect>(sm, sm->Effects.Flashlight);
	EnrollEffect<GodRaysEffect>(sm, sm->Effects.GodRays);
	EnrollEffect<ImageAdjustEffect>(sm, sm->Effects.ImageAdjust);
	EnrollEffect<LensEffect>(sm, sm->Effects.Lens);
	EnrollEffect<SunGlareEffect>(sm, sm->Effects.SunGlare);
	EnrollEffect<LowHFEffect>(sm, sm->Effects.LowHF);
	EnrollEffect<MotionBlurEffect>(sm, sm->Effects.MotionBlur);
	EnrollEffect<NormalsEffect>(sm, sm->Effects.Normals);
	EnrollEffect<RainEffect>(sm, sm->Effects.Rain);
	EnrollEffect<SharpeningEffect>(sm, sm->Effects.Sharpening);
	EnrollEffect<BounceLightEffect>(sm, sm->Effects.BounceLight);
	EnrollEffect<SpecularEffect>(sm, sm->Effects.Specular);
	EnrollEffect<SnowEffect>(sm, sm->Effects.Snow);
	// UNOFFICIAL 2026-10-27 Persistent wetness and snow (CoverMap.h): the cover map WetWorld and SnowAccumulation read when their
	// Persistent setting is on. No settings section of its own: always on when its file loads, does nothing while both are off.
	EnrollEffect<CoverMapEffect>(sm, TheCoverMap);
	EnrollEffect<SnowAccumulationEffect>(sm, sm->Effects.SnowAccumulation);
	EnrollEffect<UnderwaterEffect>(sm, sm->Effects.Underwater);
	EnrollEffect<VolumetricFogEffect>(sm, sm->Effects.VolumetricFog);
	EnrollEffect<WaterLensEffect>(sm, sm->Effects.WaterLens);
	EnrollEffect<WetWorldEffect>(sm, sm->Effects.WetWorld);
	EnrollEffect<BarrelHazeEffect>(sm, sm->Effects.BarrelHaze);
	EnrollEffect<HeatHazeEffect>(sm, sm->Effects.HeatHaze);
	EnrollEffect<SandstormEffect>(sm, sm->Effects.Sandstorm);
	EnrollEffect<VolumetricLightEffect>(sm, sm->Effects.VolumetricLight);
#if !NVR_SHELVED_OUT	// UNOFFICIAL 2026-11-16 ShelvedEffects.h: not in release builds
	EnrollEffect<DustMotesEffect>(sm, sm->Effects.DustMotes);	// UNOFFICIAL 2026-11-03
#endif
	EnrollEffect<LocalExposureEffect>(sm, sm->Effects.LocalExposure);	// 2026-11-04
	EnrollEffect<SkyDitherEffect>(sm, sm->Effects.SkyDither);
	EnrollEffect<BodycamEffect>(sm, sm->Effects.Bodycam);
	EnrollEffect<DreamEffect>(sm, sm->Effects.Dream);
	EnrollEffect<ReflectionsEffect>(sm, sm->Effects.Reflections);
	EnrollEffect<WetnessReflectionsEffect>(sm, sm->Effects.WetnessReflections);	// UNOFFICIAL 2026-11-04 Wetness Effects
	EnrollEffect<HudRaindropsEffect>(sm, sm->Effects.HudRaindrops);
	EnrollEffect<VolumetricCloudsEffect>(sm, sm->Effects.VolumetricClouds);
	sm->Effects.BarrelHaze->Enabled = sm->Effects.BarrelHaze->Effect != nullptr;
	EnrollEffect<VolumetricSmokeEffect>(sm, sm->Effects.VolumetricSmoke);
	sm->Effects.VolumetricSmoke->Enabled = sm->Effects.VolumetricSmoke->Effect != nullptr;
	EnrollEffect<DitherBusterEffect>(sm, sm->Effects.DitherBuster);
	EnrollEffect<SMAAEffect>(sm, sm->Effects.SMAA);
	EnrollEffect<FXAAEffect>(sm, sm->Effects.FXAA);
	EnrollEffect<TAAEffect>(sm, sm->Effects.TAA);
#if NVR_SHELVED_OUT
	sm->Effects.DustMotes = nullptr;	// never created: the chain steps and every reader skip a null slot
	Logger::Log("%s", ShelvedEffects::LogLine());
	TheSettingManager->GetSettingI(ShelvedEffects::kSettingSections[0], "Enabled");	// (reads as 0; notes whether the saved file had it on)
	TheSettingManager->GetSettingI("Main.Main.Quality", "DistantLand");
	TheSettingManager->GetSettingI("Main.Main.Quality", "DistantLandSuppressVanilla");
	if (ShelvedEffects::DistantLandSavedOn) Logger::Log("Distant Land ([Main.Main.Quality] DistantLand) is shelved for this release: left off although your settings file has it on; the setting is kept as it is.");
#endif

	EnrollCollection<TonemappingShaders>(sm, sm->Shaders.Tonemapping);
	EnrollCollection<POMShaders>(sm, sm->Shaders.POM);
	EnrollCollection<PBRShaders>(sm, sm->Shaders.PBR);
	EnrollCollection<WaterShaders>(sm, sm->Shaders.Water);
	EnrollCollection<SkyShaders>(sm, sm->Shaders.Sky);
	EnrollCollection<SkinShaders>(sm, sm->Shaders.Skin);
	EnrollCollection<GrassShaders>(sm, sm->Shaders.Grass);
	EnrollCollection<ParticleShaders>(sm, sm->Shaders.Particles);
	EnrollCollection<TerrainShaders>(sm, sm->Shaders.Terrain);
	EnrollCollection<WetnessEffectsShaders>(sm, sm->Shaders.Wetness);	// UNOFFICIAL 2026-11-04 Wetness Effects
	EnrollCollection<PuddlesShaders>(sm, sm->Shaders.Puddles);	// 2026-11-08 Puddles
	LoadEarlyShaders(sm);	// UNOFFICIAL 2026-10-27: shaders the game made while the sets above did not exist yet

	// setup map of constant names: the bindings are inserted in this order, the terrain erosion's own after the first block
	const ConstantBinding firstBlock[] = {
		{ "TESR_WorldTransform", (D3DXVECTOR4*)&TheRenderManager->worldMatrix },
		{ "TESR_ViewTransform", (D3DXVECTOR4*)&TheRenderManager->viewMatrix },
		{ "TESR_InvViewTransform", (D3DXVECTOR4*)&TheRenderManager->InvViewMatrix },
		{ "TESR_ProjectionTransform", (D3DXVECTOR4*)&TheRenderManager->projMatrix },
		{ "TESR_InvProjectionTransform", (D3DXVECTOR4*)&TheRenderManager->InvProjMatrix },
		{ "TESR_WorldViewProjectionTransform", (D3DXVECTOR4*)&TheRenderManager->WorldViewProjMatrix },
		{ "TESR_InvViewProjectionTransform", (D3DXVECTOR4*)&TheRenderManager->InvViewProjMatrix },
		{ "TESR_ViewProjectionTransform", (D3DXVECTOR4*)&TheRenderManager->ViewProjMatrix },
		{ "TESR_OcclusionWorldViewProjTransform", (D3DXVECTOR4*)&sm->ShaderConst.OcclusionMap.OcclusionWorldViewProj },
		{ "TESR_LightPosition", (D3DXVECTOR4*)&sm->LightPosition },
		{ "TESR_LightColor", (D3DXVECTOR4*)&sm->LightColor },
		{ "TESR_SpotLightPosition", (D3DXVECTOR4*)&sm->SpotLightPosition },
		{ "TESR_SpotLightColor", (D3DXVECTOR4*)&sm->SpotLightColor },
		{ "TESR_SpotLightDirection", (D3DXVECTOR4*)&sm->SpotLightDirection },
		{ "TESR_SpotLightToWorldTransform", (D3DXVECTOR4*)&sm->SpotLightWorldToLightMatrix[0] },
		{ "TESR_VolumetricData", &sm->VolumetricData },
		{ "TESR_ViewSpaceLightDir", &sm->ShaderConst.ViewSpaceLightDir },
		{ "TESR_ScreenSpaceLightDir", &sm->ShaderConst.ScreenSpaceLightDir },
		{ "TESR_ReciprocalResolution", &sm->ShaderConst.ReciprocalResolution },
		{ "TESR_GameMultisample", &NvrGameMultisample },	// UNOFFICIAL 2026-11-04: x = the game's MSAA samples (Hooks/Settings.cpp)
		// UNOFFICIAL 2026-10-27 RenderScale (effects\TAAUpscale.cpp): xy = the internal resolution / the screen's while the world is drawn
		// smaller, else 1 (always registered: an unregistered TESR_ constant would read 0). The water shaders' refraction lookup uses it.
		{ "TESR_RenderScale", &TAAEffect::RenderScaleConstant },
		{ "TESR_CameraForward", &TheRenderManager->CameraForward },
		{ "TESR_DepthConstants", &TheRenderManager->DepthConstants },
		{ "TESR_CameraData", &TheRenderManager->CameraData },
		{ "TESR_CameraPosition", &TheRenderManager->CameraPosition },
		{ "TESR_SunDirection", &sm->ShaderConst.SunDir },
		{ "TESR_SunPosition", &sm->ShaderConst.SunPosition },
		{ "TESR_SunTiming", &sm->ShaderConst.SunTiming },
		{ "TESR_SunAmount", &sm->ShaderConst.SunAmount },
		{ "TESR_GameTime", &sm->ShaderConst.GameTime },
		{ "TESR_CapturedNormalsData", &CapturedNormals::Data },	// UNOFFICIAL 2026-10-28 CapturedNormals
		{ "TESR_MaterialBufferData", &CapturedNormals::MaterialData },
		{ "TESR_AlbedoBufferData", &CapturedNormals::AlbedoData },	// UNOFFICIAL 2026-10-31 AlbedoBuffer
		{ "TESR_BackDepthData", &BackDepth::Data },	// UNOFFICIAL 2026-10-31 BackDepth
		{ "TESR_ObjectMotionData", &ObjectMotion::Data },	// UNOFFICIAL 2026-10-29 ObjectMotion
		{ "TESR_ViewModelMotionData", &ViewModelMotion::Data },	// UNOFFICIAL 2026-11-21 ViewModelMotion
		{ "TESR_FrameNoise", &TemporalBackbone::Constant },	// UNOFFICIAL 2026-11-01 the temporal backbone
		{ "TESR_AlphaHash", &AlphaHash::Constant },	// UNOFFICIAL 2026-11-03 SmoothCutouts
		{ "TESR_FogData", &sm->ShaderConst.fogData },
		{ "TESR_FogDistance", &sm->ShaderConst.fogDistance },
		{ "TESR_FogColor", &sm->ShaderConst.fogColor },
	};
	for (const ConstantBinding& binding : firstBlock) sm->RegisterConstant(binding.Name, binding.Value);

	TerrainErosion::Initialize();   // [Shaders.Terrain.Erosion]: its constants

	const ConstantBinding secondBlock[] = {
		{ "TESR_SunColor", &sm->ShaderConst.sunColor },
		{ "TESR_SunDiskColor", &sm->ShaderConst.sunDiskColor },
		{ "TESR_SunAmbient", &sm->ShaderConst.sunAmbient },
		{ "TESR_SkyColor", &sm->ShaderConst.skyColor },
		{ "TESR_SkyLowColor", &sm->ShaderConst.skyLowColor },
		{ "TESR_HorizonColor", &sm->ShaderConst.horizonColor },
	};
	for (const ConstantBinding& binding : secondBlock) sm->RegisterConstant(binding.Name, binding.Value);

	sm->RegisterConstant("TESR_DeferredDepthFrame", DeferredDepth::Frame);	// UNOFFICIAL 2026-11-14 DeferredDepth (Includes/DeferredDepth.hlsl)
	sm->InitializeConstants();
	DeferredDepth::LoadShaders();	// UNOFFICIAL 2026-11-14 DeferredDepth: its linear pass and the probe, at startup (nothing when off)
	DeferredSun::LoadShaders();	// UNOFFICIAL 2026-11-14 DeferredSun: the sun pass, at startup (only with the lighting-free records)
	DeferredFirstPerson::Load();	// UNOFFICIAL 2026-11-15 DeferredFirstPerson / GearWeather: their passes, at startup (nothing when off)
	WorldSurface::Load();	// UNOFFICIAL 2026-11-24 WorldSurface: world-space surface detail & weathering pass
	startClock.LogTime("ShaderManager::Initialize");
}

void ShaderManager::CreateFrameVertex(UInt32 Width, UInt32 Height, IDirect3DVertexBuffer9** FrameVertex, float ScaleX, float ScaleY) {

	void* data = NULL;
	const float halfTexelU = (1.0f / (float)Width) * 0.5f;
	const float halfTexelV = (1.0f / (float)Height) * 0.5f;

	// UNOFFICIAL 2026-10-27 RenderScale v2: ScaleX/Y below 1 = the rect quad (uv 0..Scale, same half-texel offset).
	const FrameVS quad[] = {
		{ -1.0f,  1.0f, 1.0f, halfTexelU,           halfTexelV },
		{ -1.0f, -1.0f, 1.0f, halfTexelU,           ScaleY + halfTexelV },
		{  1.0f,  1.0f, 1.0f, ScaleX + halfTexelU, halfTexelV },
		{  1.0f, -1.0f, 1.0f, ScaleX + halfTexelU, ScaleY + halfTexelV }
	};
	const HRESULT createHr = TheRenderManager->device->CreateVertexBuffer(sizeof(quad), D3DUSAGE_WRITEONLY, FrameFVF, D3DPOOL_DEFAULT, FrameVertex, NULL);
	if (FAILED(createHr) || !*FrameVertex) {
		*FrameVertex = nullptr;
		Logger::Log("[ERROR] ShaderManager::CreateFrameVertex: CreateVertexBuffer failed (%08lx)", (long)createHr);
		return;
	}
	IDirect3DVertexBuffer9* const made = *FrameVertex;
	const HRESULT lockHr = made->Lock(0, 0, &data, NULL);
	if (FAILED(lockHr) || !data) {
		Logger::Log("[ERROR] ShaderManager::CreateFrameVertex: Lock failed (%08lx)", (long)lockHr);
		made->Release();
		*FrameVertex = nullptr;
		return;
	}
	memcpy(data, quad, sizeof(quad));
	made->Unlock();

}

// UNOFFICIAL 2026-10-27 RenderScale v2 (core/RenderRect.h, docs/next/RENDERSCALE-V2.md).
bool RenderRect::ScreenShaped(unsigned w, unsigned h) {
	const unsigned sw = TheRenderManager->width, sh = TheRenderManager->height;
	if (!w || !h || !sw || !sh || w > sw || h > sh) return false;
	const float aspect = (float)w / (float)h, screen = (float)sw / (float)sh;
	return fabsf(aspect - screen) <= 0.01f * screen;
}

void RenderRect::ApplyViewport(IDirect3DDevice9* Device) {
	ShaderManager* sm = TheShaderManager;
	if (!On) return;	// off: nothing at all (the frame exactly as before)
	IDirect3DSurface9* target = nullptr;
	D3DSURFACE_DESC desc = {};
	const bool got = SUCCEEDED(Device->GetRenderTarget(0, &target)) && target && SUCCEEDED(target->GetDesc(&desc));
	if (target) target->Release();
	if (!got || !ScreenShaped(desc.Width, desc.Height)) {
		// a whole-target pass: only undo our own quad (a caller's own vertex buffer stays bound)
		IDirect3DVertexBuffer9* bound = nullptr;
		UINT offset = 0, stride = 0;
		if (SUCCEEDED(Device->GetStreamSource(0, &bound, &offset, &stride)) && bound) {
			if (bound == sm->FrameVertexRect) Device->SetStreamSource(0, sm->FrameVertex, 0, sizeof(FrameVS));
			bound->Release();
		}
		return;
	}
	if (!sm->FrameVertexRect || sm->FrameVertexRectScale[0] != ScaleX || sm->FrameVertexRectScale[1] != ScaleY) {
		if (sm->FrameVertexRect) { sm->FrameVertexRect->Release(); sm->FrameVertexRect = nullptr; }
		sm->CreateFrameVertex(TheRenderManager->width, TheRenderManager->height, &sm->FrameVertexRect, ScaleX, ScaleY);
		sm->FrameVertexRectScale[0] = ScaleX;
		sm->FrameVertexRectScale[1] = ScaleY;
	}
	const D3DVIEWPORT9 port = { 0, 0, Width(desc.Width), Height(desc.Height), 0.0f, 1.0f };
	Device->SetViewport(&port);
	Device->SetStreamSource(0, sm->FrameVertexRect ? sm->FrameVertexRect : sm->FrameVertex, 0, sizeof(FrameVS));
}

void RenderRect::WholeViewport(IDirect3DDevice9* Device, D3DVIEWPORT9& Viewport) {
	if (!On || Viewport.X || Viewport.Y) return;
	IDirect3DSurface9* target = nullptr;
	D3DSURFACE_DESC desc = {};
	const bool got = SUCCEEDED(Device->GetRenderTarget(0, &target)) && target && SUCCEEDED(target->GetDesc(&desc));
	if (target) target->Release();
	if (got && ScreenShaped(desc.Width, desc.Height) && Viewport.Width == Width(desc.Width) && Viewport.Height == Height(desc.Height)) {
		Viewport.Width = desc.Width;
		Viewport.Height = desc.Height;
	}
}

namespace {
	std::vector<IDirect3DSurface9*> RescaleList;	// this rect frame's buffers read after the upscale (RenderRect::RescaleAfterUpscale)
	struct RescaleTemp { IDirect3DTexture9* Texture = nullptr; IDirect3DSurface9* Surface = nullptr; D3DSURFACE_DESC Desc = {}; };
	std::unordered_map<IDirect3DSurface9*, RescaleTemp> RescaleTemps;	// one spare of the same size and format per buffer
	struct GameRescaleEntry { IDirect3DSurface9* Surface = nullptr; float ScaleX = 1.0f, ScaleY = 1.0f; bool Point = false; };
	std::vector<GameRescaleEntry> GameRescaleList;
	std::vector<RescaleTemp> GameRescaleTemps;	// keyed by (Width, Height, Format), never raw transient game surface pointers
}

void RenderRect::RescaleAfterUpscale(IDirect3DSurface9* Surface) {
	if (!On || !Surface || std::find(RescaleList.begin(), RescaleList.end(), Surface) != RescaleList.end()) return;
	RescaleList.push_back(Surface);
}

void RenderRect::RescaleGameSurfaceAfterUpscale(IDirect3DSurface9* Surface, float scaleX, float scaleY, bool pointFilter) {
	if (!Surface || (scaleX >= 0.999f && scaleY >= 0.999f)) return;
	for (const GameRescaleEntry& entry : GameRescaleList) {
		if (entry.Surface == Surface) return;
	}
	Surface->AddRef();
	GameRescaleList.push_back({ Surface, scaleX, scaleY, pointFilter });
}

void RenderRect::ClearGameRescales() {
	for (GameRescaleEntry& entry : GameRescaleList) {
		if (entry.Surface) entry.Surface->Release();
	}
	GameRescaleList.clear();
}

// UNOFFICIAL 2026-11-12 (memleak): the buffer is released (TextureManager's idle targets): its spare goes with it (it was kept for the
// session, keyed by a pointer that then names nothing, or another surface)
void RenderRect::ForgetSurface(IDirect3DSurface9* Surface) {
	RescaleList.erase(std::remove(RescaleList.begin(), RescaleList.end(), Surface), RescaleList.end());
	auto found = RescaleTemps.find(Surface);
	if (found == RescaleTemps.end()) return;
	if (found->second.Surface) found->second.Surface->Release();
	if (found->second.Texture) found->second.Texture->Release();
	RescaleTemps.erase(found);
}

void RenderRect::RescaleRegistered(IDirect3DDevice9* Device) {
	for (IDirect3DSurface9* buffer : RescaleList) {
		D3DSURFACE_DESC desc = {};
		if (FAILED(buffer->GetDesc(&desc))) continue;
		RescaleTemp& spare = RescaleTemps[buffer];
		if (!spare.Surface || spare.Desc.Width != desc.Width || spare.Desc.Height != desc.Height || spare.Desc.Format != desc.Format) {
			if (spare.Surface) spare.Surface->Release();
			if (spare.Texture) spare.Texture->Release();
			spare = RescaleTemp();
			if (FAILED(Device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format, D3DPOOL_DEFAULT, &spare.Texture, nullptr)) ||
				FAILED(spare.Texture->GetSurfaceLevel(0, &spare.Surface))) {
				if (spare.Texture) spare.Texture->Release();
				spare = RescaleTemp();
				static bool logged = false;
				if (!logged) Logger::Log("[ERROR] UNOFFICIAL RenderScale v2: no spare to rescale a %ux%u buffer after the upscale (read at the wrong size).", desc.Width, desc.Height);
				logged = true;
				continue;
			}
			spare.Desc = desc;
		}
		const RECT drawn = { 0, 0, (LONG)(std::max)(1.0f, floorf((float)desc.Width * LastScaleX + 0.5f)), (LONG)(std::max)(1.0f, floorf((float)desc.Height * LastScaleY + 0.5f)) };
		if (SUCCEEDED(Device->StretchRect(buffer, &drawn, spare.Surface, nullptr, D3DTEXF_LINEAR)))
			Device->StretchRect(spare.Surface, nullptr, buffer, nullptr, D3DTEXF_NONE);
	}
	RescaleList.clear();
	RescaleGameSurfaces(Device);
}

void RenderRect::RescaleGameSurfaces(IDirect3DDevice9* Device) {
	for (GameRescaleEntry& entry : GameRescaleList) {
		IDirect3DSurface9* buffer = entry.Surface;
		if (!buffer) continue;
		D3DSURFACE_DESC desc = {};
		if (Device && SUCCEEDED(buffer->GetDesc(&desc)) && desc.MultiSampleType == D3DMULTISAMPLE_NONE && ScreenShaped(desc.Width, desc.Height)) {
			RescaleTemp* spare = nullptr;
			for (RescaleTemp& candidate : GameRescaleTemps) {
				if (candidate.Surface && candidate.Desc.Width == desc.Width && candidate.Desc.Height == desc.Height && candidate.Desc.Format == desc.Format) {
					spare = &candidate;
					break;
				}
			}
			if (!spare) {
				RescaleTemp created = {};
				if (SUCCEEDED(Device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format, D3DPOOL_DEFAULT, &created.Texture, nullptr)) &&
					SUCCEEDED(created.Texture->GetSurfaceLevel(0, &created.Surface))) {
					created.Desc = desc;
					GameRescaleTemps.push_back(created);
					spare = &GameRescaleTemps.back();
				}
				else {
					if (created.Surface) created.Surface->Release();
					if (created.Texture) created.Texture->Release();
					static bool logged = false;
					if (!logged) Logger::Log("[ERROR] UNOFFICIAL RenderScale: no spare to rescale game surface %ux%u (fmt %u).", desc.Width, desc.Height, (UInt32)desc.Format);
					logged = true;
				}
			}
			if (spare && spare->Surface) {
				const RECT drawn = { 0, 0, (LONG)(std::max)(1.0f, floorf((float)desc.Width * entry.ScaleX + 0.5f)), (LONG)(std::max)(1.0f, floorf((float)desc.Height * entry.ScaleY + 0.5f)) };
				if (SUCCEEDED(Device->StretchRect(buffer, &drawn, spare->Surface, nullptr, entry.Point ? D3DTEXF_POINT : D3DTEXF_LINEAR)))
					Device->StretchRect(spare->Surface, nullptr, buffer, nullptr, D3DTEXF_NONE);
			}
		}
		buffer->Release();
	}
	GameRescaleList.clear();
}


/*
* Makes an effect, files it under its name, then runs its setup in order: settings, constants, textures, shader.
*/
template <typename T> void ShaderManager::RegisterEffect(T** slot) {
	T* made = new T();
	*slot = made;

	EffectsNames[made->Name] = (EffectRecord**)slot;
	// UNOFFICIAL 2026-11-12 (memleak) idle targets (TextureManager.h): the effect's object and its switch, before it makes its targets
	const bool wantOn = TheSettingManager->GetMenuShaderEnabled(made->Name);
	TheTextureManager->NoteEffect(made, sizeof(T), wantOn);
	made->UpdateSettings();
	made->RegisterConstants();
	made->RegisterTextures();
	if (!wantOn && made->LazyLoadAllowed()) {
		made->PendingLazyLoad = true;
		made->Enabled = false;
	} else {
		made->LoadEffect();
	}
	TheTextureManager->StartingEffect = nullptr;
}


template <typename T> void ShaderManager::RegisterShaderCollection(T** slot) {
	T* made = new T();
	*slot = made;

	ShaderNames[made->Name] = (ShaderCollection**)slot;
	made->RegisterConstants();
}


/*
 * Drops the cached texture pointer for a named sampler across EVERY loaded game shader.
 *
 * Counterpart to EffectRecord's per-effect ClearSampler. Call both whenever a TESR_ texture
 * is released and recreated (see OrthoMap::ReleaseTextures): each shader owns
 * a private TextureRecord holding a raw IDirect3DTexture9*, which SetCT only re-resolves
 * when it is null. Miss one and it keeps sampling the released texture -- which the D3D9
 * device is usually still holding a reference to, so instead of failing it quietly returns
 * the last contents that were rendered into it.
 */
void ShaderManager::ClearShaderSamplers(const char* textureName, size_t byteCount) {
	ShaderProgram::ClearAllSamplers(textureName, byteCount);
}


// A TESR_ constant of that name reads the value at this address from now on (a later call for the name wins).
void ShaderManager::RegisterConstant(const char* constantName, D3DXVECTOR4* value) { ConstantsTable[constantName] = value; }


// UNOFFICIAL 2026-11-12 [Main.Main.Scope] OwnCamera (core/ScopeCamera.h; Render.cpp ScopeScene calls these round the scene).
// A picture-in-picture scope is the world drawn again by another camera, with this mod's shaders bound, outside the frame's own passes.
// The shaders take their camera from the memory the TESR_ constants point at, uploaded when a shader's handle changes
// (ShaderRecord::SetCT). For the length of that scene the memory holds the scene's camera:
//  - RenderManager::SetupExtraCamera: the view / projection / inverse matrices, camera position and direction, camera and FOV data;
//  - TESR_ReciprocalResolution: the picture's size (the sky's view direction is rebuilt from the pixel: Includes/Sky.hlsl);
//  - TESR_RenderScale: 1 (the picture is never drawn into a part of its target);
//  - TESR_ViewSpaceLightDir / TESR_ScreenSpaceLightDir: the sun through this camera, as UpdateConstants makes them;
//  - the ortho map: its matrix takes positions relative to the camera it was drawn for, and its centre is relative to it too. It is
//    moved to this camera's position (T(this camera - that camera) x matrix, centre minus the same). The map itself is the last drawn
//    one (the picture is drawn before the frame's own maps).
// Everything is saved first and put back as it was by EndExtraCamera (plain copies: the main frame's values are bit-identical). The
// caller forces the next shader bind to upload again after each call (Render.cpp ForcePixelConstants / ForceVertexConstants): the
// uploads pass ConstantFilter like any other, which compares them with what the device holds, so nothing stale is skipped.
// Not handled (they stay the main camera's; small or unused in a scope's picture): TESR_WetnessCamera, TESR_DustOrigin and the
// clouds' shadow origin (patterns anchored to the world, off by the distance between the two cameras), TESR_DepthConstants and
// every screen-space buffer a shader reads by pixel position (soft particles' depth, terrain blending, the reflection buffer).
namespace {
	struct ExtraCameraSave {
		bool						active = false, ortho = false;
		RenderManager::CameraState	camera;
		D3DXVECTOR4					reciprocal, viewLight, screenLight, renderScale;
		D3DXMATRIX					orthoMatrix;
		D3DXVECTOR4					orthoCentre;
	};
	ExtraCameraSave ExtraSave;

	// A matrix that takes positions relative to the camera at `from`, changed to take positions relative to the camera at `to`
	// (row vectors: p_from = p_to + (to - from), so T(to - from) x matrix), and its camera-relative centre moved the same way.
	// A map never drawn has no camera position yet (not a number, or far off): left alone.
	void MoveCameraRelative(D3DXMATRIX& matrix, D3DXVECTOR4& centre, const D3DXVECTOR3& from, const D3DXVECTOR3& to) {
		const D3DXVECTOR3 delta = to - from;
		if (!(D3DXVec3LengthSq(&delta) < 1.0e14f)) return;
		D3DXMATRIX translation;
		D3DXMatrixTranslation(&translation, delta.x, delta.y, delta.z);
		matrix = translation * matrix;
		centre.x -= delta.x;
		centre.y -= delta.y;
		centre.z -= delta.z;
	}
}

bool ShaderManager::BeginExtraCamera(NiCamera* camera, UINT width, UINT height, D3DXMATRIX* projection) {
	ExtraCameraSave& s = ExtraSave;
	if (s.active || !camera || !width || !height || !projection) return false;
	TheRenderManager->SaveCameraState(&s.camera);
	if (!TheRenderManager->SetupExtraCamera(camera, projection)) return false;	// (it changed nothing)
	s.active = true;

	s.reciprocal = ShaderConst.ReciprocalResolution;
	s.viewLight = ShaderConst.ViewSpaceLightDir;
	s.screenLight = ShaderConst.ScreenSpaceLightDir;
	s.renderScale = TAAEffect::RenderScaleConstant;
	// x, y: one pixel of the picture in uv; z: its aspect ratio; w: kept (the field of view value CameraManager puts there)
	ShaderConst.ReciprocalResolution = D3DXVECTOR4(1.0f / (float)width, 1.0f / (float)height, (float)width / (float)height, s.reciprocal.w);
	TAAEffect::RenderScaleConstant = D3DXVECTOR4(1.0f, 1.0f, 1.0f, 1.0f);
	D3DXVec4Transform(&ShaderConst.ScreenSpaceLightDir, &ShaderConst.SunDir, &TheRenderManager->ViewProjMatrix);
	D3DXVec4Normalize(&ShaderConst.ScreenSpaceLightDir, &ShaderConst.ScreenSpaceLightDir);
	D3DXVec4Transform(&ShaderConst.ViewSpaceLightDir, &ShaderConst.SunDir, &TheRenderManager->ViewMatrix);
	D3DXVec4Normalize(&ShaderConst.ViewSpaceLightDir, &ShaderConst.ViewSpaceLightDir);

	s.ortho = Ortho != nullptr;
	if (Ortho) {
		const NiPoint3& at = camera->m_worldTransform.pos;
		const D3DXVECTOR3 eye(at.x, at.y, at.z);
		ShadowMapSettings& map = Ortho->Map;
		s.orthoMatrix = map.ShadowCameraToLight;
		s.orthoCentre = map.ShadowMapCascadeCenterRadius;
		MoveCameraRelative(map.ShadowCameraToLight, map.ShadowMapCascadeCenterRadius, map.CameraTranslation, eye);
	}
	return true;
}

void ShaderManager::EndExtraCamera() {
	ExtraCameraSave& s = ExtraSave;
	if (!s.active) return;
	s.active = false;
	TheRenderManager->RestoreCameraState(&s.camera);
	ShaderConst.ReciprocalResolution = s.reciprocal;
	ShaderConst.ViewSpaceLightDir = s.viewLight;
	ShaderConst.ScreenSpaceLightDir = s.screenLight;
	TAAEffect::RenderScaleConstant = s.renderScale;
	if (!s.ortho || !Ortho) return;
	Ortho->Map.ShadowCameraToLight = s.orthoMatrix;
	Ortho->Map.ShadowMapCascadeCenterRadius = s.orthoCentre;
}


void ShaderManager::InitializeConstants() {
	ShaderConst.pWeather = nullptr;	// no weather seen yet
	if (Effects.WaterLens) Effects.WaterLens->Reset();	// UNOFFICIAL 2026-11-20: clear WaterLens state on save load / init

	// x, y: one pixel in uv; z: the aspect ratio; w: kept for the field of view (0 until set).
	const float w = (float)TheRenderManager->width, h = (float)TheRenderManager->height;
	ShaderConst.ReciprocalResolution = D3DXVECTOR4(1.0f / w, 1.0f / h, w / h, 0.0f);
}


/*
* Once (or twice) a rendered frame: the game's state as NVR's shaders and effects see it -- menus, cell, weather, time of day,
* sun, sky colours, fog -- then every effect's and family's settings (after a change) and constants.
*/
void NvrMsaaWarningTick();	// Hooks/Settings.cpp (UNOFFICIAL 2026-10-27): the game's MSAA is on: said once on screen

// Writes an RGBA constant from a colour's three channels and an explicit fourth value.
static void StoreRgba(D3DXVECTOR4& target, float r, float g, float b, float a) {
	target.x = r;
	target.y = g;
	target.z = b;
	target.w = a;
}

void ShaderManager::UpdateConstants() {

	if (!TheSettingManager->SettingsMain.Main.RenderEffects) return;	// NVR's master switch is off

	TimeLogger updateClock;
	MarkShadersFrom = TheSettingManager->GetSettingI("Shaders.PBR.Main", "MarkShadersFrom");	// UNOFFICIAL 2026-10-22 MarkShaders (test only)
	MarkShadersTo = TheSettingManager->GetSettingI("Shaders.PBR.Main", "MarkShadersTo");
	MarkShadersFamily = TheSettingManager->GetSettingI("Shaders.PBR.Main", "MarkShadersFamily");
	MarkShadersVanilla = TheSettingManager->GetSettingI("Shaders.PBR.Main", "MarkShadersVanilla");
	MarkShadersVsFrom = TheSettingManager->GetSettingI("Shaders.PBR.Main", "MarkShadersVsFrom");
	MarkShadersVsTo = TheSettingManager->GetSettingI("Shaders.PBR.Main", "MarkShadersVsTo");
	{	// UNOFFICIAL 2026-11-09 (Render.cpp SetShadersHook): on unless the toml says false (a saved config from before the key: on)
		SettingManager::Configuration::ConfigNode node;
		GameShadersInMenus = !TheSettingManager->Config.FillNode(&node, "Shaders.PBR.Main", "GameShadersInMenus") || node.BoolValue;
	}
	ScopeOverlay::ReadSettings();	// UNOFFICIAL 2026-11-12 [Main.Main.Scope] KeepOverlayBlack, FullFrame (core/ScopeOverlay.h; Render.cpp SetShadersHook, RenderHook)
	GameShaderPairs::ReadSettings();	// UNOFFICIAL 2026-11-13 [Main.Main.Misc] GameShaderPairCheck, GameShaderPairRepair (core/GameShaderPairs.h; Render.cpp SetShadersHook)
	ScopeOverlay::UpscalerSmall = Effects.TAA && Effects.TAA->Enabled && Effects.TAA->FSRSettings.Enabled && Effects.TAA->FSRSettings.RenderScale < 0.999f;	// UNOFFICIAL 2026-11-12 [Main.Main.Scope] KeepRenderScale
	ScopeCamera::ReadSettings();	// UNOFFICIAL 2026-11-12 [Main.Main.Scope] Detect, OwnCamera, ... (core/ScopeCamera.h; live, read every 30th frame)
	GameShaderEyes = TheSettingManager->GetSettingI("Shaders.PBR.Main", "GameShaderEyes") != 0;	// UNOFFICIAL 2026-10-27 (Render.cpp SetShadersHook)
	EyeShaderOld = TheSettingManager->GetSettingI("Shaders.PBR.Main", "EyeShaderOld") != 0;	// UNOFFICIAL 2026-11-09 (Render.cpp GameEyes)
	NvrMsaaWarningTick();
	// MarkShadersVanilla 2 (test only, once): the game's lamp falloff textures (BSShaderManager::spAttenuationXY 0x011F9534 / Z 0x011F9538)
	// saved next to the log as PNG, to compare their shape with the shaders' 1 - (d / r)^2.
	if (MarkShadersVanilla == 2) {
		static bool dumped = false;
		if (!dumped) {
			dumped = true;
			const UInt32 addrs[2] = { 0x011F9534, 0x011F9538 };
			for (int i = 0; i < 2; i++) {
				NiTexture* tex = *(NiTexture**)addrs[i];
				IDirect3DBaseTexture9* d3d = (tex && tex->rendererData) ? tex->rendererData->dTexture : nullptr;
				char path[MAX_PATH];
				sprintf_s(path, ".\\" VS_LOGS_FOLDER "\\NVR-attenuation-%s.png", i ? "Z" : "XY");
				HRESULT hr = d3d ? D3DXSaveTextureToFileA(path, D3DXIFF_PNG, d3d, NULL) : E_FAIL;
				D3DSURFACE_DESC desc = {};
				if (d3d && d3d->GetType() == D3DRTYPE_TEXTURE) ((IDirect3DTexture9*)d3d)->GetLevelDesc(0, &desc);
				Logger::Log("MarkShaders: attenuation %s texture %p d3d %p type %d %ux%u format %d saved %s (hr %08X)", i ? "Z" : "XY", tex, d3d, d3d ? (int)d3d->GetType() : -1, desc.Width, desc.Height, (int)desc.Format, path, (unsigned)hr);
			}
		}
	}

	Sky* const theSky = Tes->sky;
	NiNode* const sunNode = theSky->sun->RootNode;
	TESWeather* const weather = theSky->firstWeather;
	TESObjectCELL* const cell = Player->parentCell;
	// The optional passes are off until an effect asks for them below (orthoSky: UNOFFICIAL Skylighting v2, AmbientOcclusionEffect::UpdateConstants).
	orthoRequired = orthoSkyRequired = false;
	avglumaRequired = Effects.Debug->Enabled;	// the debug view shows the average luma

	// Menus and overlays.
	auto* const ui = InterfaceManager;
	GameState.PipBoyIsOn = ui->IsPipBoyOpen();
	GameState.VATSIsOn = ui->IsOpen(Menu::kMenuType_VATS);
	// UNOFFICIAL 2026-11-09 (GameShadersInMenus)
	GameState.FaceMenuIsOn = ui->IsOpen(Menu::kMenuType_RaceSex) || ui->IsOpen(Menu::kMenuType_CharGen) || ui->IsOpen(Menu::kMenuType_Surgery);

	// A game menu counts as open when it is on the stack and, if the live menu API is there, paused.
	const bool hasLiveMenus = TheGameMenuManager->IsLiveMenu != nullptr;
	auto menuPaused = [&](auto menuType) {
		return !hasLiveMenus || TheGameMenuManager->IsLiveMenu(menuType, false, false) == GameMenuManager::MENU_PAUSED;
	};
	const bool terminalOpen = (ui->IsOpen(Menu::kMenuType_Computers) && menuPaused(Menu::kMenuType_Computers)) ||
		(ui->IsOpen(Menu::kMenuType_Hacking) && menuPaused(Menu::kMenuType_Hacking));
	const bool lockpickOpen = LockPickMenu::GetSingleton() && ui->IsOpen(Menu::kMenuType_LockPick) && menuPaused(Menu::kMenuType_LockPick);
	// Full-screen game menus over a still world (the effects are skipped under them); asked in this order, first hit wins.
	static const UInt32 overlayMenus[] = { Menu::kMenuType_Surgery, Menu::kMenuType_SlotMachine, Menu::kMenuType_Blackjack,
		Menu::kMenuType_Roulette, Menu::kMenuType_Caravan };
	bool overlay = terminalOpen || lockpickOpen;
	for (UInt32 menu : overlayMenus) overlay = overlay || ui->IsOpen(menu);
	GameState.OverlayIsOn = overlay;
	GameState.isDialog = ui->IsOpen(Menu::kMenuType_Dialog);
	GameState.isPersuasion = ui->IsOpen(Menu::kMenuType_Persuasion);
	// UNOFFICIAL 2026-11-01 LockpickEffects (fallback only when per-draw 3D menu isolation in Render.cpp is unavailable/off):
	// while GameShadersInMenus + Menu3DGuardInstalled handle Lockpick per-draw, the global Shaders.PBR list stays enabled so
	// live-menu backgrounds keep PBR; if either is unavailable/off, fall back to disabling Shaders.PBR while Lockpick is open.
	{
		static bool pbrHeld = false;
		const bool needPbrFallback = !GameShadersInMenus || !Menu3DGuardInstalled;
		const bool lockOpen = needPbrFallback && LockPickMenu::GetSingleton() && ui->IsOpen(Menu::kMenuType_LockPick) &&
			!TheSettingManager->GetSettingI("Main.Main.Misc", "LockpickEffects");
		if (lockOpen != pbrHeld && Shaders.PBR && Shaders.PBR->Enabled) {
			for (auto& ps : Shaders.PBR->PixelShaderList) ps->Enabled = !lockOpen;
			for (auto& vs : Shaders.PBR->VertexShaderList) vs->Enabled = !lockOpen;
			pbrHeld = lockOpen;
		}
		else if (!lockOpen && pbrHeld) pbrHeld = false;	// (PBR switched off in the menu meanwhile: its own state stands)
	}

	if (!cell) return;	// no cell (main menu, loading): nothing below has its data

	GameState.isExterior = !cell->IsInterior();	// (the cell's "behave like exterior" flag is not used: it is unreliable)
	// fixes-a #43: UpdateConstants runs twice a rendered frame; the second call used to see the cell already stored and clear the
	// flag, so every reader after it (TAA's history reset, AmbientLight, BounceLight, clouds) never saw a change. The change is
	// worked out once per frame (FrameNumber) and held for the whole frame; the one-time work below still runs once.
	static unsigned int cellFrame = ~0u;
	static bool cellChangedThisFrame = false;
	// UNOFFICIAL 2026-10-27 (user, FSR's RenderScale: "the effects jitter a bit occasionally when walking around ... vol clouds drop to a
	// really low res pixelated version for a few frames"; their log: every jump at "cellchg"): walking over an exterior cell border
	// changes the cell too, and every frame-to-frame history (TAA, FSR, AmbientLight, BounceLight, the clouds...) took it for a
	// teleport and started again. isCameraCut is a cell change that really is a jump: into or out of an interior, between interiors,
	// or the camera moved more than 512 units in one frame (fast travel, coc). The histories reset on that; isCellChanged stays for
	// what is about the cell itself (presets, the interior balance).
	static bool cameraCutThisFrame = false;
	static D3DXVECTOR4 cutCamera(0.0f, 0.0f, 0.0f, 0.0f);
	static bool cutInterior = false, cutKnown = false;
	const bool firstCallOfFrame = TheFrameRateManager->FrameNumber != cellFrame;
	if (firstCallOfFrame) {
		cellFrame = TheFrameRateManager->FrameNumber;
		cellChangedThisFrame = cell != PreviousCell;
		PreviousCell = cell;
		const bool interior = cell->IsInterior();
		const D3DXVECTOR4 camera = TheRenderManager->CameraPosition;
		const float dx = camera.x - cutCamera.x, dy = camera.y - cutCamera.y, dz = camera.z - cutCamera.z;
		cameraCutThisFrame = cellChangedThisFrame && (!cutKnown || interior || cutInterior || dx * dx + dy * dy + dz * dz > 512.0f * 512.0f);
		cutCamera = camera;
		cutInterior = interior;
		cutKnown = true;
	}
	GameState.isCellChanged = cellChangedThisFrame;
	GameState.isCameraCut = cameraCutThisFrame;
	TemporalBackbone::Update();	// UNOFFICIAL 2026-11-01 once a frame (reads isCameraCut): FrameIndex, TemporalResolve, HistoryValid, TESR_FrameNoise
	if (firstCallOfFrame && GameState.isCellChanged) {
		TheSettingManager->SettingsChanged = true;	// a new cell: every effect reads its settings again
		FailOnce::NextCell();	// UNOFFICIAL 2026-11-02 RetryFailedEffects: parts that failed in the last cell may try again
		// Preset resolve+apply as early in this function as possible -- before
		// anything below reads SettingsMain, so nothing this frame observes a
		// stale value (docs/preset-manager-design.md § "Application mechanism").
		//
		// Gated on the master toggle and on ShouldReResolve, not on isCellChanged
		// alone: Override presets are assigned per-worldspace outdoors (no
		// per-cell keyword tier exists for exteriors), so re-resolving on every
		// exterior cell border within the same worldspace was a no-op at best
		// and, at worst, silently clobbered any live tweak that hadn't been
		// saved yet the moment the player happened to cross one. ShouldReResolve
		// keeps interiors at today's per-cell granularity and always re-resolves
		// across an interior<->exterior boundary. The short-circuit order
		// matters: ShouldReResolve has side effects (updates its cached "last
		// resolved identity"), so it must not run while the master toggle is
		// off, or re-enabling it later would see a stale-but-matching cache and
		// skip the immediate resolve it needs to do.
		if (TheSettingManager->SettingsMain.Main.PresetManagerEnabled && PresetManager::ShouldReResolve(cell))
			PresetManager::ResolveAndApply(cell, true);	// UNOFFICIAL 2026-10-19: automatic (keeps live edits, see PresetManager.h)
	}

	// Weather.
	auto weatherIs = [weather](TESWeather::WeatherType type) { return weather && weather->GetWeatherType() == type; };
	GameState.isUnderwater = theSky->GetIsUnderWater();
	GameState.isRainy = weatherIs(TESWeather::WeatherType::kType_Rainy);
	GameState.isSnow = weatherIs(TESWeather::WeatherType::kType_Snow);
	// UNOFFICIAL 2026-10-19: [Shaders.Snow.Main] ForceSnow -- the snow effects act as if it snowed (no snow weathers in the game or
	// most load orders, so macintroll's snow shaders could not be seen otherwise)
	if (!GameState.isSnow && TheSettingManager->GetSettingI("Shaders.Snow.Main", "ForceSnow")) { GameState.isSnow = true; GameState.isRainy = false; }
	// UNOFFICIAL 2026-10-25: [Shaders.Precipitations.Main] ForceRain, the same for rain (FalloutNV.esm has no rainy weather at all)
	else if (!GameState.isRainy && TheSettingManager->GetSettingI("Shaders.Precipitations.Main", "ForceRain")) GameState.isRainy = true;
	// UNOFFICIAL 2026-10-26 GPU particles (NVR DXVK 1.5-particles): their drops land on the ortho map's roofs and ground
	if (GpuParticles::Wanted()) orthoRequired = true;
	GameState.isCloudy = weatherIs(TESWeather::WeatherType::kType_Cloudy);

	// the hour of the day, kept under 24, and the four sun-phase edges the sky reports
	const float gameHour = fmod(TimeGlobals::Get()->GameHour->data, 24);
	const float riseStart = theSky->GetSunriseBegin();
	const float riseEnd = theSky->GetSunriseEnd();
	const float setStart = theSky->GetSunsetBegin();
	const float setEnd = theSky->GetSunsetEnd();

	// the sun amount for shaders (not used by any shader yet): 1 between sunrise and sunset, else 0
	const float risen = step(riseStart, riseEnd, gameHour); // 0 at night to 1 after sunrise
	const float setting = step(setEnd, setStart, gameHour);  // 1 before sunset to 0 at night
	GameState.isDayTime = risen * setting;

	// x: the sunrise colours begin, y: sunrise ends, z: sunset begins, w: the sunset colours end.
	ShaderConst.SunTiming = D3DXVECTOR4(theSky->GetSunriseColorBegin(), riseEnd, setStart, theSky->GetSunsetColorEnd());

	// fake sunset time tracking with more time given before sunrise/sunset
	const float risenEarly = step(riseStart - 1.0f, riseEnd - 1.0f, gameHour); // 0 at night to 1 after sunrise
	const float settingEarly = step(setEnd + 1.0f, setStart + 1.0f, gameHour);  // 1 before sunset to 0 at night
	const float newDayLight = risenEarly * settingEarly;
	const float transitionPower = max(0.01f, TheSettingManager->SettingsMain.Transitions.TransitionCurvePower);
	// The day/night blend most transition settings follow: it moves mostly in the second half of dusk.
	GameState.transitionCurve = pow(smoothStep(0.0f, 1.0f, newDayLight), transitionPower);
	GameState.isDayTimeChanged = newDayLight != GameState.dayLight;	// effects refresh their settings through dawn and dusk
	GameState.dayLight = newDayLight;

	// x: game time (ms), y: the hour, z: NVR's clock, w: the last frame's length (s).
	D3DXVECTOR4& gameTime = ShaderConst.GameTime;
	gameTime.x = TimeGlobals::GetGameTime();
	gameTime.y = gameHour;
	gameTime.z = (float)TheFrameRateManager->Time;
	gameTime.w = TheFrameRateManager->ElapsedTime;

	D3DXVECTOR4& sunPos = ShaderConst.SunPosition;
	D3DXVECTOR4& sunDir = ShaderConst.SunDir;

	// UNOFFICIAL 2026-11-25 RealSunPath ([Shaders.ShadowsExteriors.Deferred]): save/restore vanilla sun node & directional light
	// so switching RealSunPath 1/2 <-> 0 or entering interiors/night reverts cleanly without stale coordinates.
	static UInt32 sunPathRev = ~0u;
	static int realSunPathCfg = 0;
	static float sunNoonElevCfg = 45.0f, sunAzimuthOffCfg = 0.0f;
	if (TheSettingManager && sunPathRev != TheSettingManager->SettingsRevision) {
		sunPathRev = TheSettingManager->SettingsRevision;
		realSunPathCfg = TheSettingManager->GetSettingI("Shaders.ShadowsExteriors.Deferred", "RealSunPath");
		sunNoonElevCfg = TheSettingManager->GetSettingF("Shaders.ShadowsExteriors.Deferred", "SunNoonElevation");
		sunAzimuthOffCfg = TheSettingManager->GetSettingF("Shaders.ShadowsExteriors.Deferred", "SunAzimuthOffset");
	}
	static NiPoint3 gameSunPos = {}, writtenSunPos = {};
	static bool haveWrittenSunPos = false;
	if (!haveWrittenSunPos || sunNode->m_localTransform.pos.x != writtenSunPos.x ||
		sunNode->m_localTransform.pos.y != writtenSunPos.y || sunNode->m_localTransform.pos.z != writtenSunPos.z) {
		gameSunPos = sunNode->m_localTransform.pos;
	}
	auto shiftSunVisualPos = [](NiAVObject* obj, const NiPoint3& delta) {
		if (!obj) return;
		obj->m_worldTransform.pos.x += delta.x;
		obj->m_worldTransform.pos.y += delta.y;
		obj->m_worldTransform.pos.z += delta.z;
		if (obj->m_kWorldBound) {
			obj->m_kWorldBound->Center.x += delta.x;
			obj->m_kWorldBound->Center.y += delta.y;
			obj->m_kWorldBound->Center.z += delta.z;
		}
	};
	auto applySunNodePos = [&](const NiPoint3& newPos) {
		Sun* const sunObj = theSky->sun;
		const NiPoint3 dRoot = {
			newPos.x - sunNode->m_localTransform.pos.x,
			newPos.y - sunNode->m_localTransform.pos.y,
			newPos.z - sunNode->m_localTransform.pos.z
		};
		sunNode->m_localTransform.pos = newPos;
		shiftSunVisualPos(sunNode, dRoot);
		if (sunObj) {
			shiftSunVisualPos(sunObj->sunBaseNode, dRoot);
			shiftSunVisualPos(sunObj->sunBase, dRoot);
			if (sunObj->sunGlareNode) {
				const NiPoint3 dGlare = {
					newPos.x - sunObj->sunGlareNode->m_localTransform.pos.x,
					newPos.y - sunObj->sunGlareNode->m_localTransform.pos.y,
					newPos.z - sunObj->sunGlareNode->m_localTransform.pos.z
				};
				sunObj->sunGlareNode->m_localTransform.pos = newPos;
				shiftSunVisualPos(sunObj->sunGlareNode, dGlare);
				shiftSunVisualPos(sunObj->sunGlare, dGlare);
			}
		}
	};

	sunPos = gameSunPos.toD3DXVEC4();
	sunPos.w = 0.0f;
	// SunRoot (the sun disc's NiNode) is only positioned by the game's own sky-dome rendering, which only runs while an exterior sky is
	// drawn. On a cold load into an interior save it sits at a zero vector, and normalising that gives NaN, which poisons every consumer
	// of SunPosition (the sky irradiance, so PBR Skylighting goes dark until an exterior has been drawn). Fall back to straight up.
	if (D3DXVec4LengthSq(&sunPos) > 0.0001f) D3DXVec4Normalize(&sunPos, &sunPos);
	else sunPos = D3DXVECTOR4(0.0f, 0.0f, 1.0f, 0.0f);	// straight up: a safe, neutral default
	sunPos.w = 1.0f;

	// The direction light comes from: the reverse of the game's directional light, normalised in xyz.
	// Outdoors at night, follow the moon disc (masserMoon) with a minimum elevation floor so moonlight casts natural shadows
	// matching the sky, while saving/restoring the engine's directionalLight vector cleanly outside that window.
	static NiPoint3 gameLightDir = {}, writtenLightDir = {};
	static bool haveWrittenLightDir = false;
	NiDirectionalLight* dirLight = Tes->directionalLight;
	if (!haveWrittenLightDir || dirLight->direction.x != writtenLightDir.x ||
		dirLight->direction.y != writtenLightDir.y || dirLight->direction.z != writtenLightDir.z) {
		gameLightDir = dirLight->direction;
	}
	D3DXVECTOR3 moonDir;
	float moonDist = 0.0f, moonRad = 0.0f;
	const bool followMoonDisc = GameState.isExterior && GameState.dayLight <= 0.5f &&
		VolumetricCloudsEffect::MoonPlace(theSky, moonDir, moonDist, moonRad) && moonDir.z > 0.05f;
	const bool realSunActive = !followMoonDisc && realSunPathCfg > 0 && GameState.isExterior && GameState.dayLight > 0.45f;
	if (!realSunActive && haveWrittenSunPos) {
		applySunNodePos(gameSunPos);
		haveWrittenSunPos = false;
	}
	if (followMoonDisc) {
		if (moonDir.z < 0.22f) {
			moonDir.z = 0.22f;
			D3DXVec3Normalize(&moonDir, &moonDir);
		}
		sunDir = D3DXVECTOR4(moonDir.x, moonDir.y, moonDir.z, 1.0f);
		writtenLightDir = NiPoint3(-moonDir.x, -moonDir.y, -moonDir.z);
		dirLight->direction = writtenLightDir;
		haveWrittenLightDir = true;
	}
	else if (realSunActive) {
		const float riseMid = 0.5f * (riseStart + riseEnd);
		const float setMid = 0.5f * (setStart + setEnd);
		const float daySpan = (setMid - riseMid) > 1.0f ? (setMid - riseMid) : 1.0f;
		float u = (gameHour - riseMid) / daySpan;
		u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
		float noonDeg = sunNoonElevCfg < 20.0f ? 20.0f : (sunNoonElevCfg > 75.0f ? 75.0f : sunNoonElevCfg);
		if (realSunPathCfg >= 2) {
			TimeGlobals* tg = TimeGlobals::Get();
			if (tg && tg->GameMonth && tg->GameDay) {
				const float dayOfYear = tg->GameMonth->data * 30.4375f + tg->GameDay->data;
				const float decl = -23.44f * cosf(2.0f * 3.14159265f * (dayOfYear + 10.0f) / 365.25f);
				noonDeg += decl * 0.55f;
				noonDeg = noonDeg < 22.0f ? 22.0f : (noonDeg > 75.0f ? 75.0f : noonDeg);
			}
		}
		const float theta = (u - 0.5f) * 3.14159265f;
		const float maxEl = noonDeg * (3.14159265f / 180.0f);
		const float rawSinEl = cosf(theta) * sinf(maxEl);
		const float sinEl = rawSinEl > 0.08f ? rawSinEl : 0.08f;
		const float cosEl = sqrtf((1.0f - sinEl * sinEl) > 1.0e-5f ? (1.0f - sinEl * sinEl) : 1.0e-5f);
		const float east = -sinf(theta);
		const float south = -cosf(theta) * cosf(maxEl);
		const float hLen = sqrtf(east * east + south * south);
		float hx = hLen > 1.0e-5f ? (east / hLen) : 0.0f;
		float hy = hLen > 1.0e-5f ? (south / hLen) : -1.0f;
		if (sunAzimuthOffCfg != 0.0f) {
			const float azRad = sunAzimuthOffCfg * (3.14159265f / 180.0f);
			const float cAz = cosf(azRad), sAz = sinf(azRad);
			const float rx = hx * cAz - hy * sAz;
			const float ry = hx * sAz + hy * cAz;
			hx = rx; hy = ry;
		}
		D3DXVECTOR3 realSun(hx * cosEl, hy * cosEl, sinEl);
		D3DXVec3Normalize(&realSun, &realSun);
		const float dayBlend = step(0.45f, 0.65f, GameState.dayLight);
		D3DXVECTOR3 blendedSun(sunPos.x * (1.0f - dayBlend) + realSun.x * dayBlend,
			sunPos.y * (1.0f - dayBlend) + realSun.y * dayBlend,
			sunPos.z * (1.0f - dayBlend) + realSun.z * dayBlend);
		D3DXVec3Normalize(&blendedSun, &blendedSun);

		const float rawLenSq = gameSunPos.x * gameSunPos.x + gameSunPos.y * gameSunPos.y + gameSunPos.z * gameSunPos.z;
		const float discRadius = rawLenSq > 100.0f ? sqrtf(rawLenSq) : 400.0f;
		const NiPoint3 newSunPos = { blendedSun.x * discRadius, blendedSun.y * discRadius, blendedSun.z * discRadius };
		applySunNodePos(newSunPos);
		writtenSunPos = newSunPos;
		haveWrittenSunPos = true;

		sunPos = D3DXVECTOR4(blendedSun.x, blendedSun.y, blendedSun.z, 1.0f);
		sunDir = sunPos;
		writtenLightDir = NiPoint3(-blendedSun.x, -blendedSun.y, -blendedSun.z);
		dirLight->direction = writtenLightDir;
		haveWrittenLightDir = true;
	}
	else {
		if (haveWrittenLightDir) {
			dirLight->direction = gameLightDir;
			haveWrittenLightDir = false;
		}
		sunDir = dirLight->direction.toD3DXVEC4() * -1.0f;
		sunDir.w = 0.0f;
		D3DXVec4Normalize(&sunDir, &sunDir);
		sunDir.w = 1.0f;
	}

	// Outdoors by day the sun disc's position is followed instead; otherwise the position is mirrored below the horizon.
	const bool followSunDisc = GameState.isExterior && GameState.dayLight > 0.5;
	if (followSunDisc) sunDir = sunPos;
	else sunPos.z = -sunPos.z;

	// The same direction in clip space and in view space, for the screen-space effects.
	auto sunDirThrough = [&sunDir](D3DXVECTOR4& out, const D3DXMATRIX& transform) {
		D3DXVec4Transform(&out, &sunDir, &transform);
		D3DXVec4Normalize(&out, &out);
	};
	sunDirThrough(ShaderConst.ScreenSpaceLightDir, TheRenderManager->ViewProjMatrix);
	sunDirThrough(ShaderConst.ViewSpaceLightDir, TheRenderManager->ViewMatrix);

	ShaderConst.sunGlare = weather ? weather->GetSunGlare() / 255.0f : 0.5f;	// no weather: half glare

	// y: day by the sky's timetable (0/1, before smoothing); x: the smoothed daylight.
	D3DXVECTOR4& sunAmount = ShaderConst.SunAmount;
	sunAmount.y = GameState.isDayTime;
	GameState.isDayTime = smoothStep(0, 1, GameState.dayLight);
	sunAmount.x = GameState.isDayTime;

	const auto& sunLight = theSky->sunDirectional;
	StoreRgba(ShaderConst.sunColor, sunLight.r, sunLight.g, sunLight.b, ShaderConst.sunGlare);

	// The sun disc: its own sky colour when the sky asks for it, else the sunlight's.
	if (!Shaders.Sky->useSunDiskColor) ShaderConst.sunDiskColor = ShaderConst.sunColor;
	else StoreRgba(ShaderConst.sunDiskColor, theSky->SunColor.r, theSky->SunColor.g, theSky->SunColor.b, 1.0f);
	Shaders.Sky->UpdateMoonlight();	// UNOFFICIAL 2026-10-25 MoonBrightness: the night light (and sunColor) scaled; the sky's own colours keep the game's

	ShaderConst.windSpeed = theSky->windSpeed;

	StoreRgba(ShaderConst.fogColor, theSky->fogColor.r, theSky->fogColor.g, theSky->fogColor.b, 1.0f);
	StoreRgba(ShaderConst.horizonColor, theSky->Horizon.r, theSky->Horizon.g, theSky->Horizon.b, 1.0f);
	StoreRgba(ShaderConst.sunAmbient, theSky->sunAmbient.r, theSky->sunAmbient.g, theSky->sunAmbient.b, 1.0f);
	StoreRgba(ShaderConst.skyLowColor, theSky->SkyLower.r, theSky->SkyLower.g, theSky->SkyLower.b, 1.0f);
	StoreRgba(ShaderConst.skyColor, theSky->skyUpper.r, theSky->skyUpper.g, theSky->skyUpper.b, 1.0f);
	Shaders.Sky->UpdateFogSky();	// UNOFFICIAL 2026-10-27 VolumetricFog's copies of the three sky colours with the sky look in them

	// Fog: x near, y far, z glare, w power. Far as the sky has it, capped in interiors as the game does; near as the
	// sky has it unless that is negative or past the far plane (then 17% of the far distance).
	D3DXVECTOR4& fog = ShaderConst.fogData;
	const float skyFar = theSky->fogFarPlane, skyNear = theSky->fogNearPlane;
	const bool capInterior = !GameState.isExterior && (skyFar < 0 || skyFar > 163840);
	fog.y = capInterior ? 163840 : skyFar;
	fog.x = (skyNear < 0 || fog.y < skyNear) ? fog.y * 0.17 : skyNear;
	fog.z = ShaderConst.sunGlare;
	fog.w = theSky->fogPower;
	ShaderConst.fogDistance = D3DXVECTOR4(fog.x, fog.y, 1.0f, ShaderConst.sunGlare);

	updateClock.LogTime("ShaderManager::UpdateConstants for generic constants");

	// After a settings change: every effect and family re-reads its settings (on or off), and the sky glare
	// several shaders read whatever their own state.
	if (TheSettingManager->SettingsChanged) {
		for (const auto& entry : EffectsNames) (*entry.second)->UpdateSettings();
		for (const auto& entry : ShaderNames) (*entry.second)->UpdateSettings();
		if (Ortho) Ortho->UpdateSettings();
		sunAmount.w = TheSettingManager->GetSettingF("Shaders.Sky.Main", "GlareStrength");
		updateClock.LogTime("ShaderManager::UpdateSettings for shaders & effects");
	}

	TheTextureManager->TargetsFrame();	// UNOFFICIAL 2026-11-12 (memleak) idle targets: an effect switched on has its real buffers before it draws

	// Constants of what is on: the families, then the effects (each effect's time kept for the menu).
	for (const auto& entry : ShaderNames) {
		ShaderCollection* family = *entry.second;
		if (family->Enabled) family->UpdateConstants();
	}
	updateClock.LogTime("ShaderManager::UpdateConstants for shaders");

	for (const auto& entry : EffectsNames) {
		EffectRecord* record = *entry.second;
		if (!record->Enabled) { record->constantUpdateTime = 0; continue; }
		if (!record->Effect && record->PendingLazyLoad) record->LoadEffect();
		record->UpdateConstants();
		record->constantUpdateTime = updateClock.LogTime(record->Name);
	}
	// UNOFFICIAL 2026-10-20 (skyamb): Skylighting's constants while AmbientOcclusion is off too: AmbientLight hosts the sky test then
	// (AmbientOcclusion.h UpdateSkyConstants; with AmbientLight off as well the sky stays off, as before).
	if (!Effects.AmbientOcclusion->Enabled) Effects.AmbientOcclusion->UpdateSkyConstants();
	// UNOFFICIAL 2026-10-31 RT water: the water shaders' TESR_RTWaterData, the effect on or off (off: 0, the planar map).
	if (Effects.Reflections) Effects.Reflections->UpdateForwardConstants();

	// The skin, hair and grass shaders route their light and ambient terms through
	// TESR_PBRData (see Shaders/Includes/PBRScale.hlsl) and render black at a zero scale, so
	// these constants stay current whether or not the PBR collection is enabled.
	PBRShaders* const pbr = Shaders.PBR;
	if (!pbr->Enabled) pbr->UpdateConstants();

	// UNOFFICIAL 2026-10-18 sandport: the grass and leaf shaders read the sandstorm's wind whether or not it is on: off (or not
	// loaded), there is no storm, and they sway exactly as the game's.
	if (!Effects.Sandstorm->Enabled || !Effects.Sandstorm->Effect) Effects.Sandstorm->ClearWind();

	// Constants other effects borrow while their owner is off: the underwater effect reads the water family's.
	WaterShaders* const water = Shaders.Water;
	if (Effects.Underwater->Enabled && !water->Enabled) water->UpdateConstants();

	TheSettingManager->SettingsChanged = false;	// handled for this frame
	updateClock.LogTime("ShaderManager::UpdateConstants");
}


// Outdoors: between the night and the day value along the day/night curve. Indoors: the interior value.
float ShaderManager::GetTransitionValue(float dayValue, float nightValue, float interiorValue) {
	return GameState.isExterior ? std::lerp(nightValue, dayValue, GameState.transitionCurve) : interiorValue;
}


// True when the first Length bytes of a shader name are the given prefix (the name's own bytes, as before).
static bool ShaderNameBegins(const char* name, const char* prefix, size_t length) {
	return memcmp(name, prefix, length) == 0;
}

ShaderCollection* ShaderManager::GetShaderCollection(const char* shaderName) {

	// First match wins, so the order of these tests decides which collection a shader belongs to.
	if (ShaderNameBegins(shaderName, "WATER", 5)) return Shaders.Water;
	if (ShaderNameBegins(shaderName, "GRASS", 5)) return Shaders.Grass;
	if (ShaderNameBegins(shaderName, "ISHDR", 5) || ShaderNameBegins(shaderName, "HDR", 3)) return Shaders.Tonemapping; // tonemapping shaders have different names between New vegas and Oblivion
	if (ShaderNameBegins(shaderName, "PAR", 3)) return Shaders.POM;
	if (ShaderNameBegins(shaderName, "SKIN", 4)) return Shaders.Skin;
	// Hair (BSSM_3XLIGHTING_*) lives in the SM3 family, not HAIR*. Only SM3003 has a
	// replacement on disk; the rest resolve to no file and fall through to vanilla.
	if (ShaderNameBegins(shaderName, "SM3", 3)) return Shaders.PBR;
	// SpeedTree leaves. STLEAF001/003.vso are vs_3_0 replacements, so every leaf PS must have
	// a ps_3_0 replacement too: D3D9 rejects a 2.x VS paired with a 3.0 PS.
	if (ShaderNameBegins(shaderName, "STLEAF", 6)) return Shaders.PBR;
	if (ShaderNameBegins(shaderName, "SKY", 3)) return Shaders.Sky;
	// UNOFFICIAL lit particles and blood decals (NOLIGHT006/016/017.vso, NOLIGHTTEXVC.pso, GDECAL(S)); 2026-11-05 soft particles: the rest
	// of the NOLIGHT family too (Includes/NoLighting.hlsl), except the skinned NOLIGHT008-015.vso, which stay the game's.
	if (ShaderNameBegins(shaderName, "NOLIGHT", 7) || ShaderNameBegins(shaderName, "GDECAL", 6)) return Shaders.Particles;

	// Last, the families that list their shaders in a template table.
	if (Shaders.PBR->GetTemplate(shaderName).Name) return Shaders.PBR;
	if (Shaders.Terrain->GetTemplate(shaderName).Name) return Shaders.Terrain;
	return nullptr;	// none: the game's own shader stays
}

/*
* Every effect disposed and loaded again from its file (or cache).
*/
void ShaderManager::ReloadEffects() {
	for (const auto& entry : EffectsNames) {
		EffectRecord* record = *entry.second;
		const bool wantReload = record->Enabled || TheSettingManager->GetMenuShaderEnabled(record->Name);
		record->DisposeEffect();
		record->LazyLoadQueued = false;
		if (!wantReload && record->LazyLoadAllowed()) record->PendingLazyLoad = true;
		else record->LoadEffect();
	}
}

void ShaderManager::ProcessLazyEffectLoads() {
	for (const auto& entry : EffectsNames) {
		EffectRecord* effect = entry.second ? *entry.second : nullptr;
		if (!effect || !effect->Enabled || effect->IsLoaded() || !effect->PendingLazyLoad) continue;
		effect->DisposeEffect();
		const bool ok = effect->LoadEffect() && effect->IsLoaded();
		effect->LazyLoadQueued = false;
		effect->Enabled = ok;
		if (!ok) {
			TheSettingManager->SetMenuShaderEnabled(effect->Name, false);
			char failure[256];
			snprintf(failure, sizeof(failure), "Error: Couldn't enable effect %s", effect->Name);
			InterfaceManager->ShowMessage(failure);
			Logger::Log("%s", failure);
		}
	}
}

// UNOFFICIAL 2026-10-27 (user: still no grass shadows; from the 20:10 launch on, NVR's grass shaders were never loaded and the log said
// nothing): a shader the game creates while ShaderManager::Initialize is still registering the shader sets found its set missing and
// was silently left to the game. Those are kept here and loaded right after the sets exist (LoadEarlyShaders), before anything draws.
static bool ShaderSetsReady = false;
static std::vector<NiD3DVertexShader*> EarlyVertexShaders;
static std::vector<NiD3DPixelShader*> EarlyPixelShaders;

static void LoadEarlyShaders(ShaderManager* Manager) {
	ShaderSetsReady = true;
	if (EarlyVertexShaders.empty() && EarlyPixelShaders.empty()) return;
	Logger::Log("UNOFFICIAL shader sets ready: loading %u vertex and %u pixel shaders the game made before them",
		(unsigned)EarlyVertexShaders.size(), (unsigned)EarlyPixelShaders.size());
	for (NiD3DVertexShader* s : EarlyVertexShaders) Manager->LoadShader(s);
	for (NiD3DPixelShader* s : EarlyPixelShaders) Manager->LoadShader(s);
	EarlyVertexShaders.clear();
	EarlyPixelShaders.clear();
}

// A game shader NVR does not replace (or not yet): no records, switched off.
template <typename ShaderEx> static void LeaveToGame(ShaderEx* shader) {
	for (int variant = ShaderRecordType::Default; variant <= ShaderRecordType::Interior; variant++) shader->ShaderProg[variant] = NULL;
	shader->Enabled = false;
}

template <typename ShaderEx> static bool HasAnyRecord(ShaderEx* shader) {
	return shader->ShaderProg[ShaderRecordType::Default] || shader->ShaderProg[ShaderRecordType::Exterior] ||
		shader->ShaderProg[ShaderRecordType::Interior];
}

/*
* UNOFFICIAL 2026-10-25 (test only, bench warm slot: work\bench\deep-roadmap\multirun\README.md "Warm slot"): every replaced game
* shader of every collection compiled again from its .hlsl (ShaderRecord::LoadShader recompiles a shader whose preprocessed source
* changed, the cache answers the rest), the same way it was loaded at start (LoadShader: templates, interior records). Called at the
* frame's end (NiDX9Renderer__Do_EndFrame), never during a draw. A shader that no longer compiles keeps no record: the game's own draws.
*/
void GameEyesForgetRecords();	// Render.cpp (UNOFFICIAL 2026-11-09 the eye variant)
void ShaderManager::ReloadShaders() {
	auto timer = TimeLogger();
	GameEyesForgetRecords();
	unsigned vs = 0, ps = 0;
	for (const auto& Named : ShaderNames) {
		ShaderCollection* collection = Named.second ? *Named.second : nullptr;
		if (!collection) continue;
		std::vector<NiD3DVertexShaderEx*> vertex; vertex.swap(collection->VertexShaderList);
		std::vector<NiD3DPixelShaderEx*> pixel; pixel.swap(collection->PixelShaderList);
		for (NiD3DVertexShaderEx* s : vertex) { s->DisposeShader(); LoadShader(s); vs++; }
		for (NiD3DPixelShaderEx* s : pixel) { s->DisposeShader(); LoadShader(s); ps++; }
	}
	Logger::Log("RELOAD SHADERS: %u vertex and %u pixel shaders loaded again from their .hlsl", vs, ps);
	timer.LogTime("ShaderManager::ReloadShaders");
}

/*
* UNOFFICIAL 2026-11-12 ShaderFallback (core/ShaderFallback.h, ShaderRecord::LoadShader): at the end of every game shader's load. When
* that load made a template family lose an optional feature (a shader of it was too long for the driver on native Direct3D 9), the
* family's members made BEFORE the drop still hold the feature: ground with it next to ground without. They are loaded again here, as
* ReloadShaders does it (their shorter builds are in the cache by now: ShaderRecord.cpp FallbackPrepareFamily). A load in here may drop
* one more feature: the loop goes round again. Nothing dropped this session: two tests and out.
*/
static void ShaderFallbackAfterLoad(ShaderManager* manager) {
	if (!ShaderFallback::Reload && !ShaderFallback::Mask[ShaderFallback::Land]) return;
	// The C++ side follows what the land shaders hold: no depth copy and no shadow drop for a blend that is not compiled in
	// (TerrainShaders::UpdateSettings keeps it so afterwards; Wetness Effects: WetnessEffectsShaders::UpdateConstants).
	if (manager->Shaders.Terrain && ShaderFallback::Dropped(ShaderFallback::TerrainBlend, ShaderFallback::Land))
		manager->Shaders.Terrain->BlendingSettings.Enabled = false;
	static bool busy = false;
	if (busy || !ShaderFallback::Reload) return;	// (busy: a load below dropped one more; the loop below takes it)
	busy = true;
	auto timer = TimeLogger();
	GameEyesForgetRecords();
	unsigned loaded = 0;
	while (ShaderFallback::Reload) {
		const unsigned families = ShaderFallback::Reload;
		ShaderFallback::Reload = 0;
		for (const auto& Named : manager->ShaderNames) {
			ShaderCollection* collection = Named.second ? *Named.second : nullptr;
			if (!collection) continue;
			const auto affected = [&](const char* name) {
				return name && ((families >> (unsigned)ShaderFallback::FamilyOf(collection->GetTemplate(name).Name)) & 1u) != 0;
			};
			// taken out of the family's lists first: LoadShader puts each back
			std::vector<NiD3DVertexShaderEx*> vertex;
			std::vector<NiD3DPixelShaderEx*> pixel;
			for (NiD3DVertexShaderEx* s : collection->VertexShaderList) if (affected(s->Name)) vertex.push_back(s);
			for (NiD3DPixelShaderEx* s : collection->PixelShaderList) if (affected(s->Name)) pixel.push_back(s);
			for (NiD3DVertexShaderEx* s : vertex) {
				auto& members = collection->VertexShaderList;
				members.erase(std::remove(members.begin(), members.end(), s), members.end());
			}
			for (NiD3DPixelShaderEx* s : pixel) {
				auto& members = collection->PixelShaderList;
				members.erase(std::remove(members.begin(), members.end(), s), members.end());
			}
			for (NiD3DVertexShaderEx* s : vertex) { s->DisposeShader(); manager->LoadShader(s); loaded++; }
			for (NiD3DPixelShaderEx* s : pixel) { s->DisposeShader(); manager->LoadShader(s); loaded++; }
		}
	}
	busy = false;
	Logger::Log("ShaderFallback: %u shaders made before the drop loaded again without the dropped features", loaded);
	timer.LogTime("ShaderManager ShaderFallbackAfterLoad");
}

/*
* A game vertex shader's replacements: the generic record and the exterior/interior ones, each where its file exists.
* Returns the family's switch (false when the shader belongs to no family, or the sets are not made yet).
*/
bool ShaderManager::LoadShader(NiD3DVertexShader* Shader) {

	NiD3DVertexShaderEx* vertex = (NiD3DVertexShaderEx*)Shader;
	if (!ShaderSetsReady) {	// (UNOFFICIAL 2026-10-27, see LoadEarlyShaders)
		LeaveToGame(vertex);
		EarlyVertexShaders.push_back(Shader);
		Logger::Log("UNOFFICIAL shader %s made before Vegas Shaders' shader sets: loaded once they exist", vertex->Name ? vertex->Name : "?");
		return false;
	}
	ShaderCollection* collection = GetShaderCollection(vertex->Name);
	if (!collection) { LeaveToGame(vertex); return false; }

	const bool familyOn = collection->Enabled;
	ShaderTemplate tmpl = collection->GetTemplate(vertex->Name);

	// the generic record, then the exterior and interior ones (each may be absent)
	vertex->ShaderProg[ShaderRecordType::Default]  = (ShaderRecordVertex*)ShaderRecord::LoadShader(vertex->Name, NULL, tmpl);
	vertex->ShaderProg[ShaderRecordType::Exterior] = (ShaderRecordVertex*)ShaderRecord::LoadShader(vertex->Name, "Exteriors\\", tmpl);
	vertex->ShaderProg[ShaderRecordType::Interior] = (ShaderRecordVertex*)ShaderRecord::LoadShader(vertex->Name, "Interiors\\", tmpl);
	vertex->Enabled = familyOn;

	if (HasAnyRecord(vertex)) {	// listed in its family only when something replaced it
		collection->VertexShaderList.push_back(vertex);
		Logger::Log("Loaded %s Vertex Shader %s", collection->Name, vertex->Name);
	}
	ShaderFallbackAfterLoad(this);	// UNOFFICIAL 2026-11-12 ShaderFallback: a feature dropped while this one loaded
	return familyOn;
}


// 2026-11-12 (Puddles room): a "failed last time" note in the shader cache (a fallback copy newer than the full one) counts only while
// it is also newer than the sources it was built from (the template and the include named): after a shader change the full version
// is tried again. (A stale dry copy kept 20 land records dry after their water layer was made to fit.)
static bool FallbackNewerThanSources(const FILETIME& t, const char* templateName, const char* include) {
	const std::string dir = std::string(ShadersPath);
	const std::string sources[2] = { dir + (templateName ? templateName : "") + ".hlsl", dir + include };
	for (const std::string& src : sources) {
		WIN32_FILE_ATTRIBUTE_DATA a = {};
		if (GetFileAttributesExA(src.c_str(), GetFileExInfoStandard, &a) && CompareFileTime(&t, &a.ftLastWriteTime) <= 0) return false;
	}
	return true;
}

// 2026-11-12: a fallback copy used after the fuller version failed is often loaded from the cache unchanged, so its file time stays old
// (older than an edited source: FallbackNewerThanSources then says "try the full one again" at every start). Stamped now instead.
static void TouchCacheCopy(const char* sub, const char* name) {
	const std::string path = std::string(ShadersPath) + "Cache\\" + sub + name;
	HANDLE f = CreateFileA(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (f == INVALID_HANDLE_VALUE) return;
	FILETIME now;
	GetSystemTimeAsFileTime(&now);
	SetFileTime(f, NULL, NULL, &now);
	CloseHandle(f);
}

/*
* The pixel-shader version of the above.
*/
bool ShaderManager::LoadShader(NiD3DPixelShader* Shader) {

	NiD3DPixelShaderEx* pixel = (NiD3DPixelShaderEx*)Shader;
	if (!ShaderSetsReady) {	// (UNOFFICIAL 2026-10-27, see LoadEarlyShaders)
		LeaveToGame(pixel);
		EarlyPixelShaders.push_back(Shader);
		Logger::Log("UNOFFICIAL shader %s made before Vegas Shaders' shader sets: loaded once they exist", pixel->Name ? pixel->Name : "?");
		return false;
	}
	ShaderCollection* family = GetShaderCollection(pixel->Name);
	if (!family) { LeaveToGame(pixel); return false; }

	const bool familyOn = family->Enabled;
	ShaderTemplate tmpl = family->GetTemplate(pixel->Name);

	// generic, exterior, interior: each where its file exists
	static const char* const variantFolders[3] = { NULL, "Exteriors\\", "Interiors\\" };
	// 2026-11-12 Puddles (combined puddles + sun-GI test): with puddles AND the albedo buffer compiled in, SLS2027's main record ran out of
	// temp registers in game (it fits offline) and did not load at all: its objects fell back to the game's shader. A main record that
	// does not load with puddles compiled in is made again with the lean puddle path (PUDDLES_LEAN, Cache\PuddlesLean); its copy, newer than
	// the full one and than the sources, says the full one failed last time (the failed compile is not cached): straight to it then.
	static D3DXMACRO puddlesLean[3] = { { "PUDDLES_LEAN", "1" }, { "PUDDLES_NOMAP", "1" }, { NULL, NULL } };	// (map mode: the in-shader lean path for this record)
	const bool puddlesIn = TheSettingManager->GetSettingI("Shaders.Puddles.Status", "Enabled") && TheSettingManager->GetSettingI("Shaders.WetnessEffects.Status", "Enabled");
	bool leanFirst = false;
	if (puddlesIn) {
		const std::string cache = std::string(ShadersPath) + "Cache\\";
		WIN32_FILE_ATTRIBUTE_DATA lean = {}, full = {};
		const bool hasLean = GetFileAttributesExA((cache + "PuddlesLean\\" + pixel->Name).c_str(), GetFileExInfoStandard, &lean) != 0;
		const bool hasFull = GetFileAttributesExA((cache + pixel->Name).c_str(), GetFileExInfoStandard, &full) != 0;
		leanFirst = hasLean && (!hasFull || CompareFileTime(&lean.ftLastWriteTime, &full.ftLastWriteTime) > 0) &&
			FallbackNewerThanSources(lean.ftLastWriteTime, tmpl.Name, "Includes\\Wetness.hlsl");
	}
	for (int variant = ShaderRecordType::Default; variant <= ShaderRecordType::Interior; variant++)
		pixel->ShaderProg[variant] = variant == ShaderRecordType::Default && leanFirst ? nullptr :
			(ShaderRecordPixel*)ShaderRecord::LoadShader(pixel->Name, variantFolders[variant], tmpl);
	if (!pixel->ShaderProg[ShaderRecordType::Default] && puddlesIn) {
		pixel->ShaderProg[ShaderRecordType::Default] = (ShaderRecordPixel*)ShaderRecord::LoadShader(pixel->Name, NULL, tmpl, "PuddlesLean\\", puddlesLean);
		if (pixel->ShaderProg[ShaderRecordType::Default]) {
			if (!leanFirst) TouchCacheCopy("PuddlesLean\\", pixel->Name);
			Logger::Log("UNOFFICIAL Puddles: %s's main record did not fit with the full puddles: made with the lean path (PUDDLES_LEAN).", pixel->Name);
		}
	}
	{	// UNOFFICIAL 2026-11-14 full deferred renderer phase 0 (mode 2's lighting-free records)
		// (2026-11-18 DeferredStandalone) with no forward record and puddles in, the lean copy newer than the full one and the sources says the
		// full one failed last time (as the forward record's leanFirst above): straight to it, and its copy stamped when it was made again
		bool lightFreeLeanFirst = false;
		if (puddlesIn && !HasAnyRecord(pixel)) {
			const std::string cache = std::string(ShadersPath) + "Cache\\";
			WIN32_FILE_ATTRIBUTE_DATA lean = {}, full = {};
			const bool hasLean = GetFileAttributesExA((cache + LightFreeRecords::kLeanCache + pixel->Name).c_str(), GetFileExInfoStandard, &lean) != 0;
			const bool hasFull = GetFileAttributesExA((cache + LightFreeRecords::kCache + pixel->Name).c_str(), GetFileExInfoStandard, &full) != 0;
			lightFreeLeanFirst = hasLean && (!hasFull || CompareFileTime(&lean.ftLastWriteTime, &full.ftLastWriteTime) > 0) &&
				FallbackNewerThanSources(lean.ftLastWriteTime, tmpl.Name, "Includes\\Wetness.hlsl");
		}
		if (LightFreeRecords::Load(pixel, pixel->Name, tmpl, lightFreeLeanFirst) && !lightFreeLeanFirst) TouchCacheCopy(LightFreeRecords::kLeanCache, pixel->Name);
	}
	// (2026-11-15) the lamp pass may be compiled at the first record, before any Interior record handed DeferredLamps its lamp shape: take it here
	if (DeferredRenderer::On() && !DeferredLamps::LampFalloffOverride) DeferredLamps::LampFalloffOverride = PBRShaders::LampFalloffInteriorDefine();
	DeferredRenderer::Load(pixel, pixel->Name, tmpl);	// UNOFFICIAL 2026-11-14 full deferred renderer phase 2 ([Main.Main.Quality] DeferredRenderer; off: nothing)
	DeferredFoliage::Load(pixel, pixel->Name, tmpl);	// UNOFFICIAL 2026-11-14 phase 3 foliage ([Main.Main.Quality] DeferredFoliage; off: nothing)
	DeferredSkin::Load(pixel, pixel->Name, tmpl);	// UNOFFICIAL 2026-11-15 phase 4 skin ([Main.Main.Quality] DeferredSkin; off: nothing)
	DeferredTransparents::Hair::Load(pixel, pixel->Name, tmpl);	// UNOFFICIAL 2026-11-16 the game's blended hair's forward+ record ([Main.Main.Quality] DeferredHair; off: nothing)
	DeferredTransparents::Decals::Load(pixel, pixel->Name, tmpl);	// UNOFFICIAL 2026-11-25 fd-complete batch 6: bullet holes / blood forward+ ([Main.Main.Quality] DeferredDecals)
	pixel->Enabled = familyOn;

	if (HasAnyRecord(pixel)) {
		family->PixelShaderList.push_back(pixel);
		Logger::Log("Loaded %s Pixel Shader %s", family->Name, pixel->Name);
	}
	else if (DeferredRenderer::Records.count(pixel)) {	// (2026-11-18 DeferredStandalone: its deferred record only; listed so a reload or a family switch reaches it)
		family->PixelShaderList.push_back(pixel);
		Logger::Log("Loaded %s Pixel Shader %s (deferred record only: its forward record did not load)", family->Name, pixel->Name);
	}
	ShaderFallbackAfterLoad(this);	// UNOFFICIAL 2026-11-12 ShaderFallback: a feature dropped while this one loaded
	return familyOn;
}


void ShaderManager::GetNearbyLights(ShadowSceneLight* ShadowLightsList[], NiPointLight* LightsList[], NiSpotLight* SpotLightList[]) {
	// Native D3D9 fork (2026-11-28): no lamp shadows, so no shadow slots. The lamps in front of the player (or with the player inside
	// their reach) and whose whole reach is within 8000 units, nearest first, fill the tracked list (TrackedLightsMax); ShadowLightsList
	// stays empty (the caller cleared it). LightColor keeps its layout: the first ShadowCubeMapsScreen entries (the old shadow lamps)
	// stay zero, the tracked lamps follow.
	const D3DXVECTOR4 playerAt = Player->pos.toD3DXVEC4();
	TimeLogger lightsClock;

	std::multimap<float, ShadowSceneLight*> rankedLamps;	// (a multimap: two lamps at the same distance are both kept)
	for (NiTList<ShadowSceneLight>::Entry* node = SceneNode->lights.start; node; node = node->next) {
		if (!node->data || !node->data->sourceLight) continue;
		if (FlashlightLamp::Is(node->data->sourceLight)) continue;	// the flashlight's game lamp (core/FlashlightLamp.h)
		NiPointLight* lamp = node->data->sourceLight;
		const bool isCulled = lamp->m_flags & NiAVObject::NiFlags::APP_CULLED;
		const bool isLit = (lamp->Diff.r + lamp->Diff.g + lamp->Diff.b) * lamp->Dimmer > 5.0 / 255.0;
		if (BeatSeries::On) {	// BeatSeries: every lamp's on / off state for the main view this frame (read only)
			const unsigned mask = node->data->bIsEnabled;
			BeatSeries::Mix(BeatSeries::LampStateHash, BeatSeries::Item((uintptr_t)node->data, mask, (isCulled ? 1u : 0u) | (isLit ? 2u : 0u)));
			if (mask == 0xFF) BeatSeries::Add(BeatSeries::LampsOffForView);
			if (isCulled || !isLit) BeatSeries::Add(BeatSeries::LampsCulledOrDark);
		}
		if (isCulled || !isLit) continue;

		D3DXVECTOR4 toLamp = lamp->m_worldTransform.pos.toD3DXVEC4() - playerAt;
		D3DXVec4Normalize(&toLamp, &toLamp);
		const bool inFront = D3DXVec4Dot(&toLamp, &TheRenderManager->CameraForward) > 0.0f;
		const float lampDistance = lamp->GetDistance(&Player->pos);
		const float lampReach = lamp->Spec.r * LampReachMult;
		if ((inFront || lampDistance < lampReach) && (lampDistance + lampReach) < 8000.0f)
			rankedLamps.insert({ lampDistance, node->data });
	}

	memset(LightPosition, 0, sizeof(LightPosition));
	memset(LightColor, 0, sizeof(LightColor));

	// The only spot light is the player's flashlight, which the engine does not list: FlashlightEffect::UpdateConstants publishes
	// its SpotLightPosition/Direction/Color (one read of the bone for the cone and the cookie matrix), and it is the spot list.
	FlashlightEffect* const torch = Effects.Flashlight;
	torch->UpdateConstants();
	SpotLightList[0] = (torch->Enabled && torch->spotLightActive) ? torch->SpotLight : nullptr;

	int trackedSlot = 0;
	for (auto v = rankedLamps.begin(); v != rankedLamps.end() && trackedSlot < TrackedLightsMax; ++v) {
		NiPointLight* lamp = v->second->sourceLight;
		if (lamp->EffectType != NiDynamicEffect::EffectTypes::POINT_LIGHT) continue;
		D3DXVECTOR4 lampPos = lamp->m_worldTransform.pos.toD3DXVEC4();
		lampPos.w = lamp->Spec.r * LampReachMult;
		LightsList[trackedSlot] = lamp;
		LightPosition[trackedSlot] = lampPos;
		LightColor[ShadowCubeMapsScreen + trackedSlot] = D3DXVECTOR4(lamp->Diff.r, lamp->Diff.g, lamp->Diff.b, lamp->Dimmer);
		trackedSlot++;
	}
	for (int t = trackedSlot; t < TrackedLightsMax; t++) LightsList[t] = nullptr;

	lightsClock.LogTime("ShaderManager::GetNearbyLights");
}

// One effect drawn into a surface of its own: that surface is target, rendered and source buffer at once.
void ShaderManager::RenderEffectToRT(IDirect3DSurface9* renderTarget, EffectRecord* effect, bool clearRenderTarget, UINT techniqueIndex) {
	IDirect3DDevice9* const device = TheRenderManager->device;
	device->SetRenderTarget(0, renderTarget);
	PixelInspector::OwnTargetScope inspect(effect, renderTarget, techniqueIndex);	// UNOFFICIAL 2026-10-26 (pixel inspector)
	effect->Render(device, renderTarget, renderTarget, techniqueIndex, clearRenderTarget, renderTarget);
}


// UNOFFICIAL 2026-10-27 RenderScale v2: the chain's first step on its own, so TAAEffect::UpscaleAfterEffects can redraw both at full
// size after its upscale. In a rect frame (RenderRect::On) both draw into the rect (EffectRecord / ApplyViewport).
bool ShaderManager::PostTonemapNeedsNormals() {
	auto renders = [](EffectRecord* e) { return e && e->Enabled && e->Effect && e->ShouldRender(); };
	if (renders(Effects.Debug)) return true;
	if (renders(Effects.Snow) && Effects.Snow->Technique() == 2) return true;
	return false;
}

bool ShaderManager::PostTonemapNeedsViewModelDepth() {
	VolumetricSmoke::SyncFrame();
	if (Effects.VolumetricSmoke && Effects.VolumetricSmoke->Effect && Effects.VolumetricSmoke->ShouldRender() &&
		TheSettingManager->GetSettingI("Main.GunFX.Main", "VolumetricSmokeTest") != 4)
		return true;
	auto renders = [](EffectRecord* e) { return e && e->Enabled && e->Effect && e->ShouldRender(); };
	if (renders(Effects.Snow) && Effects.Snow->Technique() == 2) return true;
	return false;
}

bool ShaderManager::PostUpscaleNeedsDepth(bool beforeLuma) {
	if (beforeLuma && avglumaRequired) return true;
	if (PostTonemapNeedsNormals() || PostTonemapNeedsViewModelDepth()) return true;
	auto renders = [](EffectRecord* e) { return e && e->Enabled && e->Effect && e->ShouldRender(); };
	if (renders(Effects.Rain) || renders(Effects.Snow) || GpuParticles::Wanted() ||
		renders(Effects.HeatHaze) || renders(Effects.BarrelHaze) || renders(Effects.DepthOfField) ||
		renders(Effects.Bodycam))
		return true;
	if (renders(Effects.Sharpening) && Effects.Sharpening->Constants.Data.z > 0.0f) return true;
	if (renders(Effects.SkyDither) && Effects.SkyDither->Constants.Data.y > 0.0f) return true;
	if (renders(Effects.SMAA) && Effects.SMAA->Settings.Main.EdgeDetection >= SMAAEffect::INPUT_DEPTH) {
		bool runsWithTaa = !Effects.TAA || !Effects.TAA->Enabled;
		if (!runsWithTaa) {
			SettingManager::Configuration::ConfigNode node;
			runsWithTaa = TheSettingManager->Config.FillNode(&node, "Shaders.SMAA.Main", "WithTAA") && node.BoolValue;
		}
		if (runsWithTaa) return true;
	}
	return false;
}

void ShaderManager::RenderDepthAndNormals(IDirect3DSurface9* RenderTarget, bool needNormals) {
	IDirect3DDevice9* const Device = TheRenderManager->device;
	ReShadeIntegration::MsaaDepthGuard msaaGuard(Device);	// D3D9 forbids pairing single-sampled depth/normals RTs with an MSAA depth-stencil
	static GpuTimer depthTimer("Depth combine");
	static GpuTimer normalsTimer("Normal reconstruction");
	auto bindFrameQuad = [&] { Device->SetStreamSource(0, FrameVertex, 0, sizeof(FrameVS)); };
	bindFrameQuad();
	Device->SetFVF(FrameFVF);	// the full-screen quad for both passes
	NormalsEffect* const normals = Effects.Normals;
	CombineDepthEffect* const depth = Effects.CombineDepth;
	if (!needNormals) {
		{
			GpuProfileScope gpu(depthTimer, Device);
			RenderEffectToRT(depth->Textures.CombinedDepthSurface, depth, false);
		}
		Device->SetRenderTarget(0, RenderTarget);
		if (RenderRect::Active()) bindFrameQuad();
		return;
	}
	const bool mergeWanted = CapturedNormals::MergeWanted() && !TAAEffect::UpscaledBeforeEffects();
	const bool smoothOn = TheSettingManager->SettingsMain.Main.SmoothNormals > 0 && normals->Enabled && normals->Effect && normals->ShouldRender();
	const bool allowInlineMerge = mergeWanted && !smoothOn;
	// When the normals pass would run anyway, try producing depth and normals in one draw.
	bool mergedNormals = false;
	bool inlineMerged = false;
	{
		GpuProfileScope gpu(depthTimer, Device);
		if (normals->Enabled && normals->Effect && normals->ShouldRender())
			mergedNormals = depth->RenderWithNormals(Device, normals->Textures.NormalsSurface, allowInlineMerge, &inlineMerged);
		if (!mergedNormals) RenderEffectToRT(depth->Textures.CombinedDepthSurface, depth, false);
	}
	{
		GpuProfileScope gpu(normalsTimer, Device);
		if (!mergedNormals) {
			normals->inlineMergeAllowed = allowInlineMerge;
			normals->inlineMerged = false;
			RenderEffectToRT(normals->Textures.NormalsSurface, normals, false);
			inlineMerged = normals->inlineMerged;
			normals->inlineMergeAllowed = false;
		}
		// UNOFFICIAL 2026-10-23 (sharednormals; [Main.Main.Quality] SmoothNormals): the buffer smoothed in place, once, for every reader.
		Effects.Normals->RenderSmooth(Device);
		// UNOFFICIAL 2026-10-28 [Main.Main.Quality] CapturedNormals (core/CapturedNormals.h): the surfaces' own smooth normals written into
		// the buffer, for every reader. Not after an upscale to the screen (the normals were drawn at the internal resolution).
		if (mergeWanted && !inlineMerged)
			CapturedNormals::MergeIntoNormals(Device, Effects.Normals->Textures.NormalsSurface, Effects.CombineDepth->Textures.CombinedDepthTexture);
		Device->SetRenderTarget(0, RenderTarget);	// the caller's target back
	}
	if (RenderRect::Active()) bindFrameQuad();	// the rect quad (ApplyViewport) does not outlive this
}

void ShaderManager::RenderEffectsPreTonemapping(IDirect3DSurface9* RenderTarget) {
	// UNOFFICIAL 2026-11-11 (the "black stain", core/DrawState.h): nothing below is one of the game's object draws, so no pixel-constant
	// upload in here is "the game writing over the lamp registers": ManyLamps / LandLamps leave them alone (many effects draw their D3DX
	// passes themselves, not through EffectRecord::Render).
	SharedDrawState::OwnPass ownPass;
	SkyProjection::Join();	// UNOFFICIAL 2026-11-03 SkyOnWorker: every effect below may read the sky's results (some copy them by name)
	// UNOFFICIAL 2026-10-30 DLSS Ray Reconstruction (core/Upscaler.h; off by default: nothing changes): once a frame, before anything below
	// (the RT point first of all), last frame's RR result becomes what the RT effects' denoisers go by this frame (RayReconstructionWantsRaw),
	// and this frame's starts at "not run". (Before the early returns: a frame without the chain ran no RR either.)
	Upscaler::RayReconstructionFrameBegin();
	// Nothing while NVR is switched off, before a cell exists, or under a terminal/lockpick screen once its background is ready.
	if (!TheSettingManager->SettingsMain.Main.RenderEffects || !Player->parentCell) return;
	if (GameState.OverlayIsOn && TESMain::IsMenuBackgroundReady()) return;
	// UNOFFICIAL 2026-10-30 DLSS Ray Reconstruction (review): the frame's plan for the RR point, before the RT point and every RT denoiser
	// that asks Upscaler::RayReconstructionWantsRaw (false with RayReconstruction off: nothing changes).
	TAAEffect::RayReconstructionPlanned();

	TimeLogger chainClock;
	static CpuTimer preTonemapCpuTimer("Pre-tonemap chain (CPU)");
	CpuProfileScope preTonemapCpu(preTonemapCpuTimer);

	// UNOFFICIAL 2026-11-02 the chain itself: the step table in core/EffectChain.cpp (one place for the order). The context carries
	// what the steps share (the locals that were here) and ends the frame chain / restores AO and BounceLight when this returns.
	ChainContext ctx;
	ctx.Manager = this;
	ctx.Device = TheRenderManager->device;
	ctx.RenderTarget = RenderTarget;
	ctx.SourceSurface = TheTextureManager->SourceSurface;
	ctx.RenderedSurface = TheTextureManager->RenderedSurface;
	EffectChain::Run(this, EffectChain::PreTonemap, ctx);

	chainClock.LogTime("ShaderManager::RenderEffectsPreTonemapping");
}


// For A/B runs: the Performance and ReducedQuality switches in one log line, written when the F10 profile starts and
// again whenever one of them changes while it runs, so each stretch of timings can be matched to its settings.
// Lists whatever the defaults file has in those two sections, so new switches show up without touching this.
// UNOFFICIAL (2026-10-11): the game's active image-space effects (TES::activeIMODs: fades, night eye, chem tints, the
// wait-menu fade), logged with F10. For a screen tint or glare that stays when every NVR effect is off: the game's own
// final shader blends these in, so a stuck one shows here. The instance layout is not known, so each instance is named by
// its vtable, the image-space modifier form it points at is found by scanning its first words for a readable form of that
// type, and its first 12 words are dumped for decoding.
static const char* ImageSpaceInstanceKind(UInt32 vtable) {	// vtables from nvse/class_vtbls.h (kVtbl_ImageSpaceModifierInstance*)
	switch (vtable) {
	case 0x102D12C: return "form";
	case 0x102D2A4: return "DOF";
	case 0x102D36C: return "radial blur";
	case 0x102D454: return "radial blur (DRB)";
	case 0x102D1CC: return "base";
	default: return "unknown";
	}
}

static void LogActiveImageSpaceEffects() {
	if (!Tes) return;
	int count = 0;
	for (TList<void>::Entry* entry = &Tes->activeIMODs.First; entry && count < 32; entry = entry->next) {
		UInt32* instance = (UInt32*)entry->item;
		if (!instance || IsBadReadPtr(instance, 12 * sizeof(UInt32))) continue;
		count++;
		UInt32 formID = 0, formOffset = 0;
		for (UInt32 k = 1; k < 12 && !formID; k++) {
			TESForm* form = (TESForm*)instance[k];
			if (form && !IsBadReadPtr(form, sizeof(TESForm)) && form->formType == TESForm::FormType::kFormType_ImageSpaceModifier) {
				formID = form->refID;
				formOffset = k * 4;
			}
		}
		char words[12 * 9 + 1] = {};
		for (int k = 0; k < 12; k++) sprintf_s(words + k * 9, 10, "%08X ", instance[k]);
		Logger::Log("IMAGESPACE active %d: %s instance %p, IMOD form %08X (at +%02X) | %s", count, ImageSpaceInstanceKind(instance[0]),
			(void*)instance, formID, formOffset, words);
	}
	Logger::Log("IMAGESPACE %d active image-space effect(s) (the game's fades, night eye, chem and weather tints)", count);
}

static void LogActiveSwitches(bool force) {
	static std::string lastLine;
	static const char* sections[][2] = { { "Main.Main.Performance", "performance" }, { "Main.Main.ReducedQuality", "reduced quality" },
		{ "Shaders.Terrain.Parallax", "terrain parallax" },
		{ "Shaders.BounceLight.Status", "bounce light" }, { "Shaders.BounceLight.Main", "bounce light" },
		{ "Shaders.Particles.Status", "lit particles" }, { "Shaders.Particles.Main", "lit particles" } };
	typedef SettingManager::Configuration Config;
	std::string line;	// " <section>: key=value key=value | <section>: ..."
	Config::SettingList nodes;
	for (auto& section : sections) {
		TheSettingManager->Config.FillSettings(&nodes, section[0]);
		std::sort(nodes.begin(), nodes.end());
		if (!line.empty()) line += " |";
		line += " ";
		line += section[1];
		line += ":";
		for (const Config::ConfigNode& node : nodes) {
			char value[96];
			switch (node.Type) {	// the typed value, so the line does not depend on how Value was formatted
			case Config::NodeType::Boolean: strcpy(value, node.BoolValue ? "on" : "off"); break;
			case Config::NodeType::Integer: sprintf(value, "%d", node.IntValue); break;
			case Config::NodeType::Float: sprintf(value, "%g", node.FloatValue); break;
			default: strcpy(value, node.Value); break;
			}
			line += " ";
			line += node.Key;
			line += "=";
			line += value;
		}
	}
	if (!force && line == lastLine) return;
	// Close the frame-time window at the change, so no FRAME TIMES line mixes frames from before and after.
	if (!force) TheFrameTimeMonitor().Flush();
	lastLine = line;
	Logger::Log("SWITCHES%s", line.c_str());
}

/*
* The post-tonemap chain, once a frame (and before it the per-frame bookkeeping: session log, F10 profile, frame interval).
*/
void ShaderManager::RenderEffects(IDirect3DSurface9* RenderTarget) {
	SharedDrawState::OwnPass ownPass;	// UNOFFICIAL 2026-11-11 (as RenderEffectsPreTonemapping: the effects' constants are their own)
	SkyProjection::Join();	// UNOFFICIAL 2026-11-03 SkyOnWorker (as RenderEffectsPreTonemapping)
	VolumetricSmoke::SyncFrame();   // the smoke is fetched once a frame (VolumetricSmoke::Fetch)
	SessionLog::OnFrame();	// UNOFFICIAL 2026-11-01: heartbeat, cell / weather / loading lines, setting changes, the frame journal switch (SessionLog.h)
	{	// UNOFFICIAL 2026-10-31 register-clash guard: the total once, 300 frames into the first loaded game (the startup shaders are in; core/RegisterClash.h)
		static unsigned clashFrames = 0;
		if (Player && Player->parentCell && clashFrames < 300 && ++clashFrames == 300) RegisterClash::Summary();
	}
	// F10 profiling toggle and the frame interval run before the RenderEffects check, so an
	// effects-off run still logs its real frame time for comparison. This is the last NVR call
	// of the frame, after the pre-tonemap chain, so the toggle takes effect from the next frame.
	static CpuTimer frameIntervalTimer("Frame interval (CPU)");
	if (Player->parentCell && !InterfaceManager->IsActive(Menu::kMenuType_Loading) && Global->OnKeyDown(0x44)) {
		GpuTimer::Enabled = !GpuTimer::Enabled;
		Logger::Log("GPU PROFILE P78 test (forward quality + culling + lamp trims) %s (F10), effects %s, D3D9 runtime: %s", GpuTimer::Enabled ? "enabled" : "paused",
			TheSettingManager->SettingsMain.Main.RenderEffects ? "on" : "OFF", TheRenderManager->D3D9RuntimeDescription());
		LogActiveImageSpaceEffects();
		if (!GpuTimer::Enabled) TheFrameTimeMonitor().Flush(); // report the frames collected so far
		else LogActiveSwitches(true);
	}
	if (GpuTimer::Enabled) {
		static unsigned switchCheckFrame = 0;
		if (++switchCheckFrame >= 30) { switchCheckFrame = 0; LogActiveSwitches(false); }
		// Frames within three seconds of a cell change or loading screen are counted separately: the
		// hitches there are expected (streaming), the ones in steady play are what hurt the 1% lows.
		static TESObjectCELL* lastCell = nullptr;
		static unsigned framesSinceTransition = 1000;
		TESObjectCELL* cell = Player ? Player->parentCell : nullptr;
		if (cell != lastCell || InterfaceManager->IsActive(Menu::kMenuType_Loading)) { lastCell = cell; framesSinceTransition = 0; }
		else framesSinceTransition++;
		const double interval = frameIntervalTimer.Tick();
		if (interval > 0.0) TheFrameTimeMonitor().Add(interval, framesSinceTransition < 180);
	}
	// Nothing while NVR is off, before a cell exists, or under a terminal/lockpick screen (the effects would show through it).
	if (!TheSettingManager->SettingsMain.Main.RenderEffects || !Player->parentCell || GameState.OverlayIsOn) return;

	TimeLogger chainClock;
	static CpuTimer postChainCpuTimer("Post chain (CPU)");
	CpuProfileScope postChainCpu(postChainCpuTimer);

	// The scene camera as the game left it, for the post-tonemap effects.
	TheRenderManager->UpdateSceneCameraData();
	TheRenderManager->SetupSceneCamera();

	static GpuTimer imageAdjustTimer("Image adjust + debug");
	// UNOFFICIAL 2026-11-02 the chain itself: the step table in core/EffectChain.cpp (one place for the order). The context carries
	// what the steps share (the locals that were here) and ends the frame chain when this returns.
	ChainContext ctx;
	ctx.Manager = this;
	ctx.Device = TheRenderManager->device;
	ctx.RenderTarget = RenderTarget;
	ctx.SourceSurface = TheTextureManager->SourceSurface;
	ctx.RenderedSurface = TheTextureManager->RenderedSurface;
	ctx.imageAdjustTimer = &imageAdjustTimer;
	EffectChain::Run(this, EffectChain::PostTonemap, ctx);

	chainClock.LogTime("ShaderManager::RenderEffects");
}

// The registered effect / family of that name, null when there is none.
EffectRecord* ShaderManager::GetEffectByName(const char* effectName) {
	const auto found = EffectsNames.find(effectName);
	return found == EffectsNames.end() ? nullptr : *found->second;
}

ShaderCollection* ShaderManager::GetShaderCollectionByName(const char* collectionName) {
	const auto found = ShaderNames.find(collectionName);
	return found == ShaderNames.end() ? nullptr : *found->second;
}

/*
* Writes the settings corresponding to the shader/effect name, to switch it between enabled/disabled.*
* Also creates or deletes the corresponding Effect Record.
*/
void ShaderManager::SwitchShaderStatus(const char* shaderName) {
	IsMenuSwitch = true;	// (true only while the switch is made)

	// An effect or a family flips itself (loading what it needs); its new state is stored as the menu's.
	const bool wasMenuOn = TheSettingManager->GetMenuShaderEnabled(shaderName);
	bool nowOn;
	if (EffectRecord* effect = GetEffectByName(shaderName)) {
		if (effect->Enabled != wasMenuOn) {
			if (wasMenuOn) {
				effect->Enabled = false;
				if (!effect->IsLoaded()) effect->LazyLoadQueued = false;
				nowOn = false;
			}
			else {
				effect->Enabled = false;
				nowOn = effect->SwitchEffect();
			}
		}
		else nowOn = effect->SwitchEffect();
	}
	else if (ShaderCollection* family = GetShaderCollectionByName(shaderName)) nowOn = family->SwitchShader();
	else nowOn = !wasMenuOn;

	// UNOFFICIAL: a menu entry with only settings (Shaders.<Name>.Status Enabled, e.g. ContactHardening, which
	// ShadowManager reads each frame) just flips its setting.
	// SetMenuShaderEnabled picks the setting (Status, or [Shaders.<Name>.Main] Enabled for Cloth/CloudShadows; none for Foliage).
	TheSettingManager->SetMenuShaderEnabled(shaderName, nowOn);
	IsMenuSwitch = false;
}

// Sets a custom constant (one a shader declared but NVR does not feed); names no shader declared are ignored.
void ShaderManager::SetCustomConstant(const char* constantName, D3DXVECTOR4 value) {
	const auto found = CustomConst.find(std::string(constantName));
	if (found != CustomConst.end()) found->second = value;
}


bool FrameChain::Owns(IDirect3DSurface9* renderTarget, IDirect3DSurface9* renderedSurface) {
	const bool owns = Active && renderTarget == GameTarget && renderedSurface == TheTextureManager->RenderedSurface;
	if (owns) ReclaimFinal();
	return owns;
}

// The predicted last effect wrote the finished image into the game target, but another effect is
// about to render after it. Put the image back where the chain expects it (Surf[Current]) so that
// effect samples the right thing; a wrong prediction costs one copy instead of a wrong image.
void FrameChain::ReclaimFinal() {
	if (!FinalWritten) return;
	TheRenderManager->device->StretchRect(GameTarget, NULL, Surf[Current], NULL, D3DTEXF_NONE);
	FinalWritten = false;
	FinalEffect = nullptr;
}

// Point the TESR_RenderedBuffer slot at the current image. Effect samplers follow the slot
// (TextureRecord::TextureRef), so this is all a swap needs.
void FrameChain::Publish() {
	TheTextureManager->RenderedTexture = Tex[Current];
	TheTextureManager->RenderedSurface = Surf[Current];
}

bool FrameChain::EnsureTexture(Pair& pair, int slot) {
	if (pair.Texture[slot]) return true;
	if (FAILED(TheRenderManager->device->CreateTexture(pair.Width, pair.Height, 1, D3DUSAGE_RENDERTARGET, pair.Format,
		D3DPOOL_DEFAULT, &pair.Texture[slot], NULL)) || FAILED(pair.Texture[slot]->GetSurfaceLevel(0, &pair.Surface[slot]))) {
		if (pair.Surface[slot]) { pair.Surface[slot]->Release(); pair.Surface[slot] = nullptr; }
		if (pair.Texture[slot]) { pair.Texture[slot]->Release(); pair.Texture[slot] = nullptr; }
		Logger::Log("[ERROR] Frame chain: could not create a %ux%u target (format %u); using copies.", pair.Width, pair.Height, pair.Format);
		return false;
	}
	return true;
}

bool FrameChain::Begin(IDirect3DSurface9* gameTarget) {
	if (Active) End();
	FinalEffect = nullptr;
	FinalWritten = false;
	if (!gameTarget || TheSettingManager->SettingsMain.Main.DisableFrameChain) return false;
	IDirect3DDevice9* Device = TheRenderManager->device;
	D3DSURFACE_DESC desc = {};
	if (FAILED(gameTarget->GetDesc(&desc)) || desc.MultiSampleType != D3DMULTISAMPLE_NONE) return false;

	// One set of NVR textures per target format (pre-tonemap HDR and post-tonemap LDR).
	int index = -1;
	for (int i = 0; i < 2 && index < 0; i++) {
		const Pair& pair = Pairs[i];
		if (pair.Format == desc.Format && pair.Width == desc.Width && pair.Height == desc.Height) index = i;
	}
	for (int i = 0; i < 2 && index < 0; i++) {
		if (Pairs[i].Format == D3DFMT_UNKNOWN) {
			Pairs[i].Format = desc.Format;
			Pairs[i].Width = desc.Width;
			Pairs[i].Height = desc.Height;
			index = i;
		}
	}
	if (index < 0) return false; // a third format: stay on the legacy path rather than churn
	Pair& pair = Pairs[index];

	// Use the game target itself as one buffer when it is a texture level (not the back buffer).
	// Single-level only: NVR's own buffers have no mip chain, and effects that sample the rendered
	// buffer at reduced size (average luma, bloom downsample) must not pick up stale mip levels.
	IDirect3DTexture9* gameTexture = nullptr;
	const bool useGameTexture = !TheSettingManager->SettingsMain.Main.DisableChainGameTexture &&
		SUCCEEDED(gameTarget->GetContainer(IID_IDirect3DTexture9, (void**)&gameTexture)) && gameTexture &&
		gameTexture->GetLevelCount() == 1;
	if (useGameTexture) {
		if (!EnsureTexture(pair, 0)) { gameTexture->Release(); return false; }
		Tex[0] = gameTexture;	Surf[0] = gameTarget;
		Tex[1] = pair.Texture[0]; Surf[1] = pair.Surface[0];
		GameTexture = gameTexture;
	}
	else {
		if (gameTexture) { gameTexture->Release(); gameTexture = nullptr; }
		if (!EnsureTexture(pair, 0) || !EnsureTexture(pair, 1)) return false;
		if (FAILED(Device->StretchRect(gameTarget, NULL, pair.Surface[0], NULL, D3DTEXF_NONE))) return false;
		Tex[0] = pair.Texture[0]; Surf[0] = pair.Surface[0];
		Tex[1] = pair.Texture[1]; Surf[1] = pair.Surface[1];
	}

	static bool reported[2][2] = {};
	if (!reported[index][useGameTexture]) {
		Logger::Log("UNOFFICIAL frame chain: %ux%u format %u, %s.", desc.Width, desc.Height, desc.Format,
			useGameTexture ? "game target used as a chain buffer (no seed copy)" : "two Vegas Shaders buffers (seed copy)");
		reported[index][useGameTexture] = true;
	}

	Current = 0;
	SavedTexture = TheTextureManager->RenderedTexture;
	SavedSurface = TheTextureManager->RenderedSurface;
	GameTarget = gameTarget;
	Active = true;
	Publish();
	return true;
}

void FrameChain::Commit() {
	if (!Active) return;
	Writes++; LastWrite = 1;	// UNOFFICIAL 2026-10-26 (pixel inspector)
	Current ^= 1;
	Publish();
}

void FrameChain::Sync() {
	if (!Active) return;
	Writes++; LastWrite = 3;	// UNOFFICIAL 2026-10-26 (pixel inspector): the effect then draws into the game target
	ReclaimFinal();
	IDirect3DDevice9* Device = TheRenderManager->device;
	if (Surf[Current] == GameTarget) {
		// The game target already holds the image; move the current image to the other buffer
		// so the legacy path does not sample the texture it renders into.
		Device->StretchRect(GameTarget, NULL, Surf[Current ^ 1], NULL, D3DTEXF_NONE);
		Current ^= 1;
		Publish();
	}
	else
		Device->StretchRect(Surf[Current], NULL, GameTarget, NULL, D3DTEXF_NONE);
}

void FrameChain::End() {
	if (!Active) return;
	IDirect3DDevice9* Device = TheRenderManager->device;
	{
		// Shows whether a chain ends on the wrong buffer (~0 ms when it does not): the HDR chain (game
		// texture) copies when its pass count is odd, the LDR chain (back buffer) unless its last pass
		// wrote the game target itself (FinalWritten).
		static GpuTimer endCopyTimers[2] = { GpuTimer("  Chain end copy (HDR)"), GpuTimer("  Chain end copy (LDR)") };
		GpuProfileScope gpu(endCopyTimers[GameTexture ? 0 : 1], Device);
		if (Surf[Current] != GameTarget && !FinalWritten)
			Device->StretchRect(Surf[Current], NULL, GameTarget, NULL, D3DTEXF_NONE);
	}
	FinalEffect = nullptr;
	FinalWritten = false;
	Device->SetRenderTarget(0, GameTarget);
	TheTextureManager->RenderedTexture = SavedTexture;
	TheTextureManager->RenderedSurface = SavedSurface;
	if (GameTexture) { GameTexture->Release(); GameTexture = nullptr; }
	Tex[0] = Tex[1] = nullptr;
	Surf[0] = Surf[1] = nullptr;
	Active = false;
	GameTarget = nullptr;
}
