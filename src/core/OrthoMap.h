#pragma once

// Native D3D9 fork (2026-11-27): every sun and lamp shadow was removed. What is left of the old ShadowsExteriors effect is the top-down
// "ortho" map (a depth map of the world seen from straight above, round the camera): the rain, the snow, the puddles, the wet world, the
// cover map and the ambient occlusion's sky occlusion read it to know what is under a roof. It is not an effect (no pass, no menu
// entry): ShaderManager owns one (TheShaderManager->Ortho) and ShadowManager::RenderShadowMaps draws it when an effect asks for it
// (ShaderManager orthoRequired / orthoSkyRequired). Its settings keep their old sections: [Shaders.ShadowsExteriors.Ortho] and
// [Shaders.ShadowsExteriors.FormsOrtho] (Shaders.ShadowsExteriors.ShadowMaps CasterFadeMin / LodSkipLoaded for the caster walk).
//
// The caster walk (ShadowManager: AccumChildren, RenderShadowMap...) also draws AmbientLight's light grid sun map and the reflections'
// world cube with these types and constants.

typedef struct frustum {
	enum PLANE { PLANENEAR = 0, PLANEFAR = 1, PLANELEFT = 2, PLANERIGHT = 3, PLANETOP = 4, PLANEBOTTOM = 5 };
	PLANE PLANE;
	D3DXPLANE plane[6];
} frustum;

// Which kinds of references a map's walk draws.
struct ShadowFormsStruct {
	bool				AlphaEnabled;
	bool				Activators, Actors, Apparatus, Books, Containers, Doors, Furniture, Misc, Statics, Terrain, Trees, Lod;
	float				MinRadius, OrigMinRadius;
};

// What the old sun cascades' walk drew, as their [Shaders.ShadowsExteriors.Forms] defaults had it (everything but apparatus and books,
// MinRadius 1, LOD on): the light grid's sun map and BackDepth still walk with these.
inline ShadowFormsStruct SunCasterForms() {
	ShadowFormsStruct f = {};
	f.AlphaEnabled = true;
	f.Activators = f.Actors = f.Containers = f.Doors = f.Furniture = f.Misc = f.Statics = f.Terrain = f.Trees = f.Lod = true;
	f.Apparatus = f.Books = false;
	f.MinRadius = f.OrigMinRadius = 1.0f;
	return f;
}

// One depth map drawn by the caster walk: its projection, viewport, cull planes and forms.
struct ShadowMapSettings {
	D3DXMATRIX				ShadowCameraToLight;
	D3DVIEWPORT9			ShadowMapViewPort;
	frustum					ShadowMapFrustum;
	NiFrustumPlanes			ShadowMapFrustumPlanes;
	D3DXVECTOR4				ShadowMapCascadeCenterRadius;
	D3DXVECTOR3				CameraTranslation;  // Camera translation at the moment the map's matrix was calculated.
	D3DXVECTOR4				ClearColor;
	ShadowFormsStruct		Forms;
	float					ShadowMapResolution, ShadowMapInverseResolution, ShadowMapRadius, ShadowMapNear;
	bool					CustomClearRequired;
};

class OrthoMap {
public:
	struct SettingsStruct {
		int					Resolution = 512;
		float				Distance = 3000.0f;
		bool				LimitFrequency = false;
		int					ProbeDump = 0;	// UNOFFICIAL 2026-10-17 test tools: a new non-zero value = one caster dump (core/OrthoProbe.h)
		// UNOFFICIAL 2026-10-17 Skylighting v2 ([Shaders.AmbientOcclusion.Skylighting]; ShadowManager::RenderShadowMaps)
		bool				SkyCleanMap = true;			// alpha test on, blended-only geometry off, while v2 uses the map
		int					SkyMapRefresh = 60;			// frames between redraws when only v2 uses the map
		float				SkyMoveRefresh = 200.0f;	// camera move (units) that forces a redraw
		int					SkySettingsGeneration = 0;	// bumped by every settings load: forces a redraw
		bool				SkyOwnProjection = true;	// an explicit straight-down projection for the sky-only map (ShadowManager)
		// The caster walk ([Shaders.ShadowsExteriors.ShadowMaps], kept for the ortho map)
		float				CasterFadeMin = 0.75f;		// a fade node casts from this fade on
		bool				LodSkipLoaded = false;		// object LOD inside the loaded cells casts nothing (the full models do)
	};

	struct ConstantsStruct {
		D3DXVECTOR4		SmoothedSunDir;	// TESR_SmoothedSunDir: the sun the lit effects use (the real sun, lightly eased)
		D3DXVECTOR4		Data;			// TESR_ShadowData for the caster shaders: x pass kind, y alpha test, z 1 = plain depth, w diffuse bound
		D3DXVECTOR4		FormatData;		// TESR_ShadowFormatData (the caster shaders' format bits)
		D3DXVECTOR4		OrthoData;		// TESR_OrthoData: x the map's depth span, y 1 / resolution
		D3DXMATRIX		ShadowViewProj;	// TESR_ShadowViewProjTransform
	};

	SettingsStruct		Settings;
	ConstantsStruct		Constants = {};
	ShadowMapSettings	Map = {};	// TESR_ShadowCameraToLightTransformOrtho is Map.ShadowCameraToLight

	IDirect3DTexture9*	Texture = nullptr;	// TESR_OrthoMapBuffer (R32F depth)
	// TESR_PointShadowBuffer: 1x1, held at the "no shadow" value (r 1, g 0) the old screen shadow buffer was cleared to with the shadows
	// off. The effects that multiplied by it (AO, Specular, Underwater, the volumetric fog, the wet world, the snow) read exactly that.
	IDirect3DTexture9*	NoShadowTexture = nullptr;
	IDirect3DSurface9*	NoShadowSurface = nullptr;
	void				KeepNoShadow();		// once per frame: the 1x1 cleared again (a lost or reset target must not read as shadow)
	IDirect3DSurface9*	Surface = nullptr;
	IDirect3DSurface9*	DepthSurface = nullptr;

	void				RegisterConstants();
	void				RegisterTextures();
	void				UpdateSettings();	// on every settings load
	D3DXVECTOR3			UpdateSunDir();		// once per frame, before the maps: TESR_SmoothedSunDir
	void				UpdateDepths();		// the map's slice of the view (as the old GetCascadeDepths gave it)
	D3DXMATRIX			GetViewProj(ShadowMapSettings* map, D3DXVECTOR3* dir);	// the map's projection from dir (as the old GetCascadeViewProj)

private:
	bool				texturesMade = false;
	void				MakeTextures();
	void				ReleaseTextures();
};
