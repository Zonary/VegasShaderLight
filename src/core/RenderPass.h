#pragma once
#include <unordered_map>
#include <unordered_set>

// One kind of shadow-caster draw: geometry is collected during the scene walk (AccumObject) and drawn later in one go
// (RenderAccum) with the pass's own vertex/pixel shader pair.
class RenderPass {
public:
	RenderPass() {}
	virtual ~RenderPass() { VertexShader = nullptr; PixelShader = nullptr; }

	ShaderRecordVertex*	VertexShader;	// the pass's shaders (set by ShadowManager)
	ShaderRecordPixel*	PixelShader;

	// UNOFFICIAL 2026-10-13: draw every caster double-sided (the reflection world cube sets it round its draws). Each object's own
	// cull mode otherwise skips one-sided walls seen from behind (the game uses them where the player never sees their other side).
	static inline bool TwoSided = false;
	// UNOFFICIAL 2026-10-14: while the light grid's sun map is drawn (ShadowManager, ShadowGridColor.pso), each caster's diffuse
	// texture is bound at s0 so the map records its colour; TESR_ShadowData.w says whether one was bound.
	static inline bool BindDiffuse = false;
	// UNOFFICIAL 2026-11-24: while the reflection world cubemap is drawn (ShadowManager::RenderReflectionCubeFace, ReflCube.pso),
	// each non-Hair/non-FaceGen caster's glow map (ppTextures[2]) is bound at s1; TESR_ShadowData.z says whether one was bound.
	static inline bool BindGlow = false;
	// UNOFFICIAL 2026-10-21 SunCascadeLeanDraws: set by ShadowManager around the reflection world cube's draws. Each caster after a
	// pass's first uploads only the shader constants whose values changed (SetCTLean), and the cloth / plant wind calls are left
	// out for a caster they would leave as it is (WindLeavesStill). The same draws with the same values: see RenderPass.cpp.
	static inline bool Lean = false;
	// UNOFFICIAL 2026-10-31 BackDepth (BackDepth.h): every caster's cull mode turned round, so only its back faces draw
	static inline bool FlipCull = false;
	static inline bool FirstPerson = false;	// UNOFFICIAL 2026-11-21: true during RenderViewModelShadowMap (skip cloth/plant displacement)
	static void UpdateShadowWorld(NiGeometry* Geo);
	static void BindDiffuseOf(NiGeometry* Geo);
	static void BindGlowOf(NiGeometry* Geo);

	std::stack<NiGeometry*>	GeometryList;	// collected casters, drawn and emptied by RenderAccum

	// per-pass hooks: collect a geometry (true when this pass takes it), set its shader constants, draw it, name its constants
	virtual bool AccumObject(NiGeometry* geometry) { return true; }
	// UNOFFICIAL: the test behind AccumObject without the push, so a caller can sort geometry once and push it several
	// times (ShadowManager::RenderShadowCubeMap, one walk for six faces): 0 = not this pass, 1 = this pass draws it,
	// 2 = this pass claims it but has nothing to draw (a skinned geometry with no renderable partition).
	virtual int TestObject(NiGeometry* Geo) { return 1; };
	virtual void UpdateConstants(NiGeometry* geometry) {}
	virtual void RenderGeometry(NiGeometry* geometry);
	virtual void RegisterConstants() {}

	// the game's own buffers of a geometry (plain or one skin partition) drawn with whatever shaders are bound
	void DrawGeometryBuffer(NiGeometry* geometry, NiGeometryBufferData* buffers);
	void DrawSkinnedGeometryBuffer(NiGeometry* geometry, NiGeometryBufferData* buffers, NiSkinPartition::Partition* part);
	void RenderAccum();
};


// Opaque static casters: depth only.
class ShadowRenderPass : public RenderPass {
public:
	ShadowRenderPass();

	struct ConstantsStruct {};
	ConstantsStruct Constants;

	bool AccumObject(NiGeometry* geometry);
	int TestObject(NiGeometry* geometry);
	void RegisterConstants();
	void UpdateConstants(NiGeometry* geometry);
};

// Alpha-tested casters: the diffuse texture's alpha cuts the shadow.
class AlphaShadowRenderPass : public RenderPass {
public:
	AlphaShadowRenderPass();

	struct ConstantsStruct { IDirect3DBaseTexture9* DiffuseMap; };
	ConstantsStruct Constants;

	bool AccumObject(NiGeometry* geometry);
	int TestObject(NiGeometry* geometry);
	void RegisterConstants();
	void UpdateConstants(NiGeometry* geometry);
};


// Skinned casters (actors): drawn partition by partition with their bone matrices.
class SkinnedGeoShadowRenderPass : public RenderPass {
public:
	SkinnedGeoShadowRenderPass();

	struct ConstantsStruct { D3DXVECTOR4* BoneMatrices; };
	ConstantsStruct Constants;

	bool AccumObject(NiGeometry* geometry);
	int TestObject(NiGeometry* geometry);
	void RegisterConstants();
	void UpdateConstants(NiGeometry* geometry);
	void RenderGeometry(NiGeometry* geometry);

	// UNOFFICIAL 2026-11-02 SkinnedAlphaTest: skinned casters with an alpha property (hair, fringes, ragged cloth) get the alpha
	// pass's cut-out, so only their opaque texels cast. Set by the shadow manager per map kind, with the clip pixel shader.
	static bool AlphaTest;
};


// SpeedTree branches and leaves: billboard axes and leaf corners from the game's tree shader.
class SpeedTreeShadowRenderPass : public RenderPass {
public:
	SpeedTreeShadowRenderPass();

	struct ConstantsStruct {
		D3DXVECTOR4		*BillboardRight, *BillboardUp, *LeafBase;
		IDirect3DBaseTexture9*	DiffuseMap;
	};
	ConstantsStruct Constants;

	bool AccumObject(NiGeometry* geometry);
	int TestObject(NiGeometry* geometry);
	void RegisterConstants();
	void UpdateConstants(NiGeometry* geometry);
};


// Distant land (LOD): morphs like the game's LOD land shader.
class TerrainLODPass : public RenderPass {
public:
	TerrainLODPass();

	struct ConstantsStruct {
		D3DXMATRIX		WorldTranspose;
		D3DXVECTOR4		LODLandParams, HighDetailRange;
	};
	ConstantsStruct Constants;

	bool AccumObject(NiGeometry* geometry);
	int TestObject(NiGeometry* geometry);
	void UpdateConstants(NiGeometry* geometry);
};
