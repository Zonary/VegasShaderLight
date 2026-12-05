#include "Reflections.h"
#include "../../core/TemporalBackbone.h"	// UNOFFICIAL 2026-11-01 SharedNoise
#include "../../core/GpuProfiler.h"
#include "../../core/ReflMaterial.h"
#include "../../core/FlashlightLamp.h"	// UNOFFICIAL 2026-11-04
#include "../../core/DxvkCompute.h"	// UNOFFICIAL 2026-10-25 (NVR DXVK)
#include "../../core/RenderRect.h"	// UNOFFICIAL 2026-10-27 RenderScale v2
#include "../../core/ObjectMotion.h"	// UNOFFICIAL 2026-10-29 ObjectMotion (Temporal's motion input)
#include "../../core/CapturedNormals.h"	// UNOFFICIAL 2026-10-31 MaterialBufferRoughness (the D3D9 effect's material copy)
#include "../../core/GlassMask.h"	// UNOFFICIAL 2026-10-29 glass reflections
#include "../../core/WeaponMask.h"	// UNOFFICIAL 2026-11-09 the weapon's own pixels of the first-person model (weapon reflections, not the hands)
#include "../PBR/PBR.h"	// (the metal settings for MirrorLampHighlight)
#include "../CoverMap/CoverMap.h"	// 2026-11-19 WetWorld persistent puddles handoff
#include "../../core/FlashlightDeferred.h"	// UNOFFICIAL 2026-11-07 (perf-reflfix2) KeepFlashlight / MirrorLampHighlight (the composite)
#include "../../core/Paths.h"	// UNOFFICIAL 2026-11-08 (perf-reflfix4) the shader files' check (LogReflShaderFiles)
#include "../../core/FdIndirect.h"	// UNOFFICIAL 2026-11-15 DeferredReflections (full deferred renderer, phase 6: docs/next/FD-GI-RESULTS.md)
#include <fstream>
#include <iterator>
#include <string>

namespace {
	// UNOFFICIAL 2026-11-15 DeferredReflections ([Main.Main.Quality], live, test only; core/FdIndirect.h): while the deferred renderer runs with
	// it on, every pass of this effect (D3D9 and Vulkan) reads the G-buffer's normal-mapped shading normal
	// where TESR_NormalsBuffer shows the captured surface. Off: normals itself. (2026-11-18: DeferredBumpedNormals gives the same normals.)
	IDirect3DBaseTexture9* FdReflNormals(IDirect3DDevice9* d, IDirect3DBaseTexture9* normals) {
		if (!normals || !(FdIndirect::ReflectionsOn() || FdIndirect::BumpedNormalsOn())) return normals;
		std::string depthName = "TESR_DepthBuffer";
		IDirect3DBaseTexture9** depth = TheTextureManager->GetTextureSlotByName(depthName);
		return FdIndirect::ShadingNormals(d, normals, depth ? *depth : nullptr);
	}
}

void ReflectionsEffect::UpdateSettings() {
	// UNOFFICIAL 2026-10-18: the frames drawn with the settings that are about to be replaced. 2026-10-19: only while the F10
	// profile runs (as the 240-frame report): every settings change reruns this, so dragging a menu slider wrote dozens of lines.
	if (GpuTimer::Enabled) ReportHistory("settings changed");
	const char* section = "Shaders.Reflections.Main";
	Settings.GroundSheen = std::clamp(TheSettingManager->GetSettingF(section, "GroundSheen"), 0.0f, 2.0f);
	Settings.RainWetness = std::clamp(TheSettingManager->GetSettingF(section, "RainWetness"), 0.0f, 2.0f);
	Settings.InteriorFloors = std::clamp(TheSettingManager->GetSettingF(section, "InteriorFloors"), 0.0f, 2.0f);
	Settings.Roughness = std::clamp(TheSettingManager->GetSettingF(section, "Roughness"), 0.02f, 1.0f);
	Settings.Mirror = std::clamp(TheSettingManager->GetSettingF(section, "Mirror"), 0.0f, 1.0f);	// UNOFFICIAL 2026-11-05
	Settings.MirrorSmoothOnly = TheSettingManager->GetSettingI(section, "MirrorSmoothOnly") != 0;	// UNOFFICIAL 2026-11-06	// UNOFFICIAL 2026-11-05
	Settings.KeepFlashlight = TheSettingManager->GetSettingI(section, "KeepFlashlight") != 0;	// UNOFFICIAL 2026-11-07 (perf-reflfix2)
	// UNOFFICIAL 2026-11-08 (perf-reflfix3) a missing key reads 0 = the lamp highlights gone on mirrors (the default); NaN: as before (1)
	Settings.MirrorLampHighlight = TheSettingManager->GetSettingF(section, "MirrorLampHighlight");
	Settings.MirrorLampHighlight = Settings.MirrorLampHighlight == Settings.MirrorLampHighlight ? std::clamp(Settings.MirrorLampHighlight, 0.0f, 1.0f) : 1.0f;
	Settings.WetRoughness = std::clamp(TheSettingManager->GetSettingF(section, "WetRoughness"), 0.02f, 1.0f);
	Settings.MaxDistance = std::clamp(TheSettingManager->GetSettingF(section, "MaxDistance"), 200.0f, 20000.0f);
	Settings.Steps = std::clamp(TheSettingManager->GetSettingI(section, "Steps"), 8, 64);
	Settings.Thickness = std::clamp(TheSettingManager->GetSettingF(section, "Thickness"), 0.1f, 10.0f);
	Settings.Temporal = std::clamp(TheSettingManager->GetSettingF(section, "Temporal"), 0.0f, 0.95f);
	// UNOFFICIAL 2026-11-09 TemporalJitterFix (core/TemporalBackbone.h ShiftReprojection; missing key: on)
	{ SettingManager::Configuration::ConfigNode node; Settings.JitterFix = !TheSettingManager->Config.FillNode(&node, section, "TemporalJitterFix") || node.BoolValue; }
	Settings.BlurRadius = std::clamp(TheSettingManager->GetSettingF(section, "BlurRadius"), 0.0f, 8.0f);
	Settings.DrawDistance = std::clamp(TheSettingManager->GetSettingF(section, "DrawDistance"), 500.0f, 50000.0f);
	Settings.SkyFallback = TheSettingManager->GetSettingI(section, "SkyFallback") != 0;
	Settings.CubeMap = TheSettingManager->GetSettingI(section, "CubeMap") != 0;
	{
		SettingManager::Configuration::ConfigNode cubeNode;
		Settings.CubeMode = TheSettingManager->Config.FillNode(&cubeNode, section, "CubeMode") ? std::clamp(cubeNode.IntValue, 0, 2) : 2;	// a missing key defaults to 2 (tier-2 world cubemap)
		const int rawRes = TheSettingManager->Config.FillNode(&cubeNode, section, "CubeResolution") ? cubeNode.IntValue : 128;
		Settings.CubeResolution = rawRes < 96 ? 64 : (rawRes >= 192 ? 256 : 128);
		Settings.CubeDistance = TheSettingManager->Config.FillNode(&cubeNode, section, "CubeDistance") ? std::clamp(cubeNode.FloatValue, 1024.0f, 16384.0f) : 4096.0f;
	}
	Settings.CubeCapture = std::clamp(TheSettingManager->GetSettingF(section, "CubeCapture"), 0.02f, 1.0f);
	Settings.CubeFade = std::clamp(TheSettingManager->GetSettingF(section, "CubeFade"), 0.0f, 0.2f);
	Settings.DebugView = std::clamp(TheSettingManager->GetSettingI(section, "DebugView"), 0, 11);	// 11: UNOFFICIAL 2026-11-09 the weapon mask (ReflectionsComposite.frag)	// 9, 10: UNOFFICIAL 2026-10-26 the Hi-Z walk's end rule / skips (HiZ)	// 8: SpecularOcclusion (diagnostic)	// 4: UNOFFICIAL 2026-10-19 the rain's wet mask; 5, 6 the light grid; 7 the material buffer
	Settings.GridFallback = TheSettingManager->GetSettingI(section, "GridFallback") != 0;
	Settings.GridBrightness = std::clamp(TheSettingManager->GetSettingF(section, "GridBrightness"), 0.0f, 4.0f);
	// UNOFFICIAL 2026-10-20 MaterialAware (core/ReflMaterial.h): needs the shaders compiled with it (on at startup, with the _rmaos maps).
	Settings.MaterialAware = ReflMaterial::CompiledIn() ? std::clamp(TheSettingManager->GetSettingI(section, "MaterialAware"), 0, 2) : 0;
	Settings.MaterialReflect = std::clamp(TheSettingManager->GetSettingF(section, "MaterialReflect"), 0.0f, 2.0f);
	Settings.MaterialMaxRoughness = std::clamp(TheSettingManager->GetSettingF(section, "MaterialMaxRoughness"), 0.05f, 1.0f);
	// UNOFFICIAL 2026-10-21 ReflectAdd: live, but only compiled into the effect when above 0 at startup (ReflMaterial::AddCompiledIn).
	Settings.ReflectAdd = ReflMaterial::AddCompiledIn() ? std::clamp(TheSettingManager->GetSettingF(section, "ReflectAdd"), 0.0f, 1.0f) : 0.0f;
	// UNOFFICIAL 2026-10-21 SpecularOcclusion: live, compiled into the effect only when above 0 at startup (ReflMaterial::OccCompiledIn).
	Settings.SpecularOcclusion = ReflMaterial::OccCompiledIn() ? std::clamp(TheSettingManager->GetSettingF(section, "SpecularOcclusion"), 0.0f, 1.0f) : 0.0f;
	Settings.SpecularOcclusionLevel = std::clamp(TheSettingManager->GetSettingF(section, "SpecularOcclusionLevel"), 0.05f, 4.0f);
	Settings.GlassReflect = std::clamp(TheSettingManager->GetSettingF(section, "GlassReflect"), 0.0f, 2.0f);	// UNOFFICIAL 2026-10-29 (core/GlassMask.h)
	Settings.MaterialBufferRoughness = TheSettingManager->GetSettingI(section, "MaterialBufferRoughness") != 0;	// UNOFFICIAL 2026-10-30
	Settings.CloudSky = TheSettingManager->GetSettingI(section, "CloudSky") != 0;	// UNOFFICIAL 2026-10-30
	Settings.ReplaceForward = TheSettingManager->GetSettingI(section, "ReplaceForward") != 0;	// UNOFFICIAL 2026-11-12 (a missing key reads 0: the env-map pass as before)
	// UNOFFICIAL 2026-10-25 Reflectivity: the PBR section's one reflectivity control reaches the floor reflections too (a missing key: 1).
	SettingManager::Configuration::ConfigNode node;
	Settings.ReflectivityExterior = TheSettingManager->Config.FillNode(&node, "Shaders.PBR.Main", "ReflectivityExterior") ? std::clamp(node.FloatValue, 0.0f, 3.0f) : 1.0f;
	Settings.ReflectivityInterior = TheSettingManager->Config.FillNode(&node, "Shaders.PBR.Main", "ReflectivityInterior") ? std::clamp(node.FloatValue, 0.0f, 3.0f) : 1.0f;
	// UNOFFICIAL 2026-10-30 weapon reflections (the Vulkan trace; their keys are in [Shaders.Reflections.RT], the section they were made in)
	const char* weapon = "Shaders.Reflections.RT";
	Settings.Weapon = std::clamp(TheSettingManager->GetSettingF(weapon, "Weapon"), 0.0f, 2.0f);
	Settings.WeaponRoughness = std::clamp(TheSettingManager->GetSettingF(weapon, "WeaponRoughness"), 0.02f, 1.0f);
	Settings.WeaponMetal = std::clamp(TheSettingManager->GetSettingF(weapon, "WeaponMetal"), 0.0f, 1.0f);
	// UNOFFICIAL 2026-11-09 WeaponHands (a key missing from an older settings file reads 0: the weapon's own pixels only)
	Settings.WeaponHands = TheSettingManager->GetSettingI(weapon, "WeaponHands") != 0;
	WeaponMask::Wanted = WeaponReflectionsActive() && !Settings.WeaponHands;
}

// UNOFFICIAL 2026-10-30 weapon reflections: tan(world FOV / 2) / tan(1st-person FOV / 2): the game draws the first-person weapon from
// the same eye with its own (narrower) FOV, so a weapon pixel's sideways view offset is the world projection's divided by this. 1 if
// either is unknown.
float ReflectionsEffect::WeaponFovScale() const {
	return CapturedNormals::ViewModelFovScale();
}

// UNOFFICIAL 2026-11-08 (perf-reflfix4) one log line that says whether the installed shader files are this build's: the fixes of test 12's
// mirror (ReflectionsComposite.spv: a mirror-smooth metal's F0 neutral silver; ReflectionsRTResolve.spv: the rough metal's 5 x 5 tent, no
// blocks; Rt\ReflectionsRT*.spv: MetalBounce's silver F0) live in shader files the user copies by hand, and a stale one keeps the old look.
// FNV-1a of each file's bytes vs the build's (kept in step with the committed .spv); Effects\Reflections.fx.hlsl (the D3D9 composite,
// compiled at run time; line endings may differ) by its marker.
static UInt32 ReflFileHash(const char* path, bool& found) {
	found = false;
	FILE* f = nullptr;
	if (fopen_s(&f, path, "rb") || !f) return 0;
	found = true;
	UInt32 h = 2166136261u;
	unsigned char buffer[4096];
	size_t n;
	while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0) for (size_t i = 0; i < n; i++) { h ^= buffer[i]; h *= 16777619u; }
	fclose(f);
	return h;
}
static void LogReflShaderFiles() {
	static bool logged = false;	// once a session
	if (logged) return;
	logged = true;
	struct Want { const char* name; UInt32 hash; };
	// (2026-11-24) written by tools\nvr-dxvk\refl-hashes.py, which compile-compute.sh runs after every build: by hand it went stale (1.1.3 and
	// 1.1.4 shipped 10 of these 11 old, so every log called the build's own files OLD and Install check showed 1 to fix). Edit the names only.
	static const Want wants[] = {
		{ "ReflectionsComposite", 0x7E8A6B60u }, { "ReflectionsTemporal", 0xA4622658u },
		{ "ReflectionsCapture", 0x1F7468EFu }, { "ReflectionsFilter", 0x6CEFCC49u },
	};
	char line[1024];
	int n = sprintf_s(line, "UNOFFICIAL Reflections shader files (perf-reflfix4: silver mirror F0, rough metal's 5 x 5 tent, MirrorJitter; 2026-11-09: weapon mask):");
	int stale = 0;
	for (const Want& w : wants) {
		char path[MAX_PATH];
		_snprintf_s(path, sizeof(path), _TRUNCATE, "%s%s.spv", Paths::ComputeDir(), w.name);
		bool found;
		const UInt32 h = ReflFileHash(path, found);
		const bool ok = found && h == w.hash;
		if (!ok) stale++;
		if (n > 0 && n < (int)sizeof(line) - 96) n += sprintf_s(line + n, sizeof(line) - n, " %s %s;", w.name, !found ? "MISSING" : ok ? "this build's" : "OLD (copy the new one)");
	}
	{
		char path[MAX_PATH];
		_snprintf_s(path, sizeof(path), _TRUNCATE, "%sReflections.fx.hlsl", Paths::EffectsDir());
		std::ifstream file(path, std::ios::binary);
		std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		const bool has = text.find("perf-reflfix4") != std::string::npos;
		if (!has) stale++;
		if (n > 0 && n < (int)sizeof(line) - 96) n += sprintf_s(line + n, sizeof(line) - n, " Effects\\Reflections.fx.hlsl %s", !file ? "MISSING" : has ? "this build's" : "OLD (copy the new one)");
	}
	Logger::Log("%s%s", line, stale ? " -> some are not this build's: the old look stays where they are used" : " -> all this build's");
}

void ReflectionsEffect::RegisterConstants() {
	LogReflShaderFiles();	// UNOFFICIAL 2026-11-08 (perf-reflfix4)
	TheShaderManager->RegisterConstant("TESR_ReflectionsData", &Constants.Data);
	TheShaderManager->RegisterConstant("TESR_ReflectionsData2", &Constants.Data2);
	TheShaderManager->RegisterConstant("TESR_ReflectionsData3", &Constants.Data3);
	TheShaderManager->RegisterConstant("TESR_ReflectionsData4", &Constants.Data4);
	TheShaderManager->RegisterConstant("TESR_ReflectionsLayout", &Constants.Layout);
	TheShaderManager->RegisterConstant("TESR_ReflectionsReproject", (D3DXVECTOR4*)&Constants.Reproject);
	TheShaderManager->RegisterConstant("TESR_ReflectionsCube", &Constants.Cube);
	TheShaderManager->RegisterConstant("TESR_ReflectionsCube2", &Constants.Cube2);
	TheShaderManager->RegisterConstant("TESR_ReflectionsGrid", &Constants.Grid);
	TheShaderManager->RegisterConstant("TESR_ReflectionsGrid2", &Constants.Grid2);
	TheShaderManager->RegisterConstant("TESR_ReflectionsGrid3", &Constants.Grid3);
	TheShaderManager->RegisterConstant("TESR_ReflectionsMaterial", &Constants.Material);
	TheShaderManager->RegisterConstant("TESR_ReflectionsWetFx", &Constants.WetFx);
	TheShaderManager->RegisterConstant("TESR_ReflectionsWetFx2", &Constants.WetFx2);
	TheShaderManager->RegisterConstant("TESR_ReflReplaceReproject", (D3DXVECTOR4*)&Constants.ReplaceReproject);	// (2026-11-24 ReplaceForward, EnvTemplate.hlsl)
	TheShaderManager->RegisterConstant("TESR_ReflReplace", (D3DXVECTOR4*)ReflMaterial::ForwardReplace);	// UNOFFICIAL 2026-11-12 ReplaceForward (EnvTemplate.hlsl; core/ReflMaterial.h keeps it 0 outside the world scene)
	TheShaderManager->RegisterConstant("TESR_ReflReplaceTexel", (D3DXVECTOR4*)ReflMaterial::ForwardReplaceTexel);	// P3 fix: half-res texel step & min UV clamp
}

void ReflectionsEffect::RegisterTextures() {
	const UINT w = MaxQuality::Reduced(TheRenderManager->width, 2), h = MaxQuality::Reduced(TheRenderManager->height, 2);
	TheTextureManager->InitTexture("TESR_ReflectionsTrace", &Textures.TraceTexture, &Textures.TraceSurface, w, h, D3DFMT_A16B16G16R16F);
	TheTextureManager->InitTexture("TESR_ReflectionsBuffer", &Textures.BufferTexture, &Textures.BufferSurface, w, h, D3DFMT_A16B16G16R16F);
	TheTextureManager->InitTexture("TESR_ReflectionsTemp", &Textures.TempTexture, &Textures.TempSurface, w, h, D3DFMT_A16B16G16R16F);
	TheTextureManager->InitTexture("TESR_ReflectionsHistory", &Textures.HistoryTexture, &Textures.HistorySurface, w, h, D3DFMT_A16B16G16R16F);
	Constants.Layout = D3DXVECTOR4(1.0f / w, 1.0f / h, 0.0f, 0.0f);
	// UNOFFICIAL 2026-10-20 MaterialAware: the material buffer (full resolution, 8 bits a channel: r roughness, g metal, b known), only
	// when the shaders were compiled with it.
	if (ReflMaterial::CompiledIn() &&
		(FAILED(TheRenderManager->device->CreateTexture(TheRenderManager->width, TheRenderManager->height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8,
			D3DPOOL_DEFAULT, &Textures.MaterialTexture, NULL)) || FAILED(Textures.MaterialTexture->GetSurfaceLevel(0, &Textures.MaterialSurface)))) {
		Logger::Log("UNOFFICIAL Reflections: the material buffer could not be created; MaterialAware is off.");
		if (Textures.MaterialTexture) { Textures.MaterialTexture->Release(); Textures.MaterialTexture = nullptr; }
		Textures.MaterialSurface = nullptr;
	}

	// The surroundings cube (FP16). If any part fails, the cube stays off (CubeMap is ignored).
	cubeSize = Settings.CubeResolution >= 256 ? 256u : (Settings.CubeResolution <= 64 ? 64u : 128u);
	cubeLevels = cubeSize >= 256 ? 9u : (cubeSize <= 64 ? 7u : 8u);
	IDirect3DDevice9* device = TheRenderManager->device;
	bool ok = true;
	for (int c = 0; c < 2 && ok; c++) {
		ok = SUCCEEDED(device->CreateCubeTexture(cubeSize, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &Cubes.Capture[c], NULL));
		for (int f = 0; f < 6 && ok; f++) ok = SUCCEEDED(Cubes.Capture[c]->GetCubeMapSurface((D3DCUBEMAP_FACES)f, 0, &Cubes.CaptureFace[c][f]));
	}
	if (ok) ok = SUCCEEDED(device->CreateCubeTexture(cubeSize, cubeLevels, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &Cubes.Env, NULL));
	for (UINT m = 0; m < cubeLevels && ok; m++)
		for (int f = 0; f < 6 && ok; f++) ok = SUCCEEDED(Cubes.Env->GetCubeMapSurface((D3DCUBEMAP_FACES)f, m, &Cubes.EnvFace[m][f]));
	if (!ok) {
		Logger::Log("UNOFFICIAL Reflections: the surroundings cube could not be created; reflections use the sky only.");
		if (Cubes.Env) { Cubes.Env->Release(); Cubes.Env = nullptr; }
	}
	if (ok) {
		bool worldOk = SUCCEEDED(device->CreateCubeTexture(cubeSize, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &Cubes.World, NULL));
		for (int f = 0; f < 6 && worldOk; f++)
			worldOk = SUCCEEDED(Cubes.World->GetCubeMapSurface((D3DCUBEMAP_FACES)f, 0, &Cubes.WorldFace[f]));
		if (worldOk) {
			if (FAILED(device->CreateDepthStencilSurface(cubeSize, cubeSize, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &Cubes.WorldDepth, NULL)) &&
				FAILED(device->CreateDepthStencilSurface(cubeSize, cubeSize, D3DFMT_D16, D3DMULTISAMPLE_NONE, 0, TRUE, &Cubes.WorldDepth, NULL))) {
				worldOk = false;
			}
		}
		if (!worldOk) {
			for (int f = 0; f < 6; f++) if (Cubes.WorldFace[f]) { Cubes.WorldFace[f]->Release(); Cubes.WorldFace[f] = nullptr; }
			if (Cubes.World) { Cubes.World->Release(); Cubes.World = nullptr; }
			if (Cubes.WorldDepth) { Cubes.WorldDepth->Release(); Cubes.WorldDepth = nullptr; }
			Logger::Log("UNOFFICIAL Reflections: native 3D world cubemap could not be created; falling back to analytical sky/grid cube.");
		}
	}
	TheTextureManager->RegisterTexture("TESR_ReflectionsCapture", &Cubes.CaptureLastSlot);
	TheTextureManager->RegisterTexture("TESR_ReflectionsCaptureNew", &Cubes.CaptureNewSlot);
	TheTextureManager->RegisterTexture("TESR_ReflectionsEnv", &Cubes.EnvSlot);
	TheTextureManager->RegisterTexture("TESR_ReflectionsGridLight", &GridLightSlot);	// UNOFFICIAL 2026-10-19 (GridStep)
	TheTextureManager->RegisterTexture("TESR_ReflectionsGridColor", &GridColorSlot);
}

// UNOFFICIAL 2026-10-18: one line on what the trace's history and the surroundings cube did since the last report (only when it drew).
void ReflectionsEffect::ReportHistory(const char* when) {
	if (!stats.drawn && !cubeSteps) return;
	char text[256];
	stats.Describe(text, sizeof(text));
	Logger::Log("UNOFFICIAL Reflections temporal history (%s, Temporal %.2f): %s; cube: %u updates, %u emptied first; light grid: read on %u of %u frames with GridFallback on",
		when, Settings.Temporal, text, cubeSteps, cubeEmptied, gridUsedFrames, gridFrames);
	stats.Reset();
	cubeSteps = cubeEmptied = 0;
	gridFrames = gridUsedFrames = 0;
}

// UNOFFICIAL 2026-10-19 GridFallback: AmbientLight's light grid as the far / off-screen fallback of the trace. Read only while
// AmbientLight keeps a grid up (on, GridBounce above 0) and it was finished a moment ago (it is redrawn every few frames, and
// at once when it moves); its corner goes with the finished grid. AmbientLight draws before this effect in the frame, so
// the grid read here is this frame's (or the last one it made). Nothing extra is drawn: the trace reads what is there.
void ReflectionsEffect::GridStep() {
	const AmbientLightEffect* ambient = TheShaderManager->Effects.AmbientLight;
	const UINT now = TheFrameRateManager->FrameNumber;
	// Indoors only (user 2026-10-19: outdoors it measured ~nothing, rays there go to the sky and the cube).
	bool use = Settings.GridFallback && !TheShaderManager->GameState.isExterior && ambient && ambient->Enabled && ambient->Effect && ambient->gridBounce > 0.0f &&
		ambient->gridValid && now - ambient->gridRenderedFrame <= 8 && !TheShaderManager->GameState.isCameraCut;
	IDirect3DTexture9* light = use ? ambient->gridAccum[ambient->gridAccumIndex] : nullptr;
	IDirect3DTexture9* colour = use && ambient->gridColorValid ? ambient->gridAccumColor[ambient->gridAccumIndex] : nullptr;
	use = use && light;
	if (Settings.GridFallback) {
		gridFrames++;
		if (use) gridUsedFrames++;
	}
	GridLightSlot = light;
	GridColorSlot = colour;
	Constants.Grid2 = D3DXVECTOR4(use ? 1.0f : 0.0f, Settings.GridBrightness, colour ? 1.0f : 0.0f, 0.0f);
	if (!use) return;
	const NiPoint3 camera = WorldSceneGraph->camera->m_worldTransform.pos;
	Constants.Grid = D3DXVECTOR4((float)(ambient->gridOrigin[0] - camera.x), (float)(ambient->gridOrigin[1] - camera.y),
		(float)(ambient->gridOrigin[2] - camera.z), ambient->gridCell);
	Constants.Grid3 = D3DXVECTOR4(ambient->sceneLight.x, ambient->sceneLight.y, ambient->sceneLight.z, 0.0f);
}

void ReflectionsEffect::UpdateConstants() {
	const bool exterior = TheShaderManager->GameState.isExterior;

	// Wetness: the rain falling now. UNOFFICIAL 2026-10-19 (P81 tester report: "wet ground / reflections stay after rain in
	// shadowed areas"): it used to follow Wet World's puddle level too, which dries over minutes, so ALL flat ground kept
	// mirroring long after the rain (seen most in shade, where the bright surroundings stand out against the dark ground)
	// while Wet World itself had dried everything but the puddles in hollows. The puddles keep their own wet look (Wet World).
	float wet = std::clamp(TheShaderManager->Effects.Rain->Constants.RainAnimator.GetValue(), 0.0f, 1.0f);
	if (exterior) {
		if (WetWorldEffect* wetWorld = TheShaderManager->Effects.WetWorld; wetWorld && wetWorld->ReflectionsOwnPuddles()) {
			const float persistPuddle = TheCoverMap && TheCoverMap->WetActive() ? (std::max)(TheCoverMap->Constants.Global.y, 0.25f) : 0.0f;
			wet = (std::max)(wet, std::clamp((std::max)(wetWorld->Constants.Data.z, persistPuddle), 0.0f, 1.0f));
		}
	}

	const float reflectivity = exterior ? Settings.ReflectivityExterior : Settings.ReflectivityInterior;	// UNOFFICIAL 2026-10-25
	Constants.Data.x = (exterior ? Settings.GroundSheen : Settings.InteriorFloors) * reflectivity;
	Constants.Data.y = exterior ? wet * Settings.RainWetness : 0.0f;
	PuddlesShaders* puddles = TheShaderManager->Shaders.Puddles;
	PuddlesActive = exterior && puddles && puddles->ReflectionsWanted();
	WetnessEffectsShaders* wetFx = TheShaderManager->Shaders.Wetness;
	const bool wetFxActive = exterior && wetFx && wetFx->Enabled && wetFx->Constants.Flags.x > 0.5f;
	const int skyMode = TheSettingManager->GetSettingI("Shaders.PBR.Main", "SkylightingMode");
	if (wetFxActive) {
		Constants.WetFx = D3DXVECTOR4(1.0f + (skyMode == 1 ? 2.0f : 0.0f),
			wetFx->Constants.Data.x * wetFx->Constants.Params.x, wetFx->Constants.Data.y, wetFx->Constants.Params.z);
		Constants.WetFx2 = D3DXVECTOR4(wetFx->Constants.Params.y, puddles ? puddles->Constants.Look.x : Settings.WetRoughness,
			Constants.WetFx2.z, PuddlesActive ? 1.0f : 0.0f);
	}
	else {
		Constants.WetFx = D3DXVECTOR4(0.0f, 0.0f, 0.0f, 0.0f);
		Constants.WetFx2 = D3DXVECTOR4(0.0f, puddles ? puddles->Constants.Look.x : Settings.WetRoughness, Constants.WetFx2.z, PuddlesActive ? 1.0f : 0.0f);
	}
	Constants.Data4.y = Constants.Data.y > 0.0f || PuddlesActive || wetFxActive ? 1.0f : 0.0f;
	if (Constants.Data4.y > 0.0f) TheShaderManager->orthoRequired = true;
	Constants.Data.z = Settings.Roughness;
	Constants.Data.w = Settings.WetRoughness;
	Constants.Data2.x = Settings.MaxDistance;
	Constants.Data2.y = (float)Settings.Steps;
	Constants.Data2.z = Settings.Thickness;
	Constants.Data3.y = Settings.BlurRadius;
	Constants.Data3.z = (float)Settings.DebugView;
	Constants.Data3.w = exterior && Settings.SkyFallback ? 1.0f : 0.0f;
	Constants.Data4.x = Settings.DrawDistance;
	Constants.Data4.z = Settings.ReflectAdd;
	Constants.Data4.w = Settings.SpecularOcclusion;
	Constants.Layout.z = Settings.SpecularOcclusionLevel;
	Constants.Layout.w = 0.0f;
	// UNOFFICIAL 2026-10-20 MaterialAware: x is set again by CaptureMaterial (1 only when the buffer was filled this frame).
	Constants.Material = D3DXVECTOR4(Settings.MaterialAware == 1 && materialFilled ? 1.0f : 0.0f, Settings.MaterialMaxRoughness, Settings.MaterialReflect * reflectivity, 0.0f);
	WeaponMask::Wanted = WeaponReflectionsActive() && !Settings.WeaponHands;
}

bool ReflectionsEffect::VulkanWeaponActive() const {
	return !ExtFailed && DxvkCompute::PassesOn() && !DxvkCompute::KeptOnD3D9(Name) && !RenderRect::Active();
}

bool ReflectionsEffect::WeaponReflectionsActive() const {
	if (!Enabled || Settings.Weapon <= 0.0f || TheShaderManager->GameState.isUnderwater) return false;
	return VulkanWeaponActive();
}

// UNOFFICIAL 2026-10-20 MaterialAware (core/ReflMaterial.h): the world scene left each known material in the scene's alpha; it is
// copied out into the material buffer (technique 7) at the start of the chain, before any effect writes the scene.
void ReflectionsEffect::CaptureMaterial(IDirect3DDevice9* Device) {
	materialFilled = false;
	Constants.Material.x = 0.0f;
	if (!Enabled || !Effect || !Textures.MaterialSurface || Settings.MaterialAware <= 0 || TheShaderManager->GameState.isUnderwater) return;
	static GpuTimer timer("Reflections material copy");
	GpuProfileScope gpu(timer, Device);
	materialOnly = true;
	Device->SetRenderTarget(0, Textures.MaterialSurface);
	Render(Device, Textures.MaterialSurface, Textures.MaterialSurface, 7, false, Textures.MaterialSurface);
	// UNOFFICIAL 2026-10-31 MaterialBufferRoughness for this (D3D9) effect too: where no _rmaos map is seen, the roughness and metal the
	// game's shader lit with (core/CapturedNormals.h, b 0.5: the floor guess takes them, Reflections.fx.hlsl Reflectivity)
	// (2026-11-15 DeferredReflections, core/FdIndirect.h: G-buffer v2's specular bit, model, roughness and metal in its place while it is on)
	if (!FdIndirect::ReflMaterial(Device, Textures.MaterialSurface) && Settings.MaterialBufferRoughness) CapturedNormals::MergeIntoReflMaterial(Device, Textures.MaterialSurface);
	materialOnly = false;
	materialFilled = true;
	Constants.Material.x = Settings.MaterialAware == 1 ? 1.0f : 0.0f;
}

void ReflectionsEffect::BindMaterial() {
	{	// UNOFFICIAL 2026-11-15 DeferredReflections: the shading normals on TESR_NormalsBuffer's stage (2) for the D3D9 passes (RenderBuffers' and
		// the composite's: both call this before their passes; made once a frame); off: nothing set
		std::string normalsName = "TESR_NormalsBuffer";
		IDirect3DBaseTexture9** slot = TheTextureManager->GetTextureSlotByName(normalsName);
		IDirect3DBaseTexture9* normals = slot ? *slot : nullptr;
		IDirect3DBaseTexture9* shading = FdReflNormals(TheRenderManager->device, normals);
		if (shading != normals) SetPassTexture(2, shading);	// set after each pass begins (EffectRecord::PassTextures)
	}
	// 2026-11-19: stage 14 (NVR_ReflectionsSkyVis, unused by CompositePS) carries TESR_AlbedoBuffer for the D3D9 composite's true metal F0;
	// RenderBuffers overwrites stage 14 with skyVis right after BindMaterial when skyVis is bound.
	Constants.WetFx2.z = 0.0f;
	if (CapturedNormals::AlbedoTexture && CapturedNormals::AlbedoData.x > 0.5f) {
		SetPassTexture(14, CapturedNormals::AlbedoTexture);
		const DWORD point14[][2] = { {D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP}, {D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP},
			{D3DSAMP_MAGFILTER, D3DTEXF_POINT}, {D3DSAMP_MINFILTER, D3DTEXF_POINT}, {D3DSAMP_MIPFILTER, D3DTEXF_NONE} };
		for (const auto& s : point14) TheRenderManager->SetSamplerState(14, (D3DSAMPLERSTATETYPE)s[0], s[1]);
		Constants.WetFx2.z = 1.0f;
	}
	if (!materialFilled || !Textures.MaterialTexture) return;
	SetPassTexture(15, Textures.MaterialTexture);	// set after each pass begins (EffectRecord::PassTextures)
	const DWORD point[][2] = { {D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP}, {D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP},
		{D3DSAMP_MAGFILTER, D3DTEXF_POINT}, {D3DSAMP_MINFILTER, D3DTEXF_POINT}, {D3DSAMP_MIPFILTER, D3DTEXF_NONE} };
	for (const auto& s : point) TheRenderManager->SetSamplerState(15, (D3DSAMPLERSTATETYPE)s[0], s[1]);
}

bool ReflectionsEffect::ShouldRender() {
	if (cubeOnly || materialOnly) return true;	// RenderCubeOnly's / CaptureMaterial's own passes
	const NormalsEffect* normals = TheShaderManager->Effects.Normals;
	const bool surfaces = Constants.Data.x > 0.0f || Constants.Data.y > 0.0f || PuddlesActive || Constants.WetFx.x > 0.5f ||
		(Constants.Material.x > 0.0f && Constants.Material.z > 0.0f);
	// UNOFFICIAL 2026-11-04: the first-person weapon's reflection is traced inside this pass, so on dry ground with GroundSheen 0 (nothing
	// else on screen reflects) it was skipped with it. Weapon above 0 keeps the pass on while the weapon reflection can run.
	const bool weapon = WeaponReflectionsActive();
	return !TheShaderManager->GameState.isUnderwater && normals && normals->Enabled && (surfaces || weapon) &&
		Textures.TraceSurface && Textures.BufferSurface && Textures.TempSurface && Textures.HistorySurface;
}

// The half-resolution passes (techniques: 1 Trace, 3 Temporal, 2 Blur X, 4 Blur Y), as VolumetricLight's:
// Temporal on: Trace -> Trace buffer, Temporal -> Temp (copied to History), Blur X -> Trace, Blur Y -> Buffer.
// Off: Trace -> Temp, then the same blurs. The composite (technique 0) then reads Buffer.
void ReflectionsEffect::RenderBuffers(IDirect3DDevice9* Device) {
	const bool temporal = Settings.Temporal > 0.0f;
	const D3DXMATRIX& view = TheRenderManager->viewMatrix;
	const D3DXMATRIX& invView = TheRenderManager->InvViewMatrix;

	// Last frame's result is usable if this effect drew it, and the camera did not jump (load, fast travel, a cut).
	// UNOFFICIAL 2026-10-18: counted in rendered frames (FrameNumber), not UpdateConstants calls (two a frame, which made this never pass).
	const UINT now = TheFrameRateManager->FrameNumber;
	const bool drewLastFrame = lastRenderedFrame + 1 == now;
	bool usable = temporal && haveHistory && drewLastFrame;
	// UNOFFICIAL 2026-11-01 SharedNoise: and the shared history rule (core/TemporalBackbone.h), the checks below stay
	const bool sharedNoise = TemporalBackbone::Shared();
	if (sharedNoise && !TemporalBackbone::HistoryValid()) usable = false;
	// UNOFFICIAL 2026-10-27 RenderScale v2: the history holds last frame's drawn part; another scale, or a switch between rect and
	// full frames, puts it somewhere else in the texture.
	static bool lastRect = false;
	if (RenderRect::ScaleChanged() || RenderRect::Active() != lastRect) usable = false;
	lastRect = RenderRect::Active();
	const D3DXVECTOR4 camPos = TheRenderManager->CameraPosition;
	const double move[3] = { (double)camPos.x - lastCameraPos.x, (double)camPos.y - lastCameraPos.y,
		(double)camPos.z - lastCameraPos.z };
	const bool cameraKept = move[0] * move[0] + move[1] * move[1] + move[2] * move[2] < 500.0 * 500.0;
	if (usable) usable = cameraKept;
	stats.Note(temporal, haveHistory, drewLastFrame, usable);
	EffectStatus::History(StatusSlot, Name, EffectStatus::HistoryWhy(temporal, haveHistory, drewLastFrame, usable));	// UNOFFICIAL 2026-11-01
	if (GpuTimer::Enabled && stats.drawn >= 240) ReportHistory("240 frames");
	if (usable) {
		// Camera-relative world -> last frame's view, in double round the two camera positions (see VolumetricLight.cpp).
		D3DXMATRIX toLastView;
		for (int i = 0; i < 3; i++) {
			for (int j = 0; j < 3; j++) toLastView.m[i][j] = lastView.m[i][j];
			toLastView.m[i][3] = 0.0f;
		}
		for (int j = 0; j < 3; j++)
			toLastView.m[3][j] = (float)(move[0] * lastView.m[0][j] + move[1] * lastView.m[1][j] + move[2] * lastView.m[2][j]);
		toLastView.m[3][3] = 1.0f;
		D3DXMatrixMultiply(&Constants.Reproject, &toLastView, &lastProj);
		// UNOFFICIAL 2026-11-09 TemporalJitterFix: the Temporal pass (D3D9 and Compute/ReflectionsTemporal.frag) reads the history where
		// the TAA jitter's change since last frame puts it
		if (Settings.JitterFix) TemporalBackbone::ShiftReprojection(Constants.Reproject, TemporalBackbone::DepthJitter() - lastJitter);
	}
	Constants.Data3.x = usable ? Settings.Temporal : 0.0f;
	// UNOFFICIAL 2026-11-01 SharedNoise: with Temporal the shared index (own offset); without, the
	// trace's noise moves only while TAA / FSR / DLSS averages frames, else frame 0. Off: FrameNumber % 64 with Temporal, else 0.
	Constants.Data2.w = TemporalBackbone::Shared() ? (float)(temporal ? TemporalBackbone::EffectIndex(TemporalBackbone::OffsetReflections, 64) : TemporalBackbone::NoiseIndex() % 64) :
		temporal ? (float)(TheFrameRateManager->FrameNumber % 64) : 0.0f;

	// The surroundings cube (which updates GridStep before Capture runs), before the trace reads it.
	CubeStep(Device);

	auto pass = [&](IDirect3DSurface9* target, UINT technique) {
		Device->SetRenderTarget(0, target);
		Render(Device, target, target, technique, false, target);
	};
	// UNOFFICIAL 2026-10-19 Skylighting v3 phase 1 ([Shaders.AmbientOcclusion.Skylighting] Reflections; after Community Shaders' Skylighting
	// MixSpecular): the sky visibility on stage 14 for the trace (11 is TESR_OrthoMapBuffer, 12-13 the GridFallback grid), whose sky fallback fades where the sky is hidden.
	AmbientOcclusionEffect* ao = TheShaderManager->Effects.AmbientOcclusion;
	IDirect3DTexture9* skyVis = ao ? ao->SkyReflectionTexture() : nullptr;
	static CachedHandle skyHandle;
	if (D3DXHANDLE handle = ParameterHandle(skyHandle, "NVR_ReflectionsSky")) {
		D3DXVECTOR4 sky(skyVis ? 1.0f : 0.0f, ao ? ao->SkyMinReflection : 0.1f, 0.0f, 0.0f);
		Effect->SetVector(handle, &sky);
		extSky = sky;	// UNOFFICIAL 2026-10-25 (NVR DXVK): the Vulkan trace reads the same
	}
	else { skyVis = nullptr; extSky = D3DXVECTOR4(0.0f, 0.0f, 0.0f, 0.0f); }
	extSkyTexture = skyVis;
	BindMaterial();	// UNOFFICIAL 2026-10-20 MaterialAware (stage 15)
	if (skyVis) {
		SetPassTexture(14, skyVis);	// set after each pass begins (EffectRecord::PassTextures)
		const DWORD linear[][2] = { {D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP}, {D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP},
			{D3DSAMP_MAGFILTER, D3DTEXF_LINEAR}, {D3DSAMP_MINFILTER, D3DTEXF_LINEAR}, {D3DSAMP_MIPFILTER, D3DTEXF_NONE} };
		for (const auto& s : linear) TheRenderManager->SetSamplerState(14, (D3DSAMPLERSTATETYPE)s[0], s[1]);
	}
	{
		// UNOFFICIAL 2026-10-26 (deep/fork-hiz): the trace on its own F10 line (inside "Reflections (SSR)"), for the HiZ A/B.
		static GpuTimer traceTimer("  Reflections trace (half)");
		GpuProfileScope gpu(traceTimer, Device);
		IDirect3DSurface9* traceTarget = temporal ? Textures.TraceSurface : Textures.TempSurface;
		weaponFrame = Enabled && Settings.Weapon > 0.0f && !TheShaderManager->GameState.isUnderwater && VulkanWeaponActive();
		pass(traceTarget, 1);
	}
	if (temporal) {
		// UNOFFICIAL 2026-10-29 ObjectMotion: its buffer on stage 11 for Temporal only (the ortho map's stage; the trace above has read it,
		// and the composite's SetCT binds the ortho map again). TemporalPS reads it while TESR_ObjectMotionData.x is 1.
		if (ObjectMotion::Data.x > 0.0f && ObjectMotion::Texture) SetPassTexture(11, ObjectMotion::Texture);
		pass(Textures.TempSurface, 3);
		Device->StretchRect(Textures.TempSurface, NULL, Textures.HistorySurface, NULL, D3DTEXF_NONE);
	}
	pass(Textures.TraceSurface, 2);
	pass(Textures.BufferSurface, 4);
	ClearPassTextures();

	haveHistory = temporal;
	lastRenderedFrame = now;
	lastView = view;
	lastInvView = invView;
	lastCameraPos = TheRenderManager->CameraPosition;
	lastProj = TheRenderManager->projMatrix;
	lastJitter = TemporalBackbone::DepthJitter();	// UNOFFICIAL 2026-11-09 TemporalJitterFix
	lastDenoiseScaleX = RenderRect::Active() ? RenderRect::ScaleX : 1.0f;
	lastDenoiseScaleY = RenderRect::Active() ? RenderRect::ScaleY : 1.0f;
}

// ReprojectToFrame: camera-relative world now -> the clip space of an earlier frame whose camera had the view 'view' (its rotation round a
// camera that has since moved by 'move' = now - then) and the projection 'proj', as RenderBuffers' Reproject. With that frame's RenderScale
// (sx, sy) below 1 (it drew into the top-left of its targets) pre-scaled so that the shaders' uv = clip.xy / w x (0.5, -0.5) + 0.5 comes out
// as s x uv: column x' = s x + (s - 1) w, y' = s y - (s - 1) w. Native: unchanged. (2026-11-24: ReplaceForward's lookup.)
static void ReprojectToFrame(D3DXMATRIX& out, const D3DXMATRIX& view, const D3DXMATRIX& proj, const double (&move)[3], float sx, float sy) {
	D3DXMATRIX toView;
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) toView.m[i][j] = view.m[i][j];
		toView.m[i][3] = 0.0f;
	}
	for (int j = 0; j < 3; j++)
		toView.m[3][j] = (float)(move[0] * view.m[0][j] + move[1] * view.m[1][j] + move[2] * view.m[2][j]);
	toView.m[3][3] = 1.0f;
	D3DXMatrixMultiply(&out, &toView, &proj);
	if (sx < 1.0f || sy < 1.0f) {
		for (int r = 0; r < 4; r++) {
			out.m[r][0] = sx * out.m[r][0] + (sx - 1.0f) * out.m[r][3];
			out.m[r][1] = sy * out.m[r][1] - (sy - 1.0f) * out.m[r][3];
		}
	}
}

// Every frame, before the world pass (ShaderManager::UpdateConstants), the effect on or off.
void ReflectionsEffect::UpdateForwardConstants() {
	const UINT now = TheFrameRateManager->FrameNumber;
	const D3DXVECTOR4 camPos = TheRenderManager->CameraPosition;

	// UNOFFICIAL 2026-11-12 [Shaders.Reflections.Main] ReplaceForward (README "Replace, not add"). The composite lays the reflection over the
	// lit picture by its Fresnel share only (4 % on stone or glass looking straight on), so the game's env-map pass, an additive cube map at
	// the artist's strength drawn before it, stayed almost whole under it: two reflections on one surface. That pass is drawn in the world
	// scene, before this frame's trace, so it reads LAST frame's Buffer: its alpha is how much of each pixel's
	// reflection the trace answered (the screen, the cube / grid / sky fallbacks; 0 where nothing reflects or nothing was found),
	// and the pass takes that share out of its cube map (EnvTemplate.hlsl). So the traced reflection is THE reflection where there is one
	// and the game's cube map stays as the probe where there is none. Usable only right after a frame whose composite drew from that Buffer.
	// Off: not entered, the constant stays 0.
	// (2026-11-24) Read where the surface WAS in that frame (TESR_ReflReplaceReproject), not at the same screen place. The
	// same place was not "a pixel-wide fringe while turning" as first thought: turning, a pixel of road read the pixel where last frame
	// something else stood (a robot, a barrier, a sign: no reflection there, alpha 0), so the road there got its whole cube map back on top
	// of this frame's reflection: a bright copy of every object's outline trailed behind it across the road (player handoff 2026-11-23,
	// PBR + Reflections: gone with ReplaceForward off). Reprojected, a turn reads the road's own last value; what remains is where a thing
	// moved itself or the camera's move uncovered something (a few pixels), and the picture's edge (the nearest texel of that frame's).
	if (Settings.ReplaceForward || ReflMaterial::ForwardReplaceFrame[0] != 0.0f) {
		static UINT replaceFrame = 0xFFFFFFFF;
		if (replaceFrame != now) { replaceFrame = now; ReflMaterial::ForwardReplaceWorldUsed = false; }	// (this runs twice a frame)
		const char* why = nullptr;
		if (!Settings.ReplaceForward) why = "the key is off";
		else if (!Enabled || !Effect) why = "the Reflections effect is off";
		else if (!Textures.BufferTexture || !TheRenderManager->width || !TheRenderManager->height) why = "no reflection buffer";
		else if (Settings.DebugView != 0) why = "a Reflections DebugView is on (the buffer holds diagnostic colours)";
		else if (TheShaderManager->GameState.isUnderwater) why = "under water";
		else if (lastRenderedFrame == 0 || lastRenderedFrame + 1 != now) why = "the reflections were not drawn last frame";
		else {
			const double jump[3] = { (double)camPos.x - lastCameraPos.x, (double)camPos.y - lastCameraPos.y, (double)camPos.z - lastCameraPos.z };
			if (TheShaderManager->GameState.isCameraCut || jump[0] * jump[0] + jump[1] * jump[1] + jump[2] * jump[2] >= 500.0 * 500.0) why = "the camera jumped";
			else ReprojectToFrame(Constants.ReplaceReproject, lastView, lastProj, jump, lastDenoiseScaleX, lastDenoiseScaleY);	// (the frame Buffer holds)
		}
		const bool on = why == nullptr;
		ReflMaterial::ForwardReplaceFrame[0] = on ? 1.0f : 0.0f;
		ReflMaterial::ForwardReplaceFrame[1] = 0.0f;
		// zw: the largest uv the lookup may take, the centre of the last texel of that frame's drawn part of Buffer (Buffer is half
		// resolution, so 0.5 / (width/2) == 1.0f / width): a point off that frame's picture is rejected by the inside test.
		ReflMaterial::ForwardReplaceFrame[2] = on ? lastDenoiseScaleX - 1.0f / (float)TheRenderManager->width : 0.0f;
		ReflMaterial::ForwardReplaceFrame[3] = on ? lastDenoiseScaleY - 1.0f / (float)TheRenderManager->height : 0.0f;
		// The first-person scene's (core/ReflMaterial.h BeginFirstPerson): the arms and gun move with the camera, so last frame's pixel of
		// them is at the same screen place (y 1), zw one pixel of the scene target (VPOS -> Buffer's UV), as before 2026-11-24.
		ReflMaterial::ForwardReplaceScreen[0] = on ? 1.0f : 0.0f;
		ReflMaterial::ForwardReplaceScreen[1] = on ? 1.0f : 0.0f;
		ReflMaterial::ForwardReplaceScreen[2] = on ? 1.0f / (float)TheRenderManager->width : 0.0f;
		ReflMaterial::ForwardReplaceScreen[3] = on ? 1.0f / (float)TheRenderManager->height : 0.0f;
		ReflMaterial::ForwardReplaceTexel[0] = on ? 2.0f / (float)TheRenderManager->width : 0.0f;
		ReflMaterial::ForwardReplaceTexel[1] = on ? 2.0f / (float)TheRenderManager->height : 0.0f;
		ReflMaterial::ForwardReplaceTexel[2] = on ? 1.0f / (float)TheRenderManager->width : 0.0f;
		ReflMaterial::ForwardReplaceTexel[3] = on ? 1.0f / (float)TheRenderManager->height : 0.0f;
		static const char* told = nullptr;	// one line per change (the literals above: compared by address)
		static int toldCount = 0;
		const char* state = on ? "on" : why;
		if (state != told && toldCount < 32) {
			told = state;
			toldCount++;
			if (on) Logger::Log("UNOFFICIAL Reflections ReplaceForward: on (the game's env-map pass leaves out the share of its cube map that last frame's reflection covered)");
			else Logger::Log("UNOFFICIAL Reflections ReplaceForward: not used now: %s (the env-map pass is drawn in full)", why);
		}
	}
}

// The cube is kept up whenever CubeMap is on (and it exists), floors reflecting or not: metal and the env maps read it too
// ([Shaders.PBR.Metal] / [Shaders.PBR.EnvMaps] CubeReflections). Not under water (what is on screen there is not the
// surroundings).
bool ReflectionsEffect::PbrWantsCube() const {
	const PBRShaders* pbr = TheShaderManager->Shaders.PBR;
	return pbr && pbr->Enabled && (pbr->MetalSettings.CubeReflections > 0.0f || pbr->MetalSettings.EnvCubeReflections > 0.0f);
}

// (2026-11-24 review) With the Reflections effect off the cube runs for PBR only from CubeMode 1 up: CubeMode 0 (the default) is the
// cube exactly as before the decoupling (kept up while Reflections is on). Otherwise every player with the default PBR settings paid
// for it, and with CubeMode 2 for the world cubemap's scene walk, every frame with Reflections off; not measured yet.
bool ReflectionsEffect::CubeWanted() {
	return Settings.CubeMap && Cubes.Env && !TheShaderManager->GameState.isUnderwater && (Enabled || (Settings.CubeMode >= 1 && PbrWantsCube()));
}

bool ReflectionsEffect::CubeStandaloneRunnable() {
	return Effect != nullptr && CubeWanted();
}

bool ReflectionsEffect::WorldCubeWanted() {
	return CubeWanted() && Settings.CubeMode >= 2 && Cubes.World && Cubes.WorldDepth;
}

bool ReflectionsEffect::WorldCubeReady() const {
	return Cubes.World && Settings.CubeMode >= 2 && (worldCubeMask == 0x3Fu);
}

int ReflectionsEffect::BeginWorldCubeFaces(int outFaces[2]) {
	if (!WorldCubeWanted()) return 0;
	// (2026-11-24 review) Started over in another interior or worldspace, or after a jump: NOT at every exterior cell border (every 4096
	// units outdoors), where the faces are still right and starting over dropped the world cube from the capture for 3+ frames.
	TESObjectCELL* cell = Player ? Player->parentCell : nullptr;
	void* space = !cell ? nullptr : cell->IsInterior() ? (void*)cell : (void*)Player->GetWorldSpace();
	const D3DXVECTOR3 pos(TheRenderManager->CameraPosition.x, TheRenderManager->CameraPosition.y, TheRenderManager->CameraPosition.z);
	const float dx = pos.x - worldCubePos.x, dy = pos.y - worldCubePos.y, dz = pos.z - worldCubePos.z;
	if (space != worldCubeSpace || dx * dx + dy * dy + dz * dz > 1000.0f * 1000.0f) {
		worldCubeMask = 0;
		worldCubeNextFace = 0;
		worldCubeSpace = space;
	}
	worldCubePos = pos;
	const int count = (worldCubeMask != 0x3Fu) ? 2 : 1;
	for (int i = 0; i < count; i++) {
		outFaces[i] = worldCubeNextFace;
		worldCubeNextFace = (worldCubeNextFace + 1) % 6;
	}
	return count;
}

void ReflectionsEffect::MarkWorldCubeFaceRendered(int face) {
	if (face >= 0 && face < 6) worldCubeMask |= (1u << face);
}

bool ReflectionsEffect::CubeReady() const {
	return cubeValid && TheFrameRateManager->FrameNumber - cubeFrame <= 1;
}

void ReflectionsEffect::RenderCubeOnly(IDirect3DDevice9* Device) {
	const bool prevEnabled = Enabled;
	if (!prevEnabled) Constants.Data4.y = 0.0f;
	Enabled = true;
	cubeOnly = true;
	CubeStep(Device);
	cubeOnly = false;
	Enabled = prevEnabled;
}

// One cube update. Emptied first when it was not kept up last frame, in another cell, or after a jump (load, fast travel):
// what it held belongs somewhere else.
void ReflectionsEffect::CubeStep(IDirect3DDevice9* Device) {
	GridStep();
	Constants.Data3.w = TheShaderManager->GameState.isExterior && Settings.SkyFallback ? 1.0f : 0.0f;
	const bool cubeOn = CubeWanted();
	const float cubeModeFlag = !cubeOn ? 0.0f : Settings.CubeMode == 0 ? 1.0f : (Settings.CubeMode >= 2 && WorldCubeReady()) ? 3.0f : 2.0f;
	Constants.Cube2 = D3DXVECTOR4(Settings.CubeCapture, Settings.CubeFade, (float)(cubeLevels - 1), cubeModeFlag);
	if (!cubeOn) { cubeValid = false; return; }
	const D3DXMATRIX& invView = TheRenderManager->InvViewMatrix;
	const double dx = (double)invView._41 - cubeInvView._41, dy = (double)invView._42 - cubeInvView._42,
		dz = (double)invView._43 - cubeInvView._43;
	void* cell = Player ? Player->parentCell : nullptr;
	const bool jumped = dx * dx + dy * dy + dz * dz > 1000.0 * 1000.0;
	// UNOFFICIAL 2026-10-18: FrameNumber, not UpdateConstants calls: with those (two a frame) 'cubeFrame + 1 != frame' was true every
	// frame, so the cube was emptied every frame and never built up what was seen around.
	const UINT now = TheFrameRateManager->FrameNumber;
	const bool empty = !cubeValid || cubeFrame + 1 != now || cell != cubeCell || jumped;
	cubeSteps++;
	if (empty) cubeEmptied++;
	if (empty && cubeValid) {	// UNOFFICIAL 2026-11-01 (SessionLog / frame journal): the cube started again from nothing
		SessionLog::Count.cubeRestarts++;
		FRAME_JOURNAL("reflection cube restarted (%s)", cell != cubeCell ? "cell change" : jumped ? "camera jump" : "not stepped last frame");
	}
	RenderCube(Device, empty);
	cubeCell = cell;
	cubeValid = true;
	cubeFrame = now;
	cubeInvView = invView;
}

// The surroundings cube (techniques 5 Capture, 6 Filter): each face of the new capture cube from last frame's and the
// image; then every face of every mip of the reflection cube from the new capture. The techniques
// unbind the cube they write (Texture[n] = NoTexture), so a cube is never read and written in the same pass.
void ReflectionsEffect::RenderCube(IDirect3DDevice9* Device, bool reset) {
	const int write = captureIndex ^ 1;
	Cubes.CaptureLastSlot = Cubes.Capture[captureIndex];
	Cubes.CaptureNewSlot = Cubes.Capture[write];
	Cubes.EnvSlot = Cubes.Env;
	// The world cubemap for Capture (CubeMode 2): the Vulkan pass binds it itself (ExtRender, ReflWorldCubeSlot); the D3D9 technique
	// reads it through stage 10, TESR_ReflectionsEnv's sampler, which Capture does not otherwise read (Filter, next, gets Env back
	// there after ClearPassTextures). (2026-11-24 review: no separate TESR_ReflectionsWorldCube slot: nothing sampled it by name.)
	SetPassTexture(10, Cubes.World ? (IDirect3DBaseTexture9*)Cubes.World : (IDirect3DBaseTexture9*)Cubes.Capture[captureIndex]);
	for (int f = 0; f < 6; f++) {
		IDirect3DSurface9* face = Cubes.CaptureFace[write][f];
		Constants.Cube = D3DXVECTOR4((float)f, (float)cubeSize, 0.0f, reset ? 1.0f : 0.0f);
		Device->SetRenderTarget(0, face);
		Render(Device, face, face, 5, false, nullptr);
	}
	ClearPassTextures();
	captureIndex = write;
	for (UINT m = 0; m < cubeLevels; m++) {
		for (int f = 0; f < 6; f++) {
			IDirect3DSurface9* face = Cubes.EnvFace[m][f];
			Constants.Cube = D3DXVECTOR4((float)f, (float)(cubeSize >> m), (float)m, 0.0f);
			Device->SetRenderTarget(0, face);
			Render(Device, face, face, 6, false, nullptr);
		}
	}
}

// --- The Vulkan passes (NVR DXVK) -----------------------------------------------------------------------------------
// UNOFFICIAL 2026-10-25 (NVR DXVK): all eight techniques as Compute\Reflections<Technique>.frag (Reflections.glsl holds what they
// share), line for line. Render calls this per technique as it calls the D3D9 technique: the half-resolution passes, the cube
// faces and the material copy draw into the target the caller set (ExtDrawTo), the composite through the frame chain
// (ExtFullScreen). Every pass declares the same bindings: what a technique does not read, and its own target, get a placeholder
// (the depth buffer, or the other capture cube), as the techniques unbind their target (Texture[n] = NoTexture). The constants
// (four matrices: 560 bytes) go to a uniform buffer, uploaded only when they change (the 48 cube draws differ only in
// TESR_ReflectionsCube, which is in the push block). Sampler states as the .fx declares them; TESR_ReflectionsEnv's LINEAR mip
// filter needs extension 1.3 (MipSampler), otherwise, or without the three cubes, the effect keeps its D3D9 techniques.
namespace {
	// The Constants block of Reflections.glsl (std140; the matrices as the effect's SetMatrix uploads them).
	struct ReflUniforms {
		D3DXMATRIX	projection, view, shadowOrtho, reproject;
		D3DXVECTOR4	reciprocalResolution, skyColor, horizonColor, waterSettings;
		D3DXVECTOR4	data, data2, data3, data4, layout, cube2, grid, grid2, grid3, material;
		D3DXVECTOR4	depthConstants, cameraData, cameraPosition, sky, flags;
		D3DXVECTOR4	material2;	// UNOFFICIAL 2026-10-30 x 1: TESR_MaterialBuffer's roughness for the floor guess
		D3DXVECTOR4	weapon;		// UNOFFICIAL 2026-10-30 x on, y WeaponFovScale, z strength, w roughness without material data
		D3DXVECTOR4	renderScale;	// UNOFFICIAL 2026-11-03 TESR_RenderScale: xy the rect frame's scale, zw 1 / xy; 1 in a native frame
		D3DXVECTOR4	flashPos, flashDir, flashColor, flashLook;	// UNOFFICIAL 2026-11-07 (perf-reflfix2) KeepFlashlight (ReflectionsComposite.frag)
		D3DXVECTOR4	mirrorLamp, sunDirection;	// UNOFFICIAL 2026-11-08 (perf-reflfix3) MirrorLampHighlight (ReflLampHighlight.glsl)
		D3DXVECTOR4	puddle, puddle2;	// 2026-11-08 Puddles (PuddlesShaders::ReflectionData): the standing water's field (Reflections.glsl PuddleStanding)
		D3DXVECTOR4	wetFx, wetFx2;		// 2026-11-19 WetnessEffects consolidation + AlbedoBuffer/GBufferV2 flags
		D3DXVECTOR4	skySh[9];			// TESR_SkyIrradianceObjects[0..8]
		D3DXVECTOR4	skyLowColor, sunPosition, skyData, sunAmount, sunDiskColor, sunsetColor;	// SkylightingMode 1 WetSkyReflection
	};
	ReflUniforms ReflUploaded;	// what the uniform buffer holds (one effect instance)
	struct ReflPush { D3DXVECTOR4 cube; UInt32 linearIndex, pointIndex, mipIndex, pass; };

	// Set 1: the textures in the .fx's sampler order (binding = slot); set 2: the constants; the samplers' heap indices at 16, 20, 24.
	const NVR_EXT_BINDING_DESC ReflBindings[] = {
		{ 1, 0,  NVR_EXT_BIND_SAMPLED_IMAGE, 0,  NVR_EXT_VIEW_2D,   FALSE, 0 },	// TESR_RenderedBuffer
		{ 1, 1,  NVR_EXT_BIND_SAMPLED_IMAGE, 1,  NVR_EXT_VIEW_2D,   FALSE, 0 },	// TESR_DepthBuffer
		{ 1, 2,  NVR_EXT_BIND_SAMPLED_IMAGE, 2,  NVR_EXT_VIEW_2D,   FALSE, 0 },	// TESR_NormalsBuffer
		{ 1, 3,  NVR_EXT_BIND_SAMPLED_IMAGE, 3,  NVR_EXT_VIEW_2D,   FALSE, 0 },	// TESR_DepthBufferViewModel
		{ 1, 4,  NVR_EXT_BIND_SAMPLED_IMAGE, 4,  NVR_EXT_VIEW_2D,   FALSE, 0 },	// TESR_ReflectionsTrace
		{ 1, 5,  NVR_EXT_BIND_SAMPLED_IMAGE, 5,  NVR_EXT_VIEW_2D,   FALSE, 0 },	// TESR_ReflectionsBuffer
		{ 1, 6,  NVR_EXT_BIND_SAMPLED_IMAGE, 6,  NVR_EXT_VIEW_2D,   FALSE, 0 },	// TESR_ReflectionsTemp
		{ 1, 7,  NVR_EXT_BIND_SAMPLED_IMAGE, 7,  NVR_EXT_VIEW_2D,   FALSE, 0 },	// TESR_ReflectionsHistory
		{ 1, 8,  NVR_EXT_BIND_SAMPLED_IMAGE, 8,  NVR_EXT_VIEW_CUBE, FALSE, 0 },	// TESR_ReflectionsCapture
		{ 1, 9,  NVR_EXT_BIND_SAMPLED_IMAGE, 9,  NVR_EXT_VIEW_CUBE, FALSE, 0 },	// TESR_ReflectionsCaptureNew
		{ 1, 10, NVR_EXT_BIND_SAMPLED_IMAGE, 10, NVR_EXT_VIEW_CUBE, FALSE, 0 },	// TESR_ReflectionsEnv
		{ 1, 11, NVR_EXT_BIND_SAMPLED_IMAGE, 11, NVR_EXT_VIEW_2D,   FALSE, 0 },	// TESR_OrthoMapBuffer
		{ 1, 12, NVR_EXT_BIND_SAMPLED_IMAGE, 12, NVR_EXT_VIEW_2D,   FALSE, 0 },	// TESR_ReflectionsGridLight
		{ 1, 13, NVR_EXT_BIND_SAMPLED_IMAGE, 13, NVR_EXT_VIEW_2D,   FALSE, 0 },	// TESR_ReflectionsGridColor
		{ 1, 14, NVR_EXT_BIND_SAMPLED_IMAGE, 14, NVR_EXT_VIEW_2D,   FALSE, 0 },	// NVR_ReflectionsSkyVis
		{ 1, 15, NVR_EXT_BIND_SAMPLED_IMAGE, 15, NVR_EXT_VIEW_2D,   FALSE, 0 },	// NVR_ReflectionsMaterial
		{ 2, 0,  NVR_EXT_BIND_UNIFORM_BUFFER, 0, NVR_EXT_VIEW_2D,   FALSE, 0 },	// Constants
		{ 0, 0,  NVR_EXT_BIND_SAMPLER,        0, NVR_EXT_VIEW_2D,   FALSE, 16 },	// LINEAR, CLAMP
		{ 0, 0,  NVR_EXT_BIND_SAMPLER,        1, NVR_EXT_VIEW_2D,   FALSE, 20 },	// POINT, CLAMP
		{ 0, 0,  NVR_EXT_BIND_SAMPLER,        2, NVR_EXT_VIEW_2D,   FALSE, 24 },	// LINEAR, CLAMP, MIPFILTER LINEAR
		{ 1, 23, NVR_EXT_BIND_SAMPLED_IMAGE, 22, NVR_EXT_VIEW_2D,   FALSE, 0 },	// UNOFFICIAL 2026-10-29 TESR_GlassMask (index 20: after the samplers)
		{ 1, 24, NVR_EXT_BIND_SAMPLED_IMAGE, 23, NVR_EXT_VIEW_2D,   FALSE, 0 },	// UNOFFICIAL 2026-10-30 TESR_MaterialBuffer (index 21)
		{ 1, 25, NVR_EXT_BIND_SAMPLED_IMAGE, 24, NVR_EXT_VIEW_2D,   FALSE, 0 },	// UNOFFICIAL 2026-10-30 TESR_CloudSkyProbe (index 22)
		{ 1, 27, NVR_EXT_BIND_SAMPLED_IMAGE, 26, NVR_EXT_VIEW_2D,   FALSE, 0 },	// UNOFFICIAL 2026-11-09 TESR_WeaponMask (index 23)
	};
	const UINT ReflTextureCount = 16;
	const UINT ReflAlbedoSlot = 27;	// 2026-11-19 TESR_AlbedoBuffer (set 1, binding 28, ReflectionsComposite.frag)
	const UINT ReflCapNormSlot = 28;// 2026-11-19 CapturedNormals::Texture COLOR3 (set 1, binding 29, ReflectionsComposite.frag)
	const UINT ReflWorldCubeSlot = 29;	// 2026-11-24 TESR_ReflectionsWorldCube (set 1, binding 30, ReflectionsCapture.frag)

	IDirect3DBaseTexture9* SlotTexture(const char* name) {
		std::string slotName = name;
		IDirect3DBaseTexture9** slot = TheTextureManager->GetTextureSlotByName(slotName);
		return slot ? *slot : nullptr;
	}
	// The constants from the same registered memory the effect's SetCT uploads.
	const D3DXVECTOR4* Registered(const char* name) {
		auto found = TheShaderManager->ConstantsTable.find(name);
		return found == TheShaderManager->ConstantsTable.end() ? nullptr : found->second;
	}
}

void ReflectionsEffect::Render(IDirect3DDevice9* Device, IDirect3DSurface9* Target, IDirect3DSurface9* Rendered, UINT techniqueIndex, bool ClearTarget, IDirect3DSurface9* Source) {
	// 2026-11-19 RenderScale < 1: allow Vulkan composite (technique 0) and surroundings cube (5, 6) when NvrDxvkPasses is on even in sub-rect frames
	// (EffectRecord::ExtFullScreen sets the sub-rect viewport, and ReflectionsComposite.frag / Capture maps uv via screenToRect).
	if ((techniqueIndex == 0 || techniqueIndex == 5 || techniqueIndex == 6) && RenderRect::Active()) {
		if (!Enabled || !Effect || !ShouldRender()) { NoteSkip(); return; }
		const bool extOk = techniqueIndex == 0 ? (TheSettingManager->SettingsMain.Main.NvrDxvkPasses && DxvkCompute::Available()) : (DxvkCompute::PassesOnRect() && !DxvkCompute::KeptOnD3D9(Name));
		if (!ExtFailed && extOk && !Sm6Covers(techniqueIndex) && ExtRender(Device, Target, Rendered, techniqueIndex, ClearTarget, Source)) {
			ClearPassTextures();
			return;
		}
	}
	EffectRecord::Render(Device, Target, Rendered, techniqueIndex, ClearTarget, Source);
}

bool ReflectionsEffect::ExtRender(IDirect3DDevice9* Device, IDirect3DSurface9* RenderTarget, IDirect3DSurface9* RenderedSurface, UINT techniqueIndex, bool ClearRenderTarget, IDirect3DSurface9* SourceBuffer) {
	if (techniqueIndex > 7 || ClearRenderTarget || (techniqueIndex == 7 && !ReflMaterial::CompiledIn())) return false;
	static const char* const spvNames[8] = { "ReflectionsComposite", "ReflectionsTrace", "ReflectionsBlur", "ReflectionsTemporal", "ReflectionsBlur",
		"ReflectionsCapture", "ReflectionsFilter", "ReflectionsMaterial" };
	ExtPass& pass = extPasses[techniqueIndex == 4 ? 2 : techniqueIndex];
	if (!pass.Tried) {
		pass.Tried = true;
		if (techniqueIndex == 0) {
			// 2026-11-19 ReflectionsComposite.frag: + TESR_AlbedoBuffer (binding 28) and CapturedNormals COLOR3 (binding 29).
			NVR_EXT_BINDING_DESC bindings[_countof(ReflBindings) + 2];
			memcpy(bindings, ReflBindings, sizeof(ReflBindings));
			bindings[_countof(ReflBindings)] = { 1, 28, NVR_EXT_BIND_SAMPLED_IMAGE, ReflAlbedoSlot, NVR_EXT_VIEW_2D, FALSE, 0 };
			bindings[_countof(ReflBindings) + 1] = { 1, 29, NVR_EXT_BIND_SAMPLED_IMAGE, ReflCapNormSlot, NVR_EXT_VIEW_2D, FALSE, 0 };
			pass.Pipeline = DxvkCompute::CreateGraphicsPipeline(spvNames[0], bindings, _countof(bindings), sizeof(ReflPush), true);
		}
		else if (techniqueIndex == 2 || techniqueIndex == 4) {
			// UNOFFICIAL 2026-10-29: the blur passes also declare the removed RT reflections' hit-distance share (set 1, binding 22, image
			// slot 21): a placeholder, and push cube.w 0 (the blur as without RT).
			NVR_EXT_BINDING_DESC bindings[_countof(ReflBindings) + 1];
			memcpy(bindings, ReflBindings, sizeof(ReflBindings));
			bindings[_countof(ReflBindings)] = { 1, 22, NVR_EXT_BIND_SAMPLED_IMAGE, ReflTextureCount + 5, NVR_EXT_VIEW_2D, FALSE, 0 };
			pass.Pipeline = DxvkCompute::CreateGraphicsPipeline(spvNames[techniqueIndex], bindings, _countof(bindings), sizeof(ReflPush), true);
		}
		else if (techniqueIndex == 5) {
			NVR_EXT_BINDING_DESC bindings[_countof(ReflBindings) + 1];
			memcpy(bindings, ReflBindings, sizeof(ReflBindings));
			bindings[_countof(ReflBindings)] = { 1, 30, NVR_EXT_BIND_SAMPLED_IMAGE, ReflWorldCubeSlot, NVR_EXT_VIEW_CUBE, FALSE, 0 };
			pass.Pipeline = DxvkCompute::CreateGraphicsPipeline(spvNames[techniqueIndex], bindings, _countof(bindings), sizeof(ReflPush), true);
		}
		else pass.Pipeline = DxvkCompute::CreateGraphicsPipeline(spvNames[techniqueIndex], ReflBindings, _countof(ReflBindings), sizeof(ReflPush), true);
	}
	ID3D9NvrExtSampler* linear = DxvkCompute::LinearClamp();
	ID3D9NvrExtSampler* point = DxvkCompute::PointClamp();
	ID3D9NvrExtSampler* mip = DxvkCompute::MipSampler(false, NVR_EXT_ADDRESS_CLAMP);
	if (!pass.Pipeline || !linear || !point || !mip) return false;

	const D3DXVECTOR4* projection = Registered("TESR_ProjectionTransform");
	const D3DXVECTOR4* view = Registered("TESR_ViewTransform");
	const D3DXVECTOR4* shadowOrtho = Registered("TESR_ShadowCameraToLightTransformOrtho");
	const D3DXVECTOR4* reciprocal = Registered("TESR_ReciprocalResolution");
	const D3DXVECTOR4* skyColor = Registered("TESR_SkyColor");
	const D3DXVECTOR4* horizonColor = Registered("TESR_HorizonColor");
	const D3DXVECTOR4* waterSettings = Registered("TESR_WaterSettings");
	const D3DXVECTOR4* depthConstants = Registered("TESR_DepthConstants");
	const D3DXVECTOR4* cameraData = Registered("TESR_CameraData");
	const D3DXVECTOR4* cameraPosition = Registered("TESR_CameraPosition");
	if (!projection || !view || !shadowOrtho || !reciprocal || !skyColor || !horizonColor || !waterSettings || !depthConstants || !cameraData || !cameraPosition)
		return false;

	// The textures as SetCT binds them. Those read without a guard must exist; the guarded ones (the light grid, the sky
	// visibility, the material buffer, the ortho map without the roof test) take the placeholder when absent, which is never read.
	IDirect3DBaseTexture9* depth = SlotTexture("TESR_DepthBuffer");
	IDirect3DBaseTexture9* normals = FdReflNormals(Device, SlotTexture("TESR_NormalsBuffer"));	// (2026-11-15 DeferredReflections: the shading normals while on)
	IDirect3DBaseTexture9* viewModel = SlotTexture("TESR_DepthBufferViewModel");
	IDirect3DBaseTexture9* ortho = SlotTexture("TESR_OrthoMapBuffer");
	const bool cubePass = (techniqueIndex == 5 || techniqueIndex == 6);
	if (!depth || (!cubePass && !normals) || !viewModel || !TheTextureManager->RenderedTexture ||
		(!cubePass && !ortho && Constants.Data4.y > 0.5f) ||
		!Cubes.Capture[0] || !Cubes.Capture[1] || !Cubes.Env)
		return false;
	const bool materialBound = materialFilled && Textures.MaterialTexture != nullptr;	// BindMaterial's test
	IDirect3DBaseTexture9* textures[ReflTextureCount] = {
		TheTextureManager->RenderedTexture, depth, normals ? normals : depth, viewModel,
		Textures.TraceTexture, Textures.BufferTexture, Textures.TempTexture, Textures.HistoryTexture,
		Cubes.CaptureLastSlot ? Cubes.CaptureLastSlot : Cubes.Capture[0], Cubes.CaptureNewSlot ? Cubes.CaptureNewSlot : Cubes.Capture[1], Cubes.Env,
		ortho ? ortho : depth, GridLightSlot ? GridLightSlot : depth, GridColorSlot ? GridColorSlot : depth,
		extSkyTexture ? extSkyTexture : depth, materialBound ? Textures.MaterialTexture : depth };
	// A pass never reads its own target.
	switch (techniqueIndex) {
		case 1: textures[4] = textures[6] = depth; break;	// Trace -> Trace (Temporal on) or Temp
		case 2: textures[4] = depth; break;					// Blur X -> Trace
		case 3: textures[6] = depth;						// Temporal -> Temp
			if (ObjectMotion::Ready()) textures[11] = ObjectMotion::Texture;	// UNOFFICIAL 2026-10-29 ObjectMotion (push.pass 2 below)
			break;
		case 4: textures[5] = depth; break;					// Blur Y -> Buffer
		case 5:												// Capture -> a face of the new capture cube (SSR buffers may be parked when Enabled == false)
			textures[4] = textures[5] = textures[6] = textures[7] = depth;
			textures[9] = textures[8];
			textures[14] = textures[15] = depth;
			break;
		case 6:												// Filter -> a face of the reflection cube
			textures[4] = textures[5] = textures[6] = textures[7] = depth;
			textures[10] = textures[9];
			textures[14] = textures[15] = depth;
			break;
		case 7: textures[15] = depth; break;				// MaterialCapture -> the material buffer
	}
	for (UINT i = 0; i < ReflTextureCount; i++) if (!textures[i]) return false;

	ReflUniforms uniforms = {};
	memcpy(&uniforms.projection, projection, sizeof(D3DXMATRIX));
	memcpy(&uniforms.view, view, sizeof(D3DXMATRIX));
	memcpy(&uniforms.shadowOrtho, shadowOrtho, sizeof(D3DXMATRIX));
	uniforms.reproject = Constants.Reproject;
	uniforms.reciprocalResolution = *reciprocal;
	uniforms.skyColor = *skyColor;
	uniforms.horizonColor = *horizonColor;
	uniforms.waterSettings = *waterSettings;
	uniforms.data = Constants.Data;
	uniforms.data2 = Constants.Data2;
	uniforms.data3 = Constants.Data3;
	uniforms.data4 = Constants.Data4;
	uniforms.layout = Constants.Layout;
	uniforms.cube2 = Constants.Cube2;
	uniforms.grid = Constants.Grid;
	uniforms.grid2 = Constants.Grid2;
	uniforms.grid3 = Constants.Grid3;
	// (2026-11-06) MirrorSmoothOnly: the sign tells the shaders (Reflections.glsl Reflectivity): negative = only surfaces under roughness 0.05
	uniforms.grid3.w = Settings.MirrorSmoothOnly ? -Settings.Mirror : Settings.Mirror;	// UNOFFICIAL 2026-11-05 Mirror: the reflecting surfaces' F0 floor, 0.04 .. 1 (ReflectionsComposite.frag)
	uniforms.material = Constants.Material;
	uniforms.material.w = GlassMask::ThisFrame() ? Settings.GlassReflect * (TheShaderManager->GameState.isExterior ? Settings.ReflectivityExterior : Settings.ReflectivityInterior) : 0.0f;	// UNOFFICIAL 2026-10-29
	uniforms.depthConstants = *depthConstants;
	uniforms.cameraData = *cameraData;
	uniforms.cameraPosition = *cameraPosition;
	uniforms.sky = extSky;
	uniforms.flags = D3DXVECTOR4(ReflMaterial::CompiledIn() ? 1.0f : 0.0f, ReflMaterial::AddCompiledIn() ? 1.0f : 0.0f,
		ReflMaterial::OccCompiledIn() ? 1.0f : 0.0f, materialBound ? 1.0f : 0.0f);
	// UNOFFICIAL 2026-10-30 MaterialBufferRoughness: the material buffer (core/CapturedNormals.h, [Main.Main.Quality] MaterialBuffer) when
	// this build registers it and it is made; looked up once, by name, so a build without it simply leaves this off.
	static IDirect3DBaseTexture9** materialBuffer = nullptr;
	static bool materialLooked = false;
	// 2026-11-12 Puddles & 2026-11-19 WetnessEffects / GBufferV2: look up TESR_MaterialBuffer when needed
	PuddlesShaders* puddlesMask = TheShaderManager->Shaders.Puddles;
	const bool puddleMask = puddlesMask && puddlesMask->ReflectionsWanted() && !CapturedNormals::AlbedoCompiledIn();
	const bool wantMatBuf = Settings.MaterialBufferRoughness || puddleMask || Constants.WetFx.x > 0.5f || CapturedNormals::V2Compiled;
	if (wantMatBuf && !materialLooked) {
		materialLooked = true;
		std::string name = "TESR_MaterialBuffer";
		materialBuffer = TheTextureManager->GetTextureSlotByName(name);
		Logger::Log("UNOFFICIAL Reflections MaterialBufferRoughness: %s", materialBuffer ? "TESR_MaterialBuffer found" : "no TESR_MaterialBuffer in this build: off");
	}
	IDirect3DBaseTexture9* matbuf = wantMatBuf && materialBuffer ? *materialBuffer : nullptr;
	// UNOFFICIAL 2026-10-30 CloudSky: the cloud sky probe (VolumetricClouds RenderSkyProbe), outdoors, while it is fresh.
	VolumetricCloudsEffect* clouds = TheShaderManager->Effects.VolumetricClouds;
	IDirect3DTexture9* cloudSky = Settings.CloudSky && clouds && clouds->Enabled && clouds->SkyProbeReady() && TheShaderManager->GameState.isExterior ?
		clouds->Textures.SkyProbeTexture : nullptr;
	float cloudBrightness = 1.0f;
	{
		auto found = TheShaderManager->ConstantsTable.find("TESR_CloudsLayout");
		if (found != TheShaderManager->ConstantsTable.end() && found->second) cloudBrightness = found->second->w;
	}
	// x: bit 1 the roughness the shaders lit with (MaterialBufferRoughness / WetFx / GBufferV2), bit 2 the puddle mask (2026-11-12),
	// bit 4 (2026-11-20) the 1st-person viewmodel was captured into the G-buffer this frame (so weapon pixels hold own material/albedo, not stale background)
	const bool vmCaptured = CapturedNormals::VmCapturedThisFrame(TheFrameRateManager->FrameNumber);
	uniforms.material2 = D3DXVECTOR4((matbuf && (Settings.MaterialBufferRoughness || Constants.WetFx.x > 0.5f || CapturedNormals::V2Compiled) ? 1.0f : 0.0f) +
		(matbuf && puddleMask ? 2.0f : 0.0f) + (vmCaptured ? 4.0f : 0.0f), cloudSky ? 1.0f : 0.0f, cloudBrightness, Settings.WeaponMetal);	// w: WeaponMetal (2026-10-30)
	IDirect3DBaseTexture9* skySlot = cloudSky;
	// UNOFFICIAL 2026-10-30/2026-11-24 weapon reflections: the Vulkan trace handles the weapon.
	const bool weaponOn = weaponFrame;
	// UNOFFICIAL 2026-11-09 WeaponMask (core/WeaponMask.h): x 2 = this frame's first-person pass left the weapon's own pixels in TESR_WeaponMask, so the
	// hands and arms do not reflect (Reflections.glsl WeaponAt); 1 = the whole first-person model (WeaponHands on, or no mask this frame)
	IDirect3DTexture9* weaponMask = weaponOn && WeaponMask::Wanted && WeaponMask::ReadyThisFrame() ? WeaponMask::Texture : nullptr;
	uniforms.weapon = D3DXVECTOR4(weaponOn ? (weaponMask ? 2.0f : 1.0f) : 0.0f, WeaponFovScale(), Settings.Weapon * (TheShaderManager->GameState.isExterior ? Settings.ReflectivityExterior : Settings.ReflectivityInterior),
		Settings.WeaponRoughness);
	// UNOFFICIAL 2026-11-03 RenderScale < 1: in a rect frame the passes drawn here
	// keep to its top-left part, as the .fx's techniques do with TESR_RenderScale.
	uniforms.renderScale = RenderRect::Active() ? D3DXVECTOR4(RenderRect::ScaleX, RenderRect::ScaleY, 1.0f / RenderRect::ScaleX, 1.0f / RenderRect::ScaleY) :
		D3DXVECTOR4(1.0f, 1.0f, 1.0f, 1.0f);
	// UNOFFICIAL 2026-11-07 (perf-reflfix2, the flashlight team: the beam's spot faded on mirrors and metal) KeepFlashlight: the composite
	// mixes the reflection over a share of the surface's lit colour, the flashlight's highlight on it included, while no ray ever sees the
	// flashlight itself; the composite adds that share of its highlight back (ReflectionsComposite.frag FlashlightHighlight)
	uniforms.flashPos = uniforms.flashDir = uniforms.flashColor = uniforms.flashLook = D3DXVECTOR4(0.0f, 0.0f, 0.0f, 0.0f);
	{	// (2026-11-08 perf-reflfix3: filled whenever the flashlight is on: MirrorLampHighlight keeps its glint; KeepFlashlight = flashLook.z)
		D3DXVECTOR4 fl[3];
		if (FlashlightDeferred::LightParams(fl)) {
			const float gamma = LinearScene::Gamma > 1.0f ? LinearScene::Gamma : 2.2f, e = 2.2f / gamma;	// (to the composite's linear space)
			uniforms.flashPos = fl[0];
			uniforms.flashDir = fl[1];
			uniforms.flashColor = D3DXVECTOR4(powf((std::max)(fl[2].x, 0.0f), e), powf((std::max)(fl[2].y, 0.0f), e), powf((std::max)(fl[2].z, 0.0f), e), fl[2].w);
			uniforms.flashLook = D3DXVECTOR4(TheShaderManager->Effects.Flashlight->Deferred.Falloff, 2.0f, Settings.KeepFlashlight ? 1.0f : 0.0f, 0.0f);	// (y the cap: 2026-11-08 perf-reflfix3 8 -> 2, the glint of the light in a mirror bloomed into an orb; z KeepFlashlight)
		}
	}
	// UNOFFICIAL 2026-11-08 (perf-reflfix3) MirrorLampHighlight (ReflLampHighlight.glsl): the point lamps' highlight on mirror-smooth / chrome
	// pixels the reflection covers, scaled to this (0 = gone, 1 = as before); the sun's glint kept (its direction), the flashlight's too
	{
		const D3DXVECTOR4& sun = TheShaderManager->ShaderConst.SunDir;
		D3DXVECTOR3 toSun(sun.x, sun.y, sun.z);
		if (D3DXVec3Length(&toSun) > 1.0e-4f) D3DXVec3Normalize(&toSun, &toSun);
		const float clearcoat = (TheShaderManager && TheShaderManager->Shaders.PBR) ? TheShaderManager->Shaders.PBR->MetalSettings.Clearcoat : 0.0f;
		const float pearlescence = (TheShaderManager && TheShaderManager->Shaders.PBR) ? TheShaderManager->Shaders.PBR->MetalSettings.Pearlescence : 0.0f;
		uniforms.mirrorLamp = D3DXVECTOR4(1.0f - Settings.MirrorLampHighlight, 12.0f, TheShaderManager->GameState.isExterior && TheShaderManager->ShaderConst.SunDir.z > 0.0f && TheShaderManager->ShaderConst.SunAmount.x > 0.0f ? 1.0f : 0.0f, clearcoat);
		uniforms.sunDirection = D3DXVECTOR4(toSun.x, toSun.y, toSun.z, pearlescence);
	}
	// 2026-11-08 Puddles: the puddles' field, so the reflections mirror them (zero: off).
	if (PuddlesShaders* puddles = TheShaderManager->Shaders.Puddles) puddles->ReflectionData(uniforms.puddle, uniforms.puddle2);
	// 2026-11-19 WetnessEffects consolidation + AlbedoBuffer/GBufferV2 F0 parity
	IDirect3DBaseTexture9* albedoTex = CapturedNormals::AlbedoTexture && CapturedNormals::AlbedoData.x > 0.5f ?
		(IDirect3DBaseTexture9*)CapturedNormals::AlbedoTexture : nullptr;
	IDirect3DBaseTexture9* capNormTex = CapturedNormals::V2Compiled && CapturedNormals::Texture && CapturedNormals::Data.x > 0.5f ?
		(IDirect3DBaseTexture9*)CapturedNormals::Texture : nullptr;
	uniforms.wetFx = Constants.WetFx;
	uniforms.wetFx2 = D3DXVECTOR4(Constants.WetFx2.x, Constants.WetFx2.y, albedoTex ? 1.0f : 0.0f, capNormTex ? 1.0f : 0.0f);
	if (SkyShaders* skySh = TheShaderManager->Shaders.Sky) {
		memcpy(uniforms.skySh, skySh->Constants.IrradianceObjects, sizeof(uniforms.skySh));
	}
	if (const D3DXVECTOR4* p = Registered("TESR_SkyLowColor")) uniforms.skyLowColor = *p; else uniforms.skyLowColor = *horizonColor;
	if (const D3DXVECTOR4* p = Registered("TESR_SunPosition")) uniforms.sunPosition = *p;
	if (const D3DXVECTOR4* p = Registered("TESR_SkyData")) uniforms.skyData = *p; else uniforms.skyData = D3DXVECTOR4(1.0f, 1.0f, 0.0f, 0.0f);
	if (const D3DXVECTOR4* p = Registered("TESR_SunAmount")) uniforms.sunAmount = *p;
	if (const D3DXVECTOR4* p = Registered("TESR_SunDiskColor")) uniforms.sunDiskColor = *p;
	if (const D3DXVECTOR4* p = Registered("TESR_SunsetColor")) uniforms.sunsetColor = *p;
	ID3D9NvrExtBuffer* buffer = extUniforms.Buffer;
	if (!buffer || memcmp(&uniforms, &ReflUploaded, sizeof(uniforms))) {
		buffer = ExtUniforms(extUniforms, &uniforms, sizeof(uniforms));
		if (!buffer) return false;
		ReflUploaded = uniforms;
	}

	NVR_EXT_RESOURCE_BINDING resources[_countof(ReflBindings) + 8] = {};	// (+ the composite's Albedo and CapNorm, the capture's world cube)
	for (UINT i = 0; i < ReflTextureCount; i++) {
		resources[i].Slot = i; resources[i].Type = NVR_EXT_BIND_SAMPLED_IMAGE; resources[i].pResource = textures[i];
	}
	resources[16].Slot = 0; resources[16].Type = NVR_EXT_BIND_UNIFORM_BUFFER; resources[16].pResource = buffer;
	resources[17].Slot = 0; resources[17].Type = NVR_EXT_BIND_SAMPLER; resources[17].pResource = linear;
	resources[18].Slot = 1; resources[18].Type = NVR_EXT_BIND_SAMPLER; resources[18].pResource = point;
	resources[19].Slot = 2; resources[19].Type = NVR_EXT_BIND_SAMPLER; resources[19].pResource = mip;
	// UNOFFICIAL 2026-10-29 glass reflections: the glass mask (core/GlassMask.h), or the depth as a placeholder (never read: material.w 0).
	IDirect3DTexture9* glass = GlassMask::ThisFrame();
	resources[20].Slot = 22; resources[20].Type = NVR_EXT_BIND_SAMPLED_IMAGE; resources[20].pResource = glass ? (IUnknown*)glass : (IUnknown*)depth;
	resources[21].Slot = 23; resources[21].Type = NVR_EXT_BIND_SAMPLED_IMAGE; resources[21].pResource = matbuf ? (IUnknown*)matbuf : (IUnknown*)depth;	// UNOFFICIAL 2026-10-30
	resources[22].Slot = 24; resources[22].Type = NVR_EXT_BIND_SAMPLED_IMAGE; resources[22].pResource = skySlot ? (IUnknown*)skySlot : (IUnknown*)depth;	// UNOFFICIAL 2026-10-30
	resources[23].Slot = 26; resources[23].Type = NVR_EXT_BIND_SAMPLED_IMAGE; resources[23].pResource = weaponMask ? (IUnknown*)weaponMask : (IUnknown*)depth;	// UNOFFICIAL 2026-11-09 TESR_WeaponMask
	UINT resourceCount = _countof(ReflBindings);
	if (techniqueIndex == 0) {
		resources[resourceCount].Slot = ReflAlbedoSlot; resources[resourceCount].Type = NVR_EXT_BIND_SAMPLED_IMAGE;
		resources[resourceCount].pResource = albedoTex ? (IUnknown*)albedoTex : (IUnknown*)TheTextureManager->RenderedTexture;
		resourceCount++;
		resources[resourceCount].Slot = ReflCapNormSlot; resources[resourceCount].Type = NVR_EXT_BIND_SAMPLED_IMAGE;
		resources[resourceCount].pResource = capNormTex ? (IUnknown*)capNormTex : (IUnknown*)depth;
		resourceCount++;
	}
	if (techniqueIndex == 5) {
		resources[resourceCount].Slot = ReflWorldCubeSlot; resources[resourceCount].Type = NVR_EXT_BIND_SAMPLED_IMAGE;
		resources[resourceCount].pResource = Cubes.World ? (IUnknown*)Cubes.World : (IUnknown*)Cubes.Capture[captureIndex];
		resourceCount++;
	}
	ReflPush push = {};
	push.cube = Constants.Cube;
	push.pass = techniqueIndex == 4 ? 1 : (techniqueIndex == 0 && Cubes.EnvSlot) ? 1 : 0;	// Blur Y; the composite: the cube is bound
	if (techniqueIndex == 2 || techniqueIndex == 4) {
		// (the removed RT reflections' hit-distance share: the placeholder, and cube.w 0)
		resources[resourceCount].Slot = ReflTextureCount + 5; resources[resourceCount].Type = NVR_EXT_BIND_SAMPLED_IMAGE;
		resources[resourceCount].pResource = depth;
		resourceCount++;
		push.cube.w = 0.0f;
	}
	if (techniqueIndex == 3 && ObjectMotion::Ready()) push.pass = 2;	// UNOFFICIAL 2026-10-29 ObjectMotion: Temporal reads its buffer on t_ortho

	if (techniqueIndex == 0)
		return ExtFullScreen(Device, RenderTarget, RenderedSurface, SourceBuffer, pass.Pipeline, resources, resourceCount, &push, sizeof(push));
	return ExtDrawTo(pass.Pipeline, &RenderTarget, 1, resources, resourceCount, &push, sizeof(push), nullptr, ExtUv::ScreenQuad);	// FrameVS into a smaller target
}
