#include "ClothWind.h"	// UNOFFICIAL 2026-11-21: sync c248 tracking across constant restores
#include "PortalVisibility.h"	// UNOFFICIAL 2026-11-24: skip occluded-room refs in interior reflections
#include "../effects/Puddles/PuddleMap.h"	// 2026-11-12 Puddles map mode
#include "TestTools.h"	// UNOFFICIAL: NVR_TEST_TOOLS
#include "OrthoProbe.h"	// UNOFFICIAL 2026-10-17 test tools: ortho map caster dump
#include "../effects/CoverMap/CoverMap.h"	// UNOFFICIAL 2026-10-27 Persistent wetness and snow: CoverMapOrthoFrame
#include "FlashlightLamp.h"	// the flashlight's game lamp (left out of the reflection cube's lamps)
#include "PipboyFit.h"	// UNOFFICIAL 2026-11-04: its object cleared at the start of the frame's maps

// Native D3D9 fork (2026-11-27): the sun cascades, the lamps' cube maps, the spot lights' maps, the character and view model maps and
// everything that scheduled, cached, filtered or measured them were removed with the shadows. Left: the caster walk, the ortho map
// (OrthoMap.h), AmbientLight's light grid sun map and the reflections' world cube.

void ShadowManager::Initialize() {
	static const char* const startMessage = "Starting the shadows manager (ortho map, light grid sun map, reflection cube)...";
	Logger::Log(startMessage);
	ShadowManager& sm = *(TheShadowManager = new ShadowManager());	// value-initialised: every member without an initialiser starts at zero

	// The render passes, one per caster kind (the draw code picks them by kind).
	sm.geometryPass = new ShadowRenderPass();
	sm.alphaPass = new AlphaShadowRenderPass();
	sm.skinnedGeoPass = new SkinnedGeoShadowRenderPass();
	sm.speedTreePass = new SpeedTreeShadowRenderPass();
	sm.terrainLODPass = new TerrainLODPass();

	// Shader files, all under Shadows\.
	const char* shadowDir = "Shadows\\";
	sm.ShadowMapVertex = (ShaderRecordVertex*)ShaderRecord::LoadShader("ShadowMap.vso", shadowDir);
	sm.ShadowMapPixel = (ShaderRecordPixel*)ShaderRecord::LoadShader("ShadowMap.pso", shadowDir);
	// UNOFFICIAL (from Physically-Based-Reloaded, Fable): opaque casters get a copy of the caster shader without its
	// alpha-test discard. A shader that can discard turns early depth rejection off for every caster drawn with it,
	// and an opaque caster never reaches the discard (TESR_ShadowData.y is 0). Alpha and leaf passes keep the clip shader.
	sm.ShadowMapOpaquePixel = (ShaderRecordPixel*)ShaderRecord::LoadShader("ShadowMapOpaque.pso", shadowDir);
	// UNOFFICIAL 2026-10-14: the light grid's sun map with colours; missing, the grid's bounce takes one ground colour.
	sm.ShadowGridColorPixel = (ShaderRecordPixel*)ShaderRecord::LoadShader("ShadowGridColor.pso", shadowDir);
	if (sm.ShadowGridColorPixel) sm.ShadowGridColorPixel->ClearSamplers = false;
	sm.ReflCubeVertex = (ShaderRecordVertex*)ShaderRecord::LoadShader("ReflCube.vso", shadowDir);
	sm.ReflCubePixel = (ShaderRecordPixel*)ShaderRecord::LoadShader("ReflCube.pso", shadowDir);
	if (sm.ReflCubeVertex) sm.ReflCubeVertex->ClearSamplers = false;
	if (sm.ReflCubePixel) sm.ReflCubePixel->ClearSamplers = false;
	// A missing copy falls back to the clip shader: the same image, only the early-Z gain is lost.
	if (!sm.ShadowMapOpaquePixel) {
		sm.ShadowMapOpaquePixel = sm.ShadowMapPixel;
		Logger::Log("[WARNING] ShadowMapOpaque.pso did not load; opaque casters use the alpha-test shader.");
	}

	// Samplers must not be reset on SetCT, which causes errors. A shader whose file is missing loads as null: the maps are off then
	// (it used to be dereferenced here, crashing the game at startup on an install without Shaders\VegasShaders\Shaders\Shadows).
	ShaderRecord* shadowShaders[] = { sm.ShadowMapVertex, sm.ShadowMapPixel, sm.ShadowMapOpaquePixel };
	sm.ShadowShadersLoaded = true;
	for (ShaderRecord* shader : shadowShaders) {
		if (shader) shader->ClearSamplers = false;
		else sm.ShadowShadersLoaded = false;
	}
	if (!sm.ShadowShadersLoaded)
		Logger::Log("[ERROR]: Could not load one or more of the map generation shaders (%sShaders\\Shadows). "
			"The ortho map (rain, snow, puddles, sky occlusion) is disabled. Reinstall the mod.", Paths::ShaderRootShort());

	sm.shadowMapsRenderTime = 0;
}


// Form-kind filter for GetRefNode: false when the Forms settings leave this kind out, and for land, which has its own pass.
static bool FormKindCastsShadows(UInt8 kind, ShadowFormsStruct* forms) {
	typedef TESForm::FormType Kind;
	switch (kind) {
	case Kind::kFormType_Land:				return false;	// land is walked by itself (AccumExteriorCell)
	case Kind::kFormType_Activator:			return forms->Activators;
	case Kind::kFormType_Apparatus:			return forms->Apparatus;
	case Kind::kFormType_Book:				return forms->Books;
	case Kind::kFormType_Container:			return forms->Containers;
	case Kind::kFormType_Door:				return forms->Doors;
	case Kind::kFormType_Misc:				return forms->Misc;
	case Kind::kFormType_Tree:				return forms->Trees;
	case Kind::kFormType_Furniture:			return forms->Furniture;
	case Kind::kFormType_NPC:
	case Kind::kFormType_Creature:
	case Kind::kFormType_LeveledCreature:	return forms->Actors;	// D3D9 breaks on actors for some unknown reason
	case Kind::kFormType_Stat:
	case Kind::kFormType_StaticCollection:
	case Kind::kFormType_MoveableStatic:	return forms->Statics;
	default:								return true;	// kinds without a switch of their own always cast
	}
}

/*
* Returns the given object ref's NiNode if it passes the test for excluded form types, otherwise returns NULL.
*/
NiNode* ShadowManager::GetRefNode(TESObjectREFR* Ref, ShadowFormsStruct* Forms) {
	const bool optedOut = Ref == nullptr || (Ref->flags & TESForm::FormFlags::kFormFlags_NotCastShadows) != 0;
	if (optedOut) return nullptr;

	// The form filter runs before GetNode() and the extra-data walk below, both of which are the
	// expensive part of this function. Called once per reference per cascade, so a reference the
	// filter rejects should cost only the flag test and the switch.
	if (!FormKindCastsShadows(Ref->baseForm->formType, Forms)) return nullptr;

	// GetNode() is a plain pointer read, so it stays here. The refraction test is NOT: it calls
	// into the engine to walk the reference's extra-data list. Callers apply IsRefracting()
	// after the cascade test instead, where only the references that survive it pay the cost --
	// measured at roughly 2 acceptances per 3400 references for the Near cascade.
	NiNode* root = Ref->GetNode();
	return root;
}

// Split out of GetRefNode. Walks the extra-data list, so call it as late as possible. A reference counts as refracting from
// half strength (refraction amount 0.5 or less) on; one without the extra data does not.
bool ShadowManager::IsRefracting(TESObjectREFR* Ref) {
	BSExtraData* extra = Ref->extraDataList.GetExtraData(BSExtraData::ExtraDataType::kExtraData_RefractionProperty);
	if (extra == nullptr) return false;
	const float strength = 1 - static_cast<ExtraRefractionProperty*>(extra)->refractionAmount;
	return strength >= 0.5;
}


// False for geometry without a shader property and for refraction, fire refraction and (dynamic) decal shaders: no shadow.
bool ShadowManager::CheckShaderFlags(NiGeometry* Geometry) {
	auto* bsProp = static_cast<BSShaderProperty*>(Geometry->GetProperty(NiProperty::kType_Shade));
	if (bsProp == nullptr) return false;
	const bool excluded = bsProp->GetFlag(BSSP_REFRACTION) || bsProp->GetFlag(BSSP_FIRE_REFRACTION) ||
		bsProp->GetFlag(BSSP_DECAL) || bsProp->GetFlag(BSSP_DYNAMIC_DECAL);
	return !excluded;
}


// True while a cell's land is being accumulated (AccumExteriorCell): land is never rejected as an exploded caster.
static bool AccumulatingLand = false;


// Hands one geometry to the pass that draws its kind (skinned, tree, LOD land, alpha tested, opaque).
// UNOFFICIAL 2026-11-20 (exterior ~24m dark circle with Forms.Actors = true): weapon animation mods (e.g. MMP TOZ-34 / TOZ-66)
// hide sub-meshes like "##CVSHStock:0" by scaling a bone by 1e-9 and counter-scaling the child by 1e+9; on NPCs not playing that
// animation the child sits at world scale ~1e9 with a ~26-billion-unit world bound, passes frustum tests in every cascade, and is
// pancaked to depth 0 across 100% of cascades 0..2. Reject any non-land/non-LOD caster with a non-finite or absurd scale/bound.
static inline bool IsExplodedShadowCaster(const NiGeometry* geo, bool isLandOrLOD = false) {
	if (!geo || isLandOrLOD) return false;
	const float s = geo->m_worldTransform.scale;
	if (!isfinite(s) || fabsf(s) > 1000.0f) return true;
	const NiBound* b = geo->m_kWorldBound;
	if (b && (!isfinite(b->Radius) || !isfinite(b->Center.x) || !isfinite(b->Center.y) || !isfinite(b->Center.z) || b->Radius > 1000000.0f))
		return true;
	return false;
}

void ShadowManager::AccumObject(NiAVObject* Object, ShadowFormsStruct* Forms, bool isLODLand) {
	auto* geo = static_cast<NiGeometry*>(Object);
#if NVR_TEST_TOOLS
	OP_LAND(0);								// land diagnostics (OrthoProbe::LandCount): 0 geometry reached
	if (OrthoProbe::Recording && OrthoProbe::CurrentLand) {	// UNOFFICIAL fixes-b #2: these checks do real work, run them only while recording
		if (!geo->shader) OP_LAND(1);			// 1 no shader
		else if (!CheckShaderFlags(geo)) OP_LAND(2);	// 2 shader flags (decal, refraction) or no shader property
		else if (!geometryPass->TestObject(geo)) OP_LAND(3);	// 3 the opaque pass refuses it (no buffer data / not a lighting property)
	}
#endif
	if (geo->shader == nullptr || !CheckShaderFlags(geo)) return;	// no shader, or one that casts no shadow
	if (IsExplodedShadowCaster(geo, isLODLand || AccumulatingLand)) return;
#if NVR_TEST_TOOLS
	OrthoProbe::NoteGeometry(geo);
#endif

	// UNOFFICIAL 2026-10-17 Skylighting v2 (CleanMap): in the ortho map, geometry that is only alpha BLENDED (no alpha test) does not
	// block the sky: effect meshes (Goodsprings' FXDustWhirlWind01 over the road), glass, smoke cards. Set only around that map.
	if (OrthoSkipBlendOnly) {
		NiAlphaProperty* alpha = (NiAlphaProperty*)geo->GetProperty(NiProperty::PropertyType::kType_Alpha);
		if (alpha && (alpha->flags & NiAlphaProperty::AlphaFlags::ALPHA_BLEND_MASK) && !(alpha->flags & NiAlphaProperty::AlphaFlags::TEST_ENABLE_MASK))
			return;
	}
	// Each caster goes to the first pass that accepts it; the opaque pass takes whatever is left.
	if (skinnedGeoPass->AccumObject(geo) || speedTreePass->AccumObject(geo))
		return;
	if (Forms->Lod && isLODLand && terrainLODPass->AccumObject(geo))
		return;
	if (Forms->AlphaEnabled && alphaPass->AccumObject(geo))
		return;
	geometryPass->AccumObject(geo);
}


// UNOFFICIAL (from Physically-Based-Reloaded, Fable): object LOD inside the loaded cells. Every cascade also walks the
// loaded cells' references as full models (AccumExteriorCell), so their LOD copy cast a second shadow on top -- and a
// ghost one where the full object was swapped or disabled (Base Object Swapper), since the baked LOD never changes.
// The box is BSShaderManager::kLoadedRange (centre x/y, half size z/w), the one terrain LOD is hidden under. A geometry
// is inside when its bound centre is; a node only when its whole bound is, so a block straddling the edge is walked.
static bool IsLodInLoadedCells(NiAVObject* Object) {
	NiBound* Bound = Object->m_kWorldBound;
	if (!Bound) return false;
	const float Reach = Object->IsGeometry() ? 0.0f : Bound->Radius;
	const NiPoint4* Range = BSShaderManager::kLoadedRange;
	return fabsf(Bound->Center.x - Range->x) + Reach < Range->z && fabsf(Bound->Center.y - Range->y) + Reach < Range->w;
}

// go through the Object children and sort the ones that will be rendered based on their properties
void ShadowManager::AccumChildren(NiAVObject* Root, ShadowFormsStruct* Forms, bool isLand, bool isLOD, NiFrustumPlanes* Planes) {
	if (Root == nullptr) return;

	// Land is never dropped for its size (it is all large anyway).
	auto belowMinRadius = [isLand, Forms](NiAVObject* object) { return !isLand && object->GetWorldBoundRadius() < Forms->MinRadius; };
	const bool skipLoadedLod = isLOD && !isLand && TheShaderManager->Ortho->Settings.LodSkipLoaded;
	const bool lodOfLand = isLand && isLOD;

	std::vector<NiAVObject*>& pending = containersScratch;
	pending.clear();

	// Geometry goes to its pass at once; anything else waits in the pending list for the walk below.
	auto sortOrQueue = [&](NiAVObject* object, bool lodLand) {
		if (!object->IsGeometry())
			pending.push_back(object);
		else
			AccumObject(object, Forms, lodLand);
	};
	sortOrQueue(Root, lodOfLand);

	while (!pending.empty()) {
		NiAVObject* const object = pending.back();
		pending.pop_back();
		if (object == nullptr) continue;

		NiNode* node = object->IsNiNode();
#if NVR_TEST_TOOLS
		if (isLand && !isLOD) { OP_LAND(4); if (node && (node->m_flags & NiAVObject::NiFlags::APP_CULLED)) OP_LAND(5); }	// 4 land nodes, 5 culled
#endif
		// a container: culled or (outside the land) too small to cast
		if (!node || (node->m_flags & NiAVObject::NiFlags::APP_CULLED)) continue;
		if (belowMinRadius(node)) continue;

		if (node->IsKindOf<NiSwitchNode>()) {
			// NiSwitchNode - only the active child (if there is one) goes to the shadow map.
			NiSwitchNode* switchNode = static_cast<NiSwitchNode*>(node);
			if (switchNode->m_iIndex < 0 || switchNode->m_iIndex >= node->m_children.end)
				continue;

			NiAVObject* active = node->m_children.data[switchNode->m_iIndex];
			if (!active || (skipLoadedLod && IsLodInLoadedCells(active)))
				continue;
			sortOrQueue(active, false);
			continue;
		}

		for (int i = 0; i < node->m_children.end; i++) {
			NiAVObject* child = node->m_children.data[i];
#if NVR_TEST_TOOLS
			if (isLand && !isLOD) { OP_LAND(6); if (child && (child->m_flags & NiAVObject::NiFlags::APP_CULLED)) OP_LAND(7); }	// 6 land children, 7 APP_CULLED
#endif
			// culled or (outside the land) too small to cast
			if (!child || (child->m_flags & NiAVObject::NiFlags::APP_CULLED)) continue;
			if (belowMinRadius(child)) continue;

			// Frustum culling.
			// Land and LOD: only a multibound node's own bound is tested; anything else: the child's bound.
			if (Planes) {
				if (isLand || isLOD) {
					BSMultiBoundNode* mbNode = child->IsMultiBoundNode();
#if NVR_TEST_TOOLS
					if (OrthoProbe::Recording && isLand && !isLOD) { if (mbNode) OP_LAND(8); if (mbNode && !mbNode->spMultiBound->spShape->WithinFrustum(*Planes)) OP_LAND(9); }	// 8 multibound, 9 outside
#endif
					const bool outside = mbNode && !mbNode->spMultiBound->spShape->WithinFrustum(*Planes);
					if (outside) continue;
				}
				else if (!child->WithinFrustum(Planes)) {
					continue;
				}
			}

#if NVR_TEST_TOOLS
			if (OrthoProbe::Recording && isLand && !isLOD && child->IsFadeNode() && static_cast<BSFadeNode*>(child)->FadeAlpha < 0.75f) OP_LAND(10);	// 10 faded
#endif
			if (child->IsFadeNode() && static_cast<BSFadeNode*>(child)->FadeAlpha < TheShaderManager->Ortho->Settings.CasterFadeMin) { FrameJournal::FadeDrops++; continue; } // stop rendering fadenodes below a certain opacity (UNOFFICIAL 2026-10-28: CasterFadeMin, 0.75 = as before)
			if (skipLoadedLod && IsLodInLoadedCells(child)) continue; // object LOD inside the loaded cells
			sortOrQueue(child, lodOfLand);
		}
	}
}

// Go through accumulations and render found objects
void ShadowManager::RenderAccums() {
	// Opaque first, then LOD land, alpha tested, skinned and trees (RenderAccum is RenderPass's own, not virtual).
	RenderPass* const drawOrder[] = { geometryPass, terrainLODPass, alphaPass, skinnedGeoPass, speedTreePass };
	for (RenderPass* pass : drawOrder)
		pass->RenderAccum();
}


void ShadowManager::BeginShadowMap(ShadowMapSettings* Map, D3DXMATRIX* LightViewProj) {
	NiDX9RenderState* state = TheRenderManager->renderState;

	// The light's view-projection, and the cull frustum made from it.
	Map->ShadowCameraToLight = *LightViewProj;
	TheCameraManager->SetFrustum(&Map->ShadowMapFrustum, LightViewProj);

	// Every map starts from this state, set in this order.
	struct MapState { D3DRENDERSTATETYPE type; UInt32 value; };
	static const MapState mapStates[] = {
		{ D3DRS_ZENABLE, D3DZB_TRUE },
		{ D3DRS_ZWRITEENABLE, D3DZB_TRUE },
		{ D3DRS_CULLMODE, D3DCULL_NONE },
		{ D3DRS_ALPHABLENDENABLE, FALSE },
		{ D3DRS_ALPHATESTENABLE, FALSE },
		{ D3DRS_ALPHAREF, 0 },
		{ D3DRS_ALPHAFUNC, D3DCMP_ALWAYS },
		{ D3DRS_DEPTHBIAS, 0 },
		{ D3DRS_SLOPESCALEDEPTHBIAS, 0 },
	};
	for (const MapState& entry : mapStates)
		state->SetRenderState(entry.type, entry.value, RenderStateArgs);
}

void ShadowManager::WalkShadowMap(ShadowMapSettings* Map) {
	NiFrustumPlanes* planes = &Map->ShadowMapFrustumPlanes;
	// Distant land and object LOD first (when this map takes LOD) ...
	if (Map->Forms.Lod) {
		AccumChildren(BGSTerrainManager::GetRootLandLODNode(), &Map->Forms, true, true, planes);
		AccumChildren(BGSTerrainManager::GetRootObjectLODNode(), &Map->Forms, false, true, planes);
	}

	// ... then the loaded cells: the whole grid outside, the player's own cell inside.
	if (!Player->GetWorldSpace()) {
		AccumExteriorCell(Player->parentCell, Map);
	}
	else {
		GridCellArray* grid = Tes->gridCellArray;
		const UInt32 cellCount = grid->size * grid->size;
		for (UInt32 c = 0; c < cellCount; ++c)
			AccumExteriorCell(grid->GetCell(c), Map);
	}
}

void ShadowManager::DrawShadowMap(ShadowMapSettings* Map) {
	IDirect3DDevice9* dev = TheRenderManager->device;

	// The map's rectangle, cleared to the far value (white) and depth 1.
	D3DVIEWPORT9* rect = &Map->ShadowMapViewPort;
	dev->SetViewport(rect);
	const D3DXCOLOR farWhite(1.0f, 1.0f, 1.0f, 1.0f);
	dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, farWhite, 1.0f, 0);
	this->RenderAccums();
}

// One map in full: state, walk, draws.
void ShadowManager::RenderShadowMap(ShadowMapSettings* Map, D3DXMATRIX* LightViewProj) {
	BeginShadowMap(Map, LightViewProj);
	WalkShadowMap(Map);
	DrawShadowMap(Map);
}


void ShadowManager::AccumExteriorCell(TESObjectCELL* Cell, ShadowMapSettings* Map) {
	if (Cell == nullptr || Cell->IsInterior()) return;

	ShadowFormsStruct* forms = &Map->Forms;
	NiFrustumPlanes* planes = &Map->ShadowMapFrustumPlanes;

	// The cell's land (unless this map leaves terrain out).
	if (forms->Terrain) {
		NiNode* landRoot = Cell->GetChildNode(TESObjectCELL::kCellNode_Land);
		AccumulatingLand = true;
#if NVR_TEST_TOOLS
		OrthoProbe::CurrentLand = true; OrthoProbe::CurrentRef = nullptr;
		if (OrthoProbe::Recording) { OrthoProbe::LandCount[11]++; if (!landRoot) OrthoProbe::LandCount[12]++; }	// 11 cells, 12 without a land node
#endif
		AccumChildren(landRoot, forms, true, false, planes);
		AccumulatingLand = false;
#if NVR_TEST_TOOLS
		OrthoProbe::CurrentLand = false;
#endif
	}

	// Then every reference in it that casts, is in the map's frustum and does not refract.
	for (TList<TESObjectREFR>::Entry* it = &Cell->objectList.First; it != nullptr; it = it->next) {
		TESObjectREFR* ref = it->item;
		NiNode* refRoot = GetRefNode(ref, forms);
		if (refRoot == nullptr) continue;

		if (!refRoot->WithinFrustum(planes) || IsRefracting(ref)) continue;
#if NVR_TEST_TOOLS
		OrthoProbe::CurrentRef = ref;
#endif
		AccumChildren(refRoot, forms, false, false, planes);
#if NVR_TEST_TOOLS
		OrthoProbe::CurrentRef = nullptr;
#endif
	}
}


// Sets a shade-property flag on every geometry under Object: the player's models carry kFirstPerson / kThirdPerson, which the
// reflection cube's caster walk reads.
static void MarkShadeFlag(NiAVObject* Object, UInt32 Flag) {
	if (Object == nullptr) return;
	if (!Object->IsGeometry()) {
		if (Object->IsNiNode()) {
			NiNode* node = static_cast<NiNode*>(Object);
			for (UInt32 c = 0; c < node->m_children.end; ++c)
				MarkShadeFlag(node->m_children.data[c], Flag);
		}
		return;
	}
	auto* shade = static_cast<NiShadeProperty*>(static_cast<NiGeometry*>(Object)->GetProperty(NiProperty::kType_Shade));
	if (shade) shade->m_usFlags.Set(Flag);
}

// Calls since the player's models were last flagged. The flags are refreshed on the 51st call and every 51 calls after it
// (so newly equipped models get theirs within about a second).
static SInt32 playerFlagCalls = -1;
static void FlagPlayerGeometry() {
	if (++playerFlagCalls <= 50) return;
	if (Player->firstPersonNiNode) MarkShadeFlag(Player->firstPersonNiNode, NiShadeProperty::kFirstPerson);
	if (NiNode* body = Player->GetNode()) MarkShadeFlag(body, NiShadeProperty::kThirdPerson);
	playerFlagCalls = 0;
}

// Billboard axes that face the sun (SpeedTree leaf cards in the sun maps): right = world up x sun (the x axis when the sun is
// straight above or below), billboard up = sun x right; both unit length, w = 0.
void ShadowManager::RecalculateBillboardVectors(D3DXVECTOR3* SunDir) {
	static const D3DXVECTOR3 zAxis(0.0f, 0.0f, 1.0f);
	D3DXVECTOR3 right, up;
	D3DXVec3Cross(&right, &zAxis, SunDir);
	if (D3DXVec3LengthSq(&right) < 0.0001f)
		right = D3DXVECTOR3(1.0f, 0.0f, 0.0f);
	D3DXVec3Normalize(&right, &right);
	D3DXVec3Cross(&up, SunDir, &right);
	D3DXVec3Normalize(&up, &up);
	BillboardRight = NiVector4(right.x, right.y, right.z, 0.0f);
	BillboardUp = NiVector4(up.x, up.y, up.z, 0.0f);
}


// The frame's maps: the ortho map when an effect asked for it, AmbientLight's light grid sun map when it is due, and the reflections'
// world cube. The hook on the game's shadow render calls this every frame.
void ShadowManager::RenderShadowMaps() {
	PipboyFit::Active = nullptr;
	OrthoMap* fx = TheShaderManager->Ortho;
	D3DXVECTOR3 sunDir = fx->UpdateSunDir();	// TESR_SmoothedSunDir, every frame (the lit effects read it)
	fx->KeepNoShadow();	// TESR_PointShadowBuffer: "no shadow" for its readers
	if (!TheSettingManager->SettingsMain.Main.RenderEffects) return; // cancel out if rendering effects is disabled

	ShadowSceneLight* castLamps[ShadowCubeMapsMax] = { NULL };
	NiPointLight* nearLamps[TrackedLightsMax] = { NULL };
	NiSpotLight* nearSpots[SpotLightsMax] = { NULL };
	TheShaderManager->GetNearbyLights(castLamps, nearLamps, nearSpots);

	const bool exteriorCell = TheShaderManager->GameState.isExterior;
	const bool orthoOn = exteriorCell && (TheShaderManager->orthoRequired || TheShaderManager->orthoSkyRequired);
	AmbientLightEffect* ambientLight = TheShaderManager->Effects.AmbientLight;
	const bool gridSunOn = exteriorCell && ambientLight && ambientLight->WantsGridSunMap(sunDir);
	const bool reflWorldCubeOn = TheShaderManager->Effects.Reflections && TheShaderManager->Effects.Reflections->WorldCubeWanted() && ReflCubeVertex && ReflCubePixel;
	if (!orthoOn && !gridSunOn || !ShadowShadersLoaded) {
		if (reflWorldCubeOn && ShadowShadersLoaded && Player->parentCell) RenderReflectionCubeAlone(castLamps, nearLamps);
		return;
	}
	if (!Player->parentCell) return;

	auto frameTimer = TimeLogger();
	static CpuTimer shadowMapsCpuTimer("Ortho and grid maps (CPU)");
	CpuProfileScope shadowMapsCpu(shadowMapsCpuTimer);

	IDirect3DDevice9* dev = TheRenderManager->device;
	NiDX9RenderState* rs = TheRenderManager->renderState;
	static GpuTimer orthoMapTimer("Ortho map");
	IDirect3DSurface9* savedDepth = NULL;
	IDirect3DSurface9* savedTarget = NULL;
	D3DVIEWPORT9 savedViewport;

	D3DXVECTOR4* dataConst = &fx->Constants.Data;
	const float worldQuality = dataConst->x, worldDarkness = dataConst->y;
	D3DXVECTOR4* orthoConst = &fx->Constants.OrthoData;
	dev->GetDepthStencilSurface(&savedDepth);
	dev->GetRenderTarget(0, &savedTarget);
	dev->GetViewport(&savedViewport);

	DWORD savedZFunc;
	dev->GetRenderState(D3DRS_ZFUNC, &savedZFunc); // backup in case of inverted depth

	DWORD savedStencilEnable, savedStencilRef, savedStencilFunc;
	DWORD savedAlphaRef, savedNormalize, savedPointSize;

	dev->GetRenderState(D3DRS_STENCILENABLE, &savedStencilEnable);
	dev->GetRenderState(D3DRS_STENCILREF, &savedStencilRef);
	dev->GetRenderState(D3DRS_STENCILFUNC, &savedStencilFunc);
	dev->GetRenderState(D3DRS_ALPHAREF, &savedAlphaRef);
	dev->GetRenderState(D3DRS_NORMALIZENORMALS, &savedNormalize);
	dev->GetRenderState(D3DRS_POINTSIZE, &savedPointSize);

	if (1.0 - NiDX9Renderer::GetSingleton()->m_fZClear) // inverted depth
		rs->SetRenderState(D3DRS_ZFUNC, D3DCMP_GREATEREQUAL, RenderStateArgs);
	else
		rs->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL, RenderStateArgs);

	rs->SetRenderState(D3DRS_STENCILENABLE, 1, RenderStateArgs);
	rs->SetRenderState(D3DRS_STENCILREF, 0, RenderStateArgs);
	rs->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_ALWAYS, RenderStateArgs);
	rs->SetRenderState(D3DRS_ALPHAREF, 0, RenderStateArgs);
	rs->SetRenderState(D3DRS_NORMALIZENORMALS, 1, RenderStateArgs);
	rs->SetRenderState(D3DRS_POINTSIZE, 810365505, RenderStateArgs);

	TheRenderManager->UpdateSceneCameraData();
	TheRenderManager->SetupSceneCamera();

	FlagPlayerGeometry();

	dev->BeginScene();

	// The map's slice of the view for the current camera.
	fx->UpdateDepths();

	// Opaque passes (TESR_ShadowData.y always 0) use the no-discard copy, so the GPU keeps early-Z.
	geometryPass->VertexShader = ShadowMapVertex;
	geometryPass->PixelShader = ShadowMapOpaquePixel;
	alphaPass->VertexShader = ShadowMapVertex;
	alphaPass->PixelShader = ShadowMapPixel;
	skinnedGeoPass->VertexShader = ShadowMapVertex;
	// UNOFFICIAL 2026-11-02 SkinnedAlphaTest (RenderPass.h): skinned casters take the clip shader (opaque ones never discard).
	SkinnedGeoShadowRenderPass::AlphaTest = true;
	skinnedGeoPass->PixelShader = ShadowMapPixel;
	speedTreePass->VertexShader = ShadowMapVertex;
	speedTreePass->PixelShader = ShadowMapPixel;
	terrainLODPass->VertexShader = ShadowMapVertex;
	terrainLODPass->PixelShader = ShadowMapOpaquePixel;


	if (orthoOn) {
		GpuProfileScope gpu(orthoMapTimer, dev);
		auto shadowMapTimer = TimeLogger();

		ShadowMapSettings* sm = &fx->Map;

		// UNOFFICIAL 2026-10-17 Skylighting v2 (evidence skylight2-LOG.md): when ONLY the sky visibility needs the map (no rain or
		// snow effect asked for it this frame), it is redrawn only when the camera moved MoveRefresh units since the last draw,
		// every MapRefresh frames (cells that streamed in), on a settings change or after a pause in its use; in between it
		// moves with the camera as below. The statics, terrain and trees it holds do not change from frame to frame.
		bool draw = !fx->Settings.LimitFrequency || !((FrameCounter + 2) % 4);
		static D3DXVECTOR3 skyLastDrawPos(0.0f, 0.0f, 0.0f);
		static int skyFramesSinceDraw = 1 << 20;
		static int skySettingsSeen = -1;
		static bool skyLastDrawSkyOnly = false;	// the map in the texture was drawn camera-centred (below)
		const bool skyOnly = TheShaderManager->orthoSkyRequired && !TheShaderManager->orthoRequired;
		const D3DXVECTOR3 cameraNow = WorldSceneGraph->camera->m_worldTransform.pos.toD3DXVEC3();
		if (skyOnly) {
			const D3DXVECTOR3 moved = cameraNow - skyLastDrawPos;
			const float moveRefresh = fx->Settings.SkyMoveRefresh;
			draw = skyFramesSinceDraw >= fx->Settings.SkyMapRefresh || TheShaderManager->orthoSkyFresh || !skyLastDrawSkyOnly ||
				D3DXVec3LengthSq(&moved) > moveRefresh * moveRefresh || skySettingsSeen != fx->Settings.SkySettingsGeneration;
		}
		if (draw && fx->Surface && fx->DepthSurface) {
			dev->SetRenderTarget(0, fx->Surface);
			dev->SetDepthStencilSurface(fx->DepthSurface);

			dataConst->z = 1; // identify ortho map in shader constant
			D3DXVECTOR3 orthoDir = D3DXVECTOR3(0.05f, 0.05f, 1.0f);
			// UNOFFICIAL Skylighting v2 (sky only): the map is centred on the CAMERA (a view slice from -2/3 to +2/3 of the ortho
			// distance: its bounding sphere is centred on the camera, ~3000 units round it at the default 3000), not on the view
			// ahead, so turning the camera never needs a redraw; only moving does (and then the cached map is translated).
			const float orthoNearWas = sm->ShadowMapNear, orthoRadiusWas = sm->ShadowMapRadius;
			if (skyOnly && fx->Settings.SkyOwnProjection) {
				// UNOFFICIAL 2026-10-17 Skylighting v2 (OwnProjection, launch 2 diagnosis): an explicit top-down projection in camera-
				// relative world space (the space of the casters' world matrices, RenderManager::CreateD3DMatrix): straight down from
				// Distance above the camera, +y up in the map, +-Distance round the camera, depth 0..2 Distance, the world origin
				// snapped to a texel (as GetCascadeViewProj does) so a redraw does not shift the texels.
				NiCamera* sceneCamera = WorldSceneGraph->camera;
				const float R = fx->Settings.Distance, H = fx->Settings.Distance;
				D3DXVECTOR3 eye(0.0f, 0.0f, H), at(0.0f, 0.0f, 0.0f), up(0.0f, 1.0f, 0.0f);
				D3DXMATRIX view, proj;
				D3DXMatrixLookAtRH(&view, &eye, &at, &up);
				D3DXMatrixOrthoOffCenterRH(&proj, -R, R, -R, R, 0.0f, 2.0f * H);
				D3DXMATRIX viewProj = view * proj;
				const float mapSize = sm->ShadowMapResolution;
				D3DXVECTOR4 origin(-sceneCamera->m_worldTransform.pos.x, -sceneCamera->m_worldTransform.pos.y, -sceneCamera->m_worldTransform.pos.z, 1.0f);
				D3DXVec4Transform(&origin, &origin, &viewProj);
				const float ox = origin.x * mapSize * 0.5f, oy = origin.y * mapSize * 0.5f;
				proj._41 += (floorf(ox + 0.5f) - ox) * 2.0f / mapSize;
				proj._42 += (floorf(oy + 0.5f) - oy) * 2.0f / mapSize;
				viewProj = view * proj;
				NiFrustum frustum(-R, R, R, -R, 0.0f, 2.0f * H, true);
				TheCameraManager->SetFrustumPlanes(&sm->ShadowMapFrustumPlanes, &viewProj, eye, frustum);
				sm->ShadowMapFrustumPlanes.SetActivePlaneState(62);
				sm->ShadowMapCascadeCenterRadius = D3DXVECTOR4(0.0f, 0.0f, 0.0f, R);
				sm->Forms.MinRadius = sm->Forms.OrigMinRadius * R * sm->ShadowMapInverseResolution;
				sm->CameraTranslation = sceneCamera->m_worldTransform.pos.toD3DXVEC3();
				fx->Constants.ShadowViewProj = viewProj;
			}
			else {
				if (skyOnly) { sm->ShadowMapRadius = orthoRadiusWas * (2.0f / 3.0f); sm->ShadowMapNear = -sm->ShadowMapRadius; }
				fx->Constants.ShadowViewProj = fx->GetViewProj(sm, &orthoDir);
			}
			sm->ShadowMapNear = orthoNearWas;
			sm->ShadowMapRadius = orthoRadiusWas;

#if NVR_TEST_TOOLS
			// UNOFFICIAL 2026-10-17 OrthoProbe (test tools): a new ProbeDump value = this draw also writes each texel's caster (OrthoProbe.h).
			const int probeValue = fx->Settings.ProbeDump;
			const bool probe = probeValue != 0 && probeValue != OrthoProbe::LastValue && OrthoProbe::Prepare(dev, (UINT)fx->Settings.Resolution);
			DWORD probeWrite1 = 0;
			if (probe) {
				OrthoProbe::Owners.clear(); OrthoProbe::Drawn.clear(); OrthoProbe::Recording = true;
				for (int& n : OrthoProbe::LandCount) n = 0;
				dev->GetRenderState(D3DRS_COLORWRITEENABLE1, &probeWrite1);
				dev->SetRenderState(D3DRS_COLORWRITEENABLE1, 0xF);
				dev->SetRenderTarget(1, OrthoProbe::IdSurface);
			}
#endif
			// UNOFFICIAL Skylighting v2 CleanMap: alpha-tested casters with their test (leaves, fences), no blended-only geometry.
			// fixes-b #4: only the sky's own map (skyOnly): a map the rain or snow effect also reads stays as it was before v2 (solid casters), or the rain would fall through leaves and fences
			const bool clean = skyOnly && fx->Settings.SkyCleanMap;
			const bool alphaWas = sm->Forms.AlphaEnabled;
			if (clean) { sm->Forms.AlphaEnabled = true; OrthoSkipBlendOnly = true; }
			RenderShadowMap(sm, &fx->Constants.ShadowViewProj);
			sm->Forms.AlphaEnabled = alphaWas;
			OrthoSkipBlendOnly = false;
			skyLastDrawPos = cameraNow;
			skyFramesSinceDraw = 0;
			skyLastDrawSkyOnly = skyOnly;
			skySettingsSeen = fx->Settings.SkySettingsGeneration;
#if NVR_TEST_TOOLS
			if (probe) {
				OrthoProbe::Recording = false;
				dev->SetRenderTarget(1, nullptr);
				dev->SetRenderState(D3DRS_COLORWRITEENABLE1, probeWrite1);
				OrthoProbe::Dump(dev, fx->Surface, sm->ShadowCameraToLight, probeValue);
				OrthoProbe::LastValue = probeValue;
				OrthoProbe::Owners.clear(); OrthoProbe::Drawn.clear();
			}
#endif
			// 2026-11-12 Puddles map mode (effects/Puddles/PuddleMap.h): the puddle map from this frame's ortho map (solid casters only:
			// the map the rain reads)
			if (!skyOnly && PuddleMap::MapMode) {
				PuddlesShaders* puddles = TheShaderManager->Shaders.Puddles;
				if (puddles) PuddleMap::Build(dev, sm->ShadowCameraToLight, fx->Texture, fx->Settings.Resolution,
					1.0f / puddles->Settings.Size, (float)puddles->Settings.Quality);
			}
		}
		else {
			D3DXVECTOR3 newCameraTranslation = WorldSceneGraph->camera->m_worldTransform.pos.toD3DXVEC3();
			D3DXVECTOR3 difference = newCameraTranslation - sm->CameraTranslation;
			D3DXMATRIX translationMatrix;
			D3DXMatrixTranslation(&translationMatrix, difference.x, difference.y, difference.z);
			sm->ShadowCameraToLight = translationMatrix * sm->ShadowCameraToLight;
			sm->CameraTranslation = newCameraTranslation;
			++skyFramesSinceDraw;
		}
		// UNOFFICIAL 2026-10-27 Persistent wetness and snow (CoverMap.h): the map the rain and snow effects read is this frame's (drawn
		// with solid casters, or moved with the camera), so the cover map may take the top surfaces' heights from it.
		if (!skyOnly) CoverMapOrthoFrame = TheFrameRateManager->FrameNumber;

		orthoConst->x = fx->Settings.Distance * 2;
		orthoConst->y = sm->ShadowMapInverseResolution;

		shadowMapTimer.LogTime("ShadowManager::RenderShadowMap Ortho");
	}


	// UNOFFICIAL 2026-10-14: the light grid's map of the world from the sun (AmbientLight GridBounce), plain depth as the
	// ortho map, every few frames.
	if (gridSunOn) {
		static GpuTimer gridSunTimer("Light grid sun map");
		GpuProfileScope gpu(gridSunTimer, dev);
		RecalculateBillboardVectors(&sunDir);
		dev->SetRenderTarget(0, ambientLight->gridSunSurface);
		dev->SetDepthStencilSurface(ambientLight->gridSunDepth);
		dataConst->z = 1; // plain depth, as the ortho map
		fx->Constants.ShadowViewProj = ambientLight->GridSunViewProj(sunDir);
		// With the colour shader: every pass draws depth + the caster's colour (its diffuse texture) into two targets.
		const bool colour = ShadowGridColorPixel && ambientLight->gridSunColorSurface;
		RenderPass* passes[] = { geometryPass, alphaPass, skinnedGeoPass, speedTreePass, terrainLODPass };
		ShaderRecordPixel* saved[5] = {};
		if (colour) {
			for (int i = 0; i < 5; i++) { saved[i] = passes[i]->PixelShader; passes[i]->PixelShader = ShadowGridColorPixel; }
			dev->SetRenderTarget(1, ambientLight->gridSunColorSurface);
			RenderPass::BindDiffuse = true;
		}
		RenderShadowMap(&ambientLight->gridSunMap, &fx->Constants.ShadowViewProj);
		if (colour) {
			for (int i = 0; i < 5; i++) passes[i]->PixelShader = saved[i];
			dev->SetRenderTarget(1, nullptr);
			RenderPass::BindDiffuse = false;
			dataConst->w = 0.0f;
		}
		ambientLight->gridSunHasColor = colour;
	}

	if (reflWorldCubeOn) RenderReflectionCubeFace(castLamps, nearLamps);

	// reset renderer to previous state
	dataConst->x = worldQuality;
	dataConst->y = worldDarkness;
	dev->SetDepthStencilSurface(savedDepth);
	dev->SetRenderTarget(0, savedTarget);
	dev->SetViewport(&savedViewport);
	rs->SetRenderState(D3DRS_ZFUNC, savedZFunc, RenderStateArgs);
	dev->SetRenderState(D3DRS_ZFUNC, savedZFunc);
	dev->SetRenderState(D3DRS_STENCILENABLE, savedStencilEnable);
	dev->SetRenderState(D3DRS_STENCILREF, savedStencilRef);
	dev->SetRenderState(D3DRS_STENCILFUNC, savedStencilFunc);
	dev->SetRenderState(D3DRS_ALPHAREF, savedAlphaRef);
	dev->SetRenderState(D3DRS_NORMALIZENORMALS, savedNormalize);
	dev->SetRenderState(D3DRS_POINTSIZE, savedPointSize);

	//release smart pointers to prevent memory leak
	if (savedDepth) savedDepth->Release();
	if (savedTarget) savedTarget->Release();

	dev->EndScene();

	FrameCounter = (FrameCounter + 1) % 8;
	shadowMapsRenderTime = frameTimer.LogTime("ShadowManager::RenderShadowMaps");
}


// (2026-11-24 review) The world cubemap on a frame without any shadow map: what RenderShadowMaps' setup gives the cube face pass (the
// camera's place for the camera-relative transforms, a scene, the targets and viewport put back after), and nothing else.
void ShadowManager::RenderReflectionCubeAlone(ShadowSceneLight** castLamps, NiPointLight** nearLamps) {
	IDirect3DDevice9* dev = TheRenderManager->device;
	if (!dev) return;
	IDirect3DSurface9* savedDepth = nullptr;
	IDirect3DSurface9* savedTarget = nullptr;
	D3DVIEWPORT9 savedViewport = {};
	dev->GetDepthStencilSurface(&savedDepth);
	dev->GetRenderTarget(0, &savedTarget);
	dev->GetViewport(&savedViewport);
	TheRenderManager->UpdateSceneCameraData();
	TheRenderManager->SetupSceneCamera();
	dev->BeginScene();
	RenderReflectionCubeFace(castLamps, nearLamps);
	dev->EndScene();
	dev->SetDepthStencilSurface(savedDepth);
	dev->SetRenderTarget(0, savedTarget);
	dev->SetViewport(&savedViewport);
	if (savedDepth) savedDepth->Release();
	if (savedTarget) savedTarget->Release();
}

// UNOFFICIAL 2026-11-24: Tier 2 staggered 3D world cubemap pass for Reflections / PBR metal / _m env-map shaders.
void ShadowManager::RenderReflectionCubeFace(ShadowSceneLight** castLamps, NiPointLight** nearLamps) {
	ReflectionsEffect* refl = TheShaderManager->Effects.Reflections;
	if (!refl || !ReflCubeVertex || !ReflCubePixel || !Player || !Player->parentCell) return;
	int faces[2] = {};
	const int faceCount = refl->BeginWorldCubeFaces(faces);
	if (faceCount <= 0) return;

	IDirect3DDevice9* dev = TheRenderManager->device;
	NiDX9RenderState* rs = TheRenderManager->renderState;
	OrthoMap* fx = TheShaderManager->Ortho;
	if (!dev || !rs || !fx) return;
	static GpuTimer reflCubeTimer("Reflection world cubemap");	// (2026-11-24 review: here, so both callers report under one name)
	GpuProfileScope gpu(reflCubeTimer, dev);

	struct PassGuard {
		bool bindDiffuse, bindGlow, twoSided, lean, flipCull, skinnedAlpha;
		ShaderRecordVertex* vs[5];
		ShaderRecordPixel* ps[5];
		ShadowManager* sm;
		OrthoMap* fx;
		D3DXVECTOR4 savedData;
		D3DXMATRIX savedViewProj;
		PassGuard(ShadowManager* s, OrthoMap* f)
			: bindDiffuse(RenderPass::BindDiffuse), bindGlow(RenderPass::BindGlow),
			  twoSided(RenderPass::TwoSided), lean(RenderPass::Lean), flipCull(RenderPass::FlipCull),
			  skinnedAlpha(SkinnedGeoShadowRenderPass::AlphaTest),
			  sm(s), fx(f), savedData(f->Constants.Data), savedViewProj(f->Constants.ShadowViewProj) {
			vs[0] = sm->geometryPass->VertexShader;   ps[0] = sm->geometryPass->PixelShader;
			vs[1] = sm->alphaPass->VertexShader;      ps[1] = sm->alphaPass->PixelShader;
			vs[2] = sm->skinnedGeoPass->VertexShader; ps[2] = sm->skinnedGeoPass->PixelShader;
			vs[3] = sm->speedTreePass->VertexShader;  ps[3] = sm->speedTreePass->PixelShader;
			vs[4] = sm->terrainLODPass->VertexShader; ps[4] = sm->terrainLODPass->PixelShader;
		}
		~PassGuard() {
			RenderPass::BindDiffuse = bindDiffuse;
			RenderPass::BindGlow = bindGlow;
			RenderPass::TwoSided = twoSided;
			RenderPass::Lean = lean;
			RenderPass::FlipCull = flipCull;
			SkinnedGeoShadowRenderPass::AlphaTest = skinnedAlpha;
			sm->geometryPass->VertexShader   = vs[0]; sm->geometryPass->PixelShader   = ps[0];
			sm->alphaPass->VertexShader      = vs[1]; sm->alphaPass->PixelShader      = ps[1];
			sm->skinnedGeoPass->VertexShader = vs[2]; sm->skinnedGeoPass->PixelShader = ps[2];
			sm->speedTreePass->VertexShader  = vs[3]; sm->speedTreePass->PixelShader  = ps[3];
			sm->terrainLODPass->VertexShader = vs[4]; sm->terrainLODPass->PixelShader = ps[4];
			fx->Constants.Data = savedData;
			fx->Constants.ShadowViewProj = savedViewProj;
		}
	} passGuard(this, fx);

	struct StateGuard {
		IDirect3DDevice9* dev;
		NiDX9RenderState* rs;
		DWORD colorWrite = 0xF, alphaBlend = FALSE, alphaTest = FALSE, zEnable = D3DZB_TRUE, zWrite = TRUE;
		DWORD zFunc = D3DCMP_LESSEQUAL, cullMode = D3DCULL_CCW, stencilEnable = FALSE, scissorEnable = FALSE;
		StateGuard(IDirect3DDevice9* d, NiDX9RenderState* r) : dev(d), rs(r) {
			dev->GetRenderState(D3DRS_COLORWRITEENABLE, &colorWrite);
			dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &alphaBlend);
			dev->GetRenderState(D3DRS_ALPHATESTENABLE, &alphaTest);
			dev->GetRenderState(D3DRS_ZENABLE, &zEnable);
			dev->GetRenderState(D3DRS_ZWRITEENABLE, &zWrite);
			dev->GetRenderState(D3DRS_ZFUNC, &zFunc);
			dev->GetRenderState(D3DRS_CULLMODE, &cullMode);
			dev->GetRenderState(D3DRS_STENCILENABLE, &stencilEnable);
			dev->GetRenderState(D3DRS_SCISSORTESTENABLE, &scissorEnable);
		}
		~StateGuard() {
			rs->SetTexture(0, nullptr);
			rs->SetTexture(1, nullptr);
			dev->SetRenderState(D3DRS_COLORWRITEENABLE, colorWrite);
			rs->SetRenderState(D3DRS_ALPHABLENDENABLE, alphaBlend, RenderStateArgs);
			rs->SetRenderState(D3DRS_ALPHATESTENABLE, alphaTest, RenderStateArgs);
			rs->SetRenderState(D3DRS_ZENABLE, zEnable, RenderStateArgs);
			rs->SetRenderState(D3DRS_ZWRITEENABLE, zWrite, RenderStateArgs);
			rs->SetRenderState(D3DRS_ZFUNC, zFunc, RenderStateArgs);
			rs->SetRenderState(D3DRS_CULLMODE, cullMode, RenderStateArgs);
			rs->SetRenderState(D3DRS_STENCILENABLE, stencilEnable, RenderStateArgs);
			rs->SetRenderState(D3DRS_SCISSORTESTENABLE, scissorEnable, RenderStateArgs);
		}
	} stateGuard(dev, rs);

	// Skip the player directly during accumCellRefs below rather than mutating m_flags (UInt32).

	RenderPass::BindDiffuse = true;
	RenderPass::BindGlow = true;
	RenderPass::TwoSided = true;
	RenderPass::Lean = true;
	RenderPass::FlipCull = false;
	SkinnedGeoShadowRenderPass::AlphaTest = true;

	geometryPass->VertexShader   = ReflCubeVertex; geometryPass->PixelShader   = ReflCubePixel;
	alphaPass->VertexShader      = ReflCubeVertex; alphaPass->PixelShader      = ReflCubePixel;
	skinnedGeoPass->VertexShader = ReflCubeVertex; skinnedGeoPass->PixelShader = ReflCubePixel;
	speedTreePass->VertexShader  = ReflCubeVertex; speedTreePass->PixelShader  = ReflCubePixel;
	terrainLODPass->VertexShader = ReflCubeVertex; terrainLODPass->PixelShader = ReflCubePixel;

	dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0F);
	rs->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE, RenderStateArgs);
	rs->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE, RenderStateArgs);
	rs->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE, RenderStateArgs);
	rs->SetRenderState(D3DRS_ZWRITEENABLE, TRUE, RenderStateArgs);
	rs->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL, RenderStateArgs);
	rs->SetRenderState(D3DRS_STENCILENABLE, FALSE, RenderStateArgs);
	rs->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE, RenderStateArgs);

	const bool exterior = TheShaderManager->GameState.isExterior;
	const ShaderConstants& sc = TheShaderManager->ShaderConst;
	const PBRShaders* pbr = TheShaderManager->Shaders.PBR;
	const float G = (pbr && pbr->Constants.Linear.x > 1.0f) ? pbr->Constants.Linear.x : 2.2f;
	const float linLight = pbr ? pbr->Constants.LinearScales.x : 1.0f;
	const float linAmb = pbr ? pbr->Constants.LinearScales.y : 1.0f;
	const float linSky = exterior ? (pbr ? pbr->Constants.LinearScales.z : 1.0f) : 0.0f;
	auto decodeLin = [G](float v) { return powf((std::max)(v, 0.0f), G); };

	D3DXVECTOR3 sunDir(sc.SunDir.x, sc.SunDir.y, sc.SunDir.z);
	if (D3DXVec3LengthSq(&sunDir) > 1.0e-4f) D3DXVec3Normalize(&sunDir, &sunDir);
	else sunDir = D3DXVECTOR3(0.0f, 0.0f, 1.0f);
	RecalculateBillboardVectors(&sunDir);

	const float fogStart = (std::max)(sc.fogData.x, 0.0f);
	const float fogEnd = sc.fogData.y > fogStart + 100.0f ? sc.fogData.y : fogStart + 32768.0f;
	const float invFogRange = 1.0f / (fogEnd - fogStart);

	struct LampCand { float key; NiPointLight* light; float lod; };
	LampCand bestLamps[4] = {};
	int lampCount = 0;
	const D3DXVECTOR4& camPos = TheRenderManager->CameraPosition;
	const float cullDist = refl->Settings.CubeDistance;
	auto tryLamp = [&](NiPointLight* light, float lod) {
		if (!light || light->Spec.r <= 1.0f) return;
		if ((light->Diff.r + light->Diff.g + light->Diff.b) * light->Dimmer <= 5.0f / 255.0f) return;
		if (FlashlightLamp::Is(light)) return;
		for (int i = 0; i < lampCount; i++) if (bestLamps[i].light == light) return;
		const NiPoint3& p = light->m_worldTransform.pos;
		const float dx = p.x - camPos.x, dy = p.y - camPos.y, dz = p.z - camPos.z;
		const float key = sqrtf(dx * dx + dy * dy + dz * dz) - light->Spec.r;
		if (key > cullDist) return;
		int at = lampCount < 4 ? lampCount++ : 4;
		if (at == 4) { if (key >= bestLamps[3].key) return; at = 3; }
		while (at > 0 && bestLamps[at - 1].key > key) { bestLamps[at] = bestLamps[at - 1]; at--; }
		bestLamps[at] = { key, light, lod };
	};
	if (castLamps) {
		for (int i = 0; i < ShadowCubeMapsMax; i++)
			if (castLamps[i] && castLamps[i]->sourceLight) tryLamp(castLamps[i]->sourceLight, castLamps[i]->fLODDimmer);
	}
	if (nearLamps) {
		for (int i = 0; i < TrackedLightsMax; i++)
			if (nearLamps[i]) tryLamp(nearLamps[i], 1.0f);
	}

	const bool hdr = *(const bool*)0x011F941E;
	D3DXVECTOR4 psConsts[13] = {};
	psConsts[0] = D3DXVECTOR4(sunDir.x, sunDir.y, sunDir.z, exterior ? (TheShaderManager->GameState.dayLight > 0.05f ? 1.0f : 0.45f) : 0.0f);
	psConsts[1] = exterior
		? D3DXVECTOR4(decodeLin(sc.sunColor.x) * linLight, decodeLin(sc.sunColor.y) * linLight, decodeLin(sc.sunColor.z) * linLight, fogStart)
		: D3DXVECTOR4(0.0f, 0.0f, 0.0f, fogStart);
	psConsts[2] = D3DXVECTOR4(decodeLin(sc.sunAmbient.x) * linAmb, decodeLin(sc.sunAmbient.y) * linAmb, decodeLin(sc.sunAmbient.z) * linAmb, invFogRange);
	psConsts[3] = exterior
		? D3DXVECTOR4(decodeLin(sc.skyColor.x) * linSky, decodeLin(sc.skyColor.y) * linSky, decodeLin(sc.skyColor.z) * linSky, 1.0f)
		: D3DXVECTOR4(0.0f, 0.0f, 0.0f, 0.0f);
	const D3DXVECTOR4& horSrc = exterior ? sc.horizonColor : sc.fogColor;
	const float horScale = exterior ? linSky : 1.0f;
	psConsts[4] = D3DXVECTOR4(decodeLin(horSrc.x) * horScale, decodeLin(horSrc.y) * horScale, decodeLin(horSrc.z) * horScale, (float)lampCount);
	for (int i = 0; i < lampCount; i++) {
		NiPointLight* light = bestLamps[i].light;
		const NiPoint3& lp = light->m_worldTransform.pos;
		const float r = (std::max)(light->Spec.r, 1.0f);
		const float dimmer = hdr ? light->Dimmer : (std::min)(light->Dimmer, 1.0f);
		const float colW = dimmer * bestLamps[i].lod;
		psConsts[5 + i] = D3DXVECTOR4(lp.x - camPos.x, lp.y - camPos.y, lp.z - camPos.z, 1.0f / (r * r));
		psConsts[9 + i] = D3DXVECTOR4(decodeLin(light->Diff.r * colW) * linLight, decodeLin(light->Diff.g * colW) * linLight, decodeLin(light->Diff.b * colW) * linLight, 0.0f);
	}
	dev->SetPixelShaderConstantF(1, (const float*)psConsts, 13);

	dev->SetDepthStencilSurface(refl->Cubes.WorldDepth);
	const D3DVIEWPORT9 vp = { 0, 0, refl->cubeSize, refl->cubeSize, 0.0f, 1.0f };
	dev->SetViewport(&vp);

	static const D3DXVECTOR3 FaceDir[6] = {
		D3DXVECTOR3( 1.0f,  0.0f,  0.0f), D3DXVECTOR3(-1.0f,  0.0f,  0.0f),
		D3DXVECTOR3( 0.0f,  1.0f,  0.0f), D3DXVECTOR3( 0.0f, -1.0f,  0.0f),
		D3DXVECTOR3( 0.0f,  0.0f,  1.0f), D3DXVECTOR3( 0.0f,  0.0f, -1.0f)
	};
	static const D3DXVECTOR3 FaceUp[6] = {
		D3DXVECTOR3(0.0f, 1.0f,  0.0f), D3DXVECTOR3(0.0f, 1.0f,  0.0f),
		D3DXVECTOR3(0.0f, 0.0f, -1.0f), D3DXVECTOR3(0.0f, 0.0f,  1.0f),
		D3DXVECTOR3(0.0f, 1.0f,  0.0f), D3DXVECTOR3(0.0f, 1.0f,  0.0f)
	};

	const float farDist = exterior ? (std::max)(cullDist, 16384.0f) : cullDist;
	D3DXMATRIX faceProj, faceView;
	D3DXMatrixPerspectiveFovLH(&faceProj, D3DX_PI * 0.5f, 1.0f, 16.0f, farDist);
	const D3DXVECTOR3 zero(0.0f, 0.0f, 0.0f);

	ShadowFormsStruct reflForms = {};
	reflForms.AlphaEnabled = true;
	reflForms.Activators = true;
	reflForms.Actors = true;
	reflForms.Apparatus = true;
	reflForms.Books = true;
	reflForms.Containers = true;
	reflForms.Doors = true;
	reflForms.Furniture = true;
	reflForms.Misc = true;
	reflForms.Statics = true;
	reflForms.Terrain = true;
	reflForms.Trees = true;
	reflForms.Lod = exterior;
	reflForms.MinRadius = exterior ? 12.0f : 6.0f;
	reflForms.OrigMinRadius = reflForms.MinRadius;

	NiAVObject* const playerBody = Player->GetNode();
	NiAVObject* const playerFP = Player->firstPersonNiNode;
	PortalVisibility::RoomSet portalRooms;
	if (!exterior) portalRooms.Build(SceneNode);

	for (int fi = 0; fi < faceCount; fi++) {
		const int f = faces[fi];
		if (f < 0 || f >= 6 || !refl->Cubes.WorldFace[f]) continue;

		dev->SetRenderTarget(0, refl->Cubes.WorldFace[f]);
		dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_ARGB(0, 0, 0, 0), 1.0f, 0);

		D3DXMatrixLookAtLH(&faceView, &zero, &FaceDir[f], &FaceUp[f]);
		fx->Constants.ShadowViewProj = faceView * faceProj;

		const NiPoint3 forward(FaceDir[f].x, FaceDir[f].y, FaceDir[f].z);
		const NiPoint3 up(FaceUp[f].x, FaceUp[f].y, FaceUp[f].z);
		const NiPoint3 right(
			forward.y * up.z - forward.z * up.y,
			forward.z * up.x - forward.x * up.z,
			forward.x * up.y - forward.y * up.x);
		NiTransform placement;
		placement.pos = NiPoint3(camPos.x, camPos.y, camPos.z);
		placement.rot = NiMatrix33(forward.x, up.x, right.x,
								   forward.y, up.y, right.y,
								   forward.z, up.z, right.z);
		placement.scale = 1.0f;
		NiFrustumPlanes planes;
		planes.Set(NiFrustum(-1.0f, 1.0f, 1.0f, -1.0f, 16.0f, farDist, false), placement);
		planes.SetActivePlaneState(63);

		auto accumCellRefs = [&](TESObjectCELL* cell) {
			if (!cell) return;
			for (TList<TESObjectREFR>::Entry* it = &cell->objectList.First; it != nullptr; it = it->next) {
				TESObjectREFR* ref = it->item;
				if (!ref || ref == (TESObjectREFR*)Player) continue;
				NiNode* refRoot = GetRefNode(ref, &reflForms);
				if (!refRoot || refRoot == playerBody || refRoot == playerFP) continue;
				if (!exterior && portalRooms.active) {
					const bool hidden = portalRooms.IsNodeHidden(refRoot);
					PortalVisibility::NoteReflRef(hidden);
					if (hidden) continue;
				}
				if (!refRoot->WithinFrustum(&planes) || IsRefracting(ref)) continue;
				const NiBound* b = refRoot->GetWorldBound();
				if (b) {
					const float dx = b->Center.x - camPos.x, dy = b->Center.y - camPos.y, dz = b->Center.z - camPos.z;
					const float maxR = cullDist + b->Radius;
					if (dx * dx + dy * dy + dz * dz > maxR * maxR) continue;
				}
				AccumChildren(refRoot, &reflForms, false, false, &planes);
			}
		};

		if (exterior && Player->GetWorldSpace()) {
			AccumChildren(BGSTerrainManager::GetRootLandLODNode(), &reflForms, true, true, &planes);
			AccumChildren(BGSTerrainManager::GetRootObjectLODNode(), &reflForms, false, true, &planes);
			if (GridCellArray* grid = Tes->gridCellArray) {
				const UInt32 cellCount = grid->size * grid->size;
				for (UInt32 c = 0; c < cellCount; ++c) {
					TESObjectCELL* cell = grid->GetCell(c);
					if (!cell || cell->IsInterior()) continue;
					if (NiNode* landRoot = cell->GetChildNode(TESObjectCELL::kCellNode_Land))
						AccumChildren(landRoot, &reflForms, true, false, &planes);
					accumCellRefs(cell);
				}
			}
		} else {
			accumCellRefs(Player->parentCell);
		}

		RenderAccums();
		refl->MarkWorldCubeFaceRendered(f);
	}
}
