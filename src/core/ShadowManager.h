#pragma once

// Draws the depth maps NVR still uses (native D3D9 fork, 2026-11-27: every sun and lamp shadow map was removed with the shadows):
// the ortho (sky / rain) map (OrthoMap.h), AmbientLight's light grid sun map and the reflections' world cube. One instance, made by
// Initialize (value-initialised: members without an initialiser below start at zero) and kept for the whole session.
class ShadowManager {
public:
	static void Initialize();

	// --- The caster walk: references and scene nodes into the passes' geometry lists ---
	NiNode*					GetRefNode(TESObjectREFR*, ShadowFormsStruct*);	// null when the reference casts nothing into the map
	void					AccumChildren(NiAVObject* Root, ShadowFormsStruct*, bool isLand, bool isLOD, NiFrustumPlanes* Planes = nullptr);
	bool					IsRefracting(TESObjectREFR*);
	void					AccumObject(NiAVObject* Geometry, ShadowFormsStruct*, bool isLODLand);
	bool					OrthoSkipBlendOnly = false;	// UNOFFICIAL Skylighting v2 clean ortho map: leave out alpha-blended-only geometry (FX meshes, glass)
	void					RenderAccums();	// draws and empties every pass's list
	void					RenderShadowMap(ShadowMapSettings* Map, D3DXMATRIX* LightViewProj);
	// RenderShadowMap in its three parts: the state (matrices, render states), the walk (LOD roots and loaded cells into the passes'
	// lists) and the draws (viewport, clear, the lists).
	void					BeginShadowMap(ShadowMapSettings* ShadowMap, D3DXMATRIX* ViewProj);
	void					WalkShadowMap(ShadowMapSettings* ShadowMap);
	void					DrawShadowMap(ShadowMapSettings* ShadowMap);
	void					AccumExteriorCell(TESObjectCELL*, ShadowMapSettings* Map);
	void					RenderShadowMaps();	// every map of the frame (the hook on the game's shadow render calls it)
	void					RenderReflectionCubeFace(ShadowSceneLight** castLamps, NiPointLight** nearLamps);	// Tier 2 staggered 3D world cubemap face(s)
	void					RenderReflectionCubeAlone(ShadowSceneLight** castLamps, NiPointLight** nearLamps);	// the same on a frame without the other maps (2026-11-24)

	// --- The passes, one per kind of caster ---
	ShadowRenderPass*				geometryPass = nullptr;		// opaque
	AlphaShadowRenderPass*			alphaPass = nullptr;		// alpha tested
	SkinnedGeoShadowRenderPass*		skinnedGeoPass = nullptr;	// skinned (people, creatures)
	SpeedTreeShadowRenderPass*		speedTreePass = nullptr;	// SpeedTree branches and leaves
	TerrainLODPass*					terrainLODPass = nullptr;	// distant land

	// Leaf billboard axes facing the light (RecalculateBillboardVectors; vertex constants c63 / c64 of the caster shaders).
	NiVector4				BillboardRight;
	NiVector4				BillboardUp;

	// --- Shaders (Shadows\ folder), and the pair the passes currently use ---
	ShaderRecordVertex*		ShadowMapVertex = nullptr;
	ShaderRecordPixel*		ShadowMapPixel = nullptr;
	// UNOFFICIAL: ShadowMap.pso without the alpha-test discard, for opaque casters (early-Z).
	ShaderRecordPixel*		ShadowMapOpaquePixel = nullptr;
	ShaderRecordPixel*		ShadowGridColorPixel = nullptr;	// UNOFFICIAL 2026-10-14: light grid sun map, depth + colour (optional)
	ShaderRecordVertex*		ReflCubeVertex = nullptr;		// UNOFFICIAL 2026-11-24: Tier 2 dynamic 3D world cubemap shaders
	ShaderRecordPixel*		ReflCubePixel = nullptr;
	ShaderRecordVertex*		CurrentVertex = nullptr;
	ShaderRecordPixel*		CurrentPixel = nullptr;
	bool					AlphaEnabled = false;
	// Reused by AccumChildren. That runs per reference, per cell, per map, and a fresh std::stack allocated a deque block on every
	// call; clear() keeps the capacity.
	std::vector<NiAVObject*>	containersScratch;
	float					shadowMapsRenderTime = 0.0f;	// milliseconds, the last RenderShadowMaps
	bool					ShadowShadersLoaded = false;
	int						FrameCounter = 0;

private:
	bool					CheckShaderFlags(NiGeometry*);	// false: no shader property, or one that casts nothing (refraction, decals)
	void					RecalculateBillboardVectors(D3DXVECTOR3* SunDir);
};
