#pragma once
#include "../../core/TemporalHistoryStats.h"

// UNOFFICIAL: screen-space reflections on the ground (Effects\Reflections.fx.hlsl): wet streets mirroring the neon and the
// sky in the rain, an optional dry sheen on outdoor ground and on interior floors. Half-resolution trace, history and
// blur into its own buffers, then a full-resolution composite in the HDR chain (after Specular, before the fog).
class ReflectionsEffect : public EffectRecord
{
public:
	// UNOFFICIAL 2026-11-12 (memleak) idle targets (core/TextureManager.h, EffectRecord::TargetParkable): the four screen buffers. The env-map game shaders declare TESR_ReflectionsBuffer and read it only behind TESR_ReflReplace.x (0 while off); their cached pointer is cleared at the swap. Not the cube maps or the material buffer (made by hand)
	bool	TargetParkable(const char* SamplerName) override { return !strcmp(SamplerName, "TESR_ReflectionsTrace") || !strcmp(SamplerName, "TESR_ReflectionsBuffer") ||
		!strcmp(SamplerName, "TESR_ReflectionsTemp") || !strcmp(SamplerName, "TESR_ReflectionsHistory"); }
	ReflectionsEffect() : EffectRecord("Reflections") {};

	struct SettingsStruct {
		float	GroundSheen;	// outdoors: how much dry ground facing up reflects
		float	RainWetness;	// outdoors: how much the rain's wetness adds
		float	InteriorFloors;	// indoors: how much floors reflect
		float	Roughness;		// dry surfaces (0 mirror .. 1 matte)
		bool	MirrorSmoothOnly;	// 2026-11-06: Mirror only on surfaces whose own roughness is under 0.05 (the test room's mirror panels)
		bool	KeepFlashlight;		// 2026-11-07 (perf-reflfix2): the Vulkan composite keeps the flashlight's highlight under the reflection
		float	MirrorLampHighlight;	// 2026-11-08 (perf-reflfix3): the point lamps' highlight left on mirror / chrome pixels the reflection covers (0..1)
		float	Mirror;			// 2026-11-05: 0 real stone/tile (F0 0.04) .. 1 a true mirror (F0 1): how much of the reflection shows at any angle
		float	WetRoughness;	// wet surfaces
		float	MaxDistance;	// ray length, game units
		int		Steps;
		float	Thickness;		// how thick things count as, for a ray passing behind them
		float	Temporal;		// share of last frame's result kept (0: no history)
		bool	JitterFix;		// UNOFFICIAL 2026-11-09 TemporalJitterFix: the history read where the TAA jitter's change puts it
		float	BlurRadius;		// half-resolution texels each way
		float	DrawDistance;	// surfaces farther than this do not reflect
		bool	SkyFallback;	// outdoors: rays that find nothing take the sky
		bool	CubeMap;		// rays that find nothing take the surroundings cube
		int		CubeMode;		// 0: screen capture only, 1: screen + sky/grid fill, 2: native staggered 3D world cube + screen
		int		CubeResolution;	// face resolution (64, 128, or 256; requires restart)
		float	CubeDistance;	// world-cube capture cull distance in game units
		float	CubeCapture;	// how much of the cube each frame's view replaces
		float	CubeFade;		// how much of what is off screen fades each frame
		int		DebugView;		// 1: the reflection alone, 2: where it found something, 3: the surroundings cube (4-6: see the .fx)
		bool	GridFallback;	// UNOFFICIAL 2026-10-19: rays that find nothing on screen also take AmbientLight's light grid
		float	GridBrightness;	// its brightness
		int		MaterialAware;	// UNOFFICIAL 2026-10-20: 1 = the _rmaos materials decide what reflects (core/ReflMaterial.h); 2 = filled, not used (test)
		float	MaterialReflect;	// how much a smooth known material reflects
		float	MaterialMaxRoughness;	// known materials at least this rough do not reflect
		float	ReflectAdd;		// UNOFFICIAL 2026-10-21: 0 the reflection replaces its share of the surface's colour (as before), 1 it is added on top
		float	SpecularOcclusion;		// UNOFFICIAL 2026-10-21: how much blurred reflections dim where the surface itself is dark (0 off)
		float	SpecularOcclusionLevel;	// the surface / reflection brightness ratio that keeps all of the reflection
		float	GlassReflect;	// UNOFFICIAL 2026-10-29 (core/GlassMask.h, Vulkan passes only): how much see-through glass reflects (0 off: nothing hooked)
		bool	MaterialBufferRoughness;	// UNOFFICIAL 2026-10-30 (Vulkan passes only): the floor guess takes TESR_MaterialBuffer's roughness where written
		bool	CloudSky;		// UNOFFICIAL 2026-10-30 (Vulkan passes only, with VolumetricClouds): the sky fallback shows the clouds (the cloud sky probe)
		bool	ReplaceForward;	// UNOFFICIAL 2026-11-12: the game's env-map pass leaves out the share of its cube map that last frame's reflection covered (README "Replace, not add")
		float	ReflectivityExterior;	// UNOFFICIAL 2026-10-25 [Shaders.PBR.Main] ReflectivityExterior / Interior: times the dry sheen and
		float	ReflectivityInterior;	// MaterialReflect (not the rain's wetness); 1 = as before
		// UNOFFICIAL 2026-10-30 weapon reflections ([Shaders.Reflections.RT] Weapon*, the Vulkan trace)
		float	Weapon;				// the first-person weapon reflects its surroundings, this strong (0 off)
		float	WeaponRoughness;	// the weapon's roughness where no material data says (MaterialAware / MaterialBuffer)
		float	WeaponMetal;		// the weapon's metal guessed from its colour (grey = metal) x this, without material data
		bool	WeaponHands;		// 2026-11-09: the hands and arms of the first-person model reflect like the weapon too (off: the weapon's own pixels only, core/WeaponMask.h)
	};
	SettingsStruct	Settings;

	struct ConstantsStruct {
		D3DXVECTOR4	Data;		// x: dry reflectivity now, y: wetness now, z: dry roughness, w: wet roughness
		D3DXVECTOR4	Data2;		// x: ray length, y: steps, z: thickness scale, w: noise frame offset
		D3DXVECTOR4	Data3;		// x: history weight this frame, y: blur radius, z: debug view, w: sky fallback
		D3DXVECTOR4	Data4;		// x: draw distance
		D3DXVECTOR4	Layout;		// xy: one half-resolution texel in screen UV
		D3DXMATRIX	Reproject;	// camera-relative world -> last frame's clip space
		D3DXVECTOR4	Cube;		// x: face being drawn, y: its size, z: mip level, w: 1 = empty the cube
		D3DXVECTOR4	Cube2;		// x: capture blend, y: fade per frame, z: last mip level, w: 1 = the cube is in use
		D3DXVECTOR4	Grid;		// xyz: the light grid's corner relative to the camera, w: cell size
		D3DXVECTOR4	Grid2;		// x: 1 = the grid is in use, y: brightness, z: 1 = it carries colours
		D3DXVECTOR4	Grid3;		// rgb: the light every surface gets here (AmbientLight's, linear)
		D3DXVECTOR4	Material;	// UNOFFICIAL 2026-10-20 x: 1 = the material buffer is read, y: MaterialMaxRoughness, z: MaterialReflect
		D3DXVECTOR4	WetFx;		// 2026-11-19 WetnessEffects consolidation: x 1 = active (+2 = SkylightingMode 1), y rainWetness, z puddleWetness, w MinRainWetness
		D3DXVECTOR4	WetFx2;		// x MaxPuddleWetness, y PuddleRoughness, z AlbedoBuffer bound on stage 14 for CompositePS, w PuddlesOn
		D3DXMATRIX	ReplaceReproject;	// (2026-11-24) TESR_ReflReplaceReproject (ReplaceForward, EnvTemplate.hlsl): the same, into the frame Buffer holds
	};
	ConstantsStruct	Constants;
	IDirect3DBaseTexture9*	GridLightSlot = nullptr;	// AmbientLight's finished grid this frame (TextureManager slots)
	IDirect3DBaseTexture9*	GridColorSlot = nullptr;

	// The surroundings cube: two capture cubes (this frame's, last frame's), the blurred reflection cube with mips,
	// and (when CubeMode >= 2) a staggered 3D world-geometry cubemap rendered by ShadowManager.
	static const UINT MaxCubeLevels = 9;	// up to 256 .. 1
	UINT cubeSize = 128;
	UINT cubeLevels = 8;					// 7 for 64, 8 for 128, 9 for 256
	struct CubesStruct {
		IDirect3DCubeTexture9*	Capture[2] = { nullptr, nullptr };
		IDirect3DSurface9*		CaptureFace[2][6] = {};
		IDirect3DCubeTexture9*	Env = nullptr;
		IDirect3DSurface9*		EnvFace[MaxCubeLevels][6] = {};
		IDirect3DCubeTexture9*	World = nullptr;
		IDirect3DSurface9*		WorldFace[6] = {};
		IDirect3DSurface9*		WorldDepth = nullptr;
		IDirect3DBaseTexture9*	CaptureLastSlot = nullptr;	// what the effect's samplers read (TextureManager slots)
		IDirect3DBaseTexture9*	CaptureNewSlot = nullptr;
		IDirect3DBaseTexture9*	EnvSlot = nullptr;
	};
	CubesStruct	Cubes;

	struct TexturesStruct {
		IDirect3DTexture9* TraceTexture = nullptr;
		IDirect3DSurface9* TraceSurface = nullptr;
		IDirect3DTexture9* BufferTexture = nullptr;
		IDirect3DSurface9* BufferSurface = nullptr;
		IDirect3DTexture9* TempTexture = nullptr;
		IDirect3DSurface9* TempSurface = nullptr;
		IDirect3DTexture9* HistoryTexture = nullptr;
		IDirect3DSurface9* HistorySurface = nullptr;
		IDirect3DTexture9* MaterialTexture = nullptr;	// UNOFFICIAL 2026-10-20 MaterialAware: full resolution, made only when compiled in
		IDirect3DSurface9* MaterialSurface = nullptr;
	};
	TexturesStruct	Textures;

	void	UpdateConstants();
	void	RegisterConstants();
	void	RegisterTextures();
	void	UpdateSettings();
	bool	ShouldRender();
	void	RenderBuffers(IDirect3DDevice9* Device);	// trace, history, blur: everything before the composite
	void	UpdateForwardConstants();					// UNOFFICIAL 2026-11-12 ReplaceForward's constants: every frame, the effect on or off (ShaderManager)
	bool	PbrWantsCube() const;						// PBR metal / env-map shaders sample TESR_ReflectionsEnv even when floor SSR is off
	bool	CubeWanted();								// the cube is kept up even when no floor reflects (metal, env maps)
	bool	CubeStandaloneRunnable();					// safe to step the cube alone when floor SSR is disabled or suppressed
	bool	WorldCubeWanted();							// native 3D world-cube pass should render faces this frame
	bool	WorldCubeReady() const;						// all 6 world-cube faces are valid for the current cell/viewpoint
	int		BeginWorldCubeFaces(int outFaces[2]);		// returns 0..2 staggered face indices to render this frame
	void	MarkWorldCubeFaceRendered(int face);		// records a rendered face (0..5) in worldCubeMask
	void	RenderCubeOnly(IDirect3DDevice9* Device);	// the cube alone, on a frame RenderBuffers does not run
	bool	CubeReady() const;							// the cube was kept up last frame (what the object shaders read now)
	void	CaptureMaterial(IDirect3DDevice9* Device);	// UNOFFICIAL 2026-10-20 MaterialAware: the scene's alpha into the material buffer, before any effect draws
	void	BindMaterial();								// the material buffer on stage 15 for the next passes (ClearPassTextures unbinds it)

	// UNOFFICIAL 2026-10-25 (NVR DXVK): every technique as src\hlsl\NewVegas\Compute\Reflections*.frag (EffectRecord::ExtRender)
	void	Render(IDirect3DDevice9* Device, IDirect3DSurface9* Target, IDirect3DSurface9* Rendered, UINT techniqueIndex, bool ClearTarget, IDirect3DSurface9* Source) override;
	bool	ExtRender(IDirect3DDevice9* Device, IDirect3DSurface9* RenderTarget, IDirect3DSurface9* RenderedSurface, UINT techniqueIndex, bool ClearRenderTarget, IDirect3DSurface9* SourceBuffer) override;

private:
	ExtPass				extPasses[8];		// by technique (Blur X and Blur Y share [2])
public:
	bool				WeaponReflectionsActive() const;	// UNOFFICIAL 2026-11-24: the Vulkan weapon reflections run
private:
	bool				VulkanWeaponActive() const;
	bool				PuddlesActive = false;	// 2026-11-08 Puddles: standing water left outdoors (the passes run for it after the rain)
	float				WeaponFovScale() const;	// UNOFFICIAL 2026-10-30
	bool				weaponFrame = false;	// UNOFFICIAL 2026-10-30: this frame's trace takes the first-person weapon too ([Shaders.Reflections.RT] Weapon)
	ExtUniformBuffer	extUniforms;
	D3DXVECTOR4			extSky = D3DXVECTOR4(0.0f, 0.0f, 0.0f, 0.0f);	// NVR_ReflectionsSky as RenderBuffers set it
	IDirect3DTexture9*	extSkyTexture = nullptr;	// the sky visibility it bound on stage 14 (null: none)
	D3DXMATRIX	lastView, lastInvView, lastProj;
	D3DXVECTOR4	lastCameraPos = D3DXVECTOR4(0.0f, 0.0f, 0.0f, 0.0f);
	D3DXVECTOR2	lastJitter = D3DXVECTOR2(0.0f, 0.0f);	// UNOFFICIAL 2026-11-09 TemporalJitterFix: the depth jitter of the frame lastView is
	float		lastDenoiseScaleX = 1.0f, lastDenoiseScaleY = 1.0f;	// 2026-11-19 RenderRect sub-rect scale of the last rendered frame (ReplaceForward's lookup)
	UINT		lastRenderedFrame = 0;	// TheFrameRateManager->FrameNumber of the last frame this effect drew (UNOFFICIAL 2026-10-18: it counted
										// UpdateConstants calls, two a frame, so last frame's history and cube were never kept)
	bool		haveHistory = false;
	TemporalHistoryStats	stats;		// the trace's history use, for the log
	UINT		cubeSteps = 0, cubeEmptied = 0;	// for the log: cube updates, and how many of them started from an empty cube
	void		ReportHistory(const char* when);
	int			captureIndex = 0;		// Cubes.Capture[captureIndex] holds the latest capture
	bool		cubeValid = false;
	void*		cubeCell = nullptr;		// the cell the cube was captured in
	UINT		cubeFrame = 0;			// FrameNumber of the last cube update
	D3DXMATRIX	cubeInvView;			// the camera at the last cube update (for the jump test)
	int			worldCubeNextFace = 0;	// next staggered cubemap face (0..5) for CubeMode >= 2
	UINT		worldCubeMask = 0;		// bitmask of valid world-cube faces (0x3F when all 6 populated)
	void*		worldCubeSpace = nullptr;// the interior cell, or the worldspace outdoors, the world cube's faces were drawn in
	D3DXVECTOR3	worldCubePos = { 0.0f, 0.0f, 0.0f };
	bool		cubeOnly = false;		// RenderCubeOnly is drawing (ShouldRender lets its passes through)
	bool		materialOnly = false;	// CaptureMaterial is drawing
	bool		materialFilled = false;	// the material buffer was filled this frame
	UINT		gridFrames = 0, gridUsedFrames = 0;	// for the log: frames drawn with GridFallback on, and of them with a grid to read
	void	GridStep();							// the light grid's constants and textures for this frame's trace
	void	CubeStep(IDirect3DDevice9* Device);
	void	RenderCube(IDirect3DDevice9* Device, bool reset);
};
