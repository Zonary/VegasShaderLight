// Native D3D9 fork (2026-11-27): the top-down ortho map, what is left of ShadowsExteriors (OrthoMap.h). The code below is the ortho
// part of the old ShadowsExteriorEffect (UpdateSettings, RegisterConstants, RegisterTextures, RecreateTextures, GetCascadeDepths,
// GetCascadeViewProj), unchanged in what it does.

#include "../effects/Puddles/PuddleMap.h"

static const char* const kOrthoSection = "Shaders.ShadowsExteriors.Ortho";
static const char* const kFormsSection = "Shaders.ShadowsExteriors.FormsOrtho";
static const char* const kWalkSection = "Shaders.ShadowsExteriors.ShadowMaps";
static const char* const kSkySection = "Shaders.AmbientOcclusion.Skylighting";

void OrthoMap::RegisterConstants() {
	TheShaderManager->RegisterConstant("TESR_SmoothedSunDir", &Constants.SmoothedSunDir);
	TheShaderManager->RegisterConstant("TESR_ShadowData", &Constants.Data);
	TheShaderManager->RegisterConstant("TESR_ShadowFormatData", &Constants.FormatData);
	TheShaderManager->RegisterConstant("TESR_OrthoData", &Constants.OrthoData);
	TheShaderManager->RegisterConstant("TESR_ShadowViewProjTransform", (D3DXVECTOR4*)&Constants.ShadowViewProj);
	TheShaderManager->RegisterConstant("TESR_ShadowCameraToLightTransformOrtho", (D3DXVECTOR4*)&Map.ShadowCameraToLight);
	// The caster shaders' plain-depth format (the old PCF mode, 32-bit): only the ortho branch of ShadowMap.pso runs now.
	Constants.FormatData = D3DXVECTOR4(3.0f, 1.0f, 0.0f, 0.0f);
	D3DXMatrixIdentity(&Constants.ShadowViewProj);
	D3DXMatrixIdentity(&Map.ShadowCameraToLight);
}

void OrthoMap::MakeTextures() {
	const ULONG res = (ULONG)Settings.Resolution;
	TheTextureManager->InitTexture("TESR_OrthoMapBuffer", &Texture, &Surface, res, res, D3DFMT_R32F);
	TheRenderManager->device->CreateDepthStencilSurface(res, res, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, true, &DepthSurface, NULL);
	Map.ShadowMapViewPort = { 0, 0, res, res, 0.0f, 1.0f };
	Map.ShadowMapResolution = (float)res;
	Map.ShadowMapInverseResolution = 1.0f / (float)res;
	texturesMade = true;
}

template <typename Object> static void ReleaseAndClear(Object*& object) {
	if (object) object->Release();
	object = nullptr;
}

void OrthoMap::ReleaseTextures() {
	if (Texture || Surface) TheTextureManager->ForgetTarget("TESR_OrthoMapBuffer", Texture, Surface);
	if (DepthSurface) TheTextureManager->ForgetTarget("", nullptr, DepthSurface);
	ReleaseAndClear(Surface);
	ReleaseAndClear(Texture);
	ReleaseAndClear(DepthSurface);
	// The effects and the game's own shaders (SLS*, PAR*, SKIN* ...) hold their own pointer to the map: cleared so none binds the freed
	// texture (UNOFFICIAL 2026-11-09, a crash on an ortho resize).
	if (TheShaderManager->Effects.Rain) TheShaderManager->Effects.Rain->ClearSampler("TESR_OrthoMapBuffer", 19);
	if (TheShaderManager->Effects.Snow) TheShaderManager->Effects.Snow->ClearSampler("TESR_OrthoMapBuffer", 19);
	if (TheShaderManager->Effects.SnowAccumulation) TheShaderManager->Effects.SnowAccumulation->ClearSampler("TESR_OrthoMapBuffer", 19);
	if (TheShaderManager->Effects.WetWorld) TheShaderManager->Effects.WetWorld->ClearSampler("TESR_OrthoMapBuffer", 19);
	TheShaderManager->ClearShaderSamplers("TESR_OrthoMapBuffer", 19);
}

void OrthoMap::RegisterTextures() {
	PuddleMap::RegisterTextures();		// 2026-11-12 Puddles map mode: TESR_PuddleMap (only in map mode; was registered by ShadowsExteriors)
	if (!texturesMade) MakeTextures();
	if (!NoShadowTexture) {
		TheTextureManager->InitTexture("TESR_PointShadowBuffer", &NoShadowTexture, &NoShadowSurface, 1, 1, D3DFMT_G16R16);
		KeepNoShadow();
	}
}

void OrthoMap::KeepNoShadow() {
	if (!NoShadowSurface) return;
	IDirect3DDevice9* device = TheRenderManager->device;
	IDirect3DSurface9* previous = nullptr;
	device->GetRenderTarget(0, &previous);
	device->SetRenderTarget(0, NoShadowSurface);
	device->Clear(0L, NULL, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 255, 0, 0), 1.0f, 0L);	// red: r 1 (sun lit), g 0, as clearShadowsBuffer
	device->SetRenderTarget(0, previous);
	if (previous) previous->Release();
}

void OrthoMap::UpdateSettings() {
	SettingsStruct& s = Settings;
	const int previousResolution = s.Resolution;
	s.Resolution = 128 * (1 << std::clamp(TheSettingManager->GetSettingI(kOrthoSection, "Resolution"), 0, 4));
	s.Distance = (std::max)(TheSettingManager->GetSettingF(kOrthoSection, "Distance"), 100.0f);
	s.LimitFrequency = TheSettingManager->GetSettingI(kOrthoSection, "LimitFrequency") != 0;
	s.ProbeDump = TheSettingManager->GetSettingI(kOrthoSection, "ProbeDump");	// UNOFFICIAL test tools (OrthoProbe.h)
	s.SkyCleanMap = TheSettingManager->GetSettingI(kSkySection, "CleanMap") != 0;
	s.SkyMapRefresh = std::clamp(TheSettingManager->GetSettingI(kSkySection, "MapRefresh"), 1, 100000);
	s.SkyMoveRefresh = std::clamp(TheSettingManager->GetSettingF(kSkySection, "MoveRefresh"), 1.0f, 100000.0f);
	s.SkyOwnProjection = TheSettingManager->GetSettingI(kSkySection, "OwnProjection") != 0;
	++s.SkySettingsGeneration;
	s.CasterFadeMin = std::clamp(TheSettingManager->GetSettingF(kWalkSection, "CasterFadeMin"), 0.0f, 1.0f);
	s.LodSkipLoaded = TheSettingManager->GetSettingI(kWalkSection, "LodSkipLoaded") != 0;

	ShadowFormsStruct& forms = Map.Forms;
	const auto on = [](const char* key) { return TheSettingManager->GetSettingI(kFormsSection, key) != 0; };
	forms.AlphaEnabled = on("AlphaEnabled");
	forms.Activators = on("Activators");
	forms.Actors = on("Actors");
	forms.Apparatus = on("Apparatus");
	forms.Books = on("Books");
	forms.Containers = on("Containers");
	forms.Doors = on("Doors");
	forms.Furniture = on("Furniture");
	forms.Misc = on("Misc");
	forms.Statics = on("Statics");
	forms.Terrain = on("Terrain");
	forms.Trees = on("Trees");
	forms.Lod = on("Lod");
	forms.MinRadius = forms.OrigMinRadius = TheSettingManager->GetSettingF(kFormsSection, "MinRadius");
	Map.CustomClearRequired = false;

	if (texturesMade && previousResolution != s.Resolution) {
		ReleaseTextures();
		MakeTextures();
	}
}

// The sun the lit effects use. It used to be the shadow maps' quantised, smoothed sun; without shadow maps there is nothing to keep
// still, so it is the real sun, the one the game's own lighting uses, with only a light per-frame ease against jitter (a jump is taken
// at once), as the old RealSun path did.
D3DXVECTOR3 OrthoMap::UpdateSunDir() {
	D3DXVECTOR3 sunNow(TheShaderManager->ShaderConst.SunDir);
	if (D3DXVec3LengthSq(&sunNow) > 1.0e-8f) D3DXVec3Normalize(&sunNow, &sunNow);
	else sunNow = D3DXVECTOR3(0.0f, 0.0f, 1.0f);
	D3DXVECTOR3 eased(Constants.SmoothedSunDir);
	const float lengthSq = D3DXVec3LengthSq(&eased);
	if (lengthSq > 0.25f && D3DXVec3Dot(&eased, &sunNow) / sqrtf(lengthSq) > 0.99939f) {	// within 2 degrees
		D3DXVec3Lerp(&eased, &eased, &sunNow, 0.5f);
		D3DXVec3Normalize(&eased, &eased);
	}
	else eased = sunNow;
	Constants.SmoothedSunDir = D3DXVECTOR4(eased, 0.0f);
	return eased;
}

void OrthoMap::UpdateDepths() {
	const NiCamera* camera = WorldSceneGraph->camera;
	const float clipSpan = camera->Frustum.Far - camera->Frustum.Near;
	Map.ShadowMapNear = 10.0f / clipSpan;
	Map.ShadowMapRadius = Settings.Distance / clipSpan;
}

// Round to the nearest integer, halves to the even one (banker's rounding); per component for a vector (the map's texel snap).
static float BankerRound(float num) {
	const float nearest = round(num);
	if (fabs(nearest - num) == 0.5f) return 2.0f * round(0.5f * num);
	return nearest;
}
static void Vector4Round(D3DXVECTOR4* out, D3DXVECTOR4* in) {
	out->x = BankerRound(in->x);
	out->y = BankerRound(in->y);
	out->z = BankerRound(in->z);
	out->w = BankerRound(in->w);
}

D3DXMATRIX OrthoMap::GetViewProj(ShadowMapSettings* ShadowMap, D3DXVECTOR3* SunDir) {
	// The slice of the view the map covers: its near and far depth, as fractions of the view's depth range.
	const NiCamera* camera = WorldSceneGraph->camera;
	const NiPoint3 cameraPos = camera->m_worldTransform.pos;
	const float sliceNear = ShadowMap->ShadowMapNear;
	const float sliceFar = ShadowMap->ShadowMapRadius;

	// The eight corners of the view frustum in world space: the unit cube in projective space, unprojected.
	const float ndcNear = TheRenderManager->IsReversedDepth() ? 1.0f : 0.0f;
	const float ndcFar = 1.0f - ndcNear;
	D3DXVECTOR3 corners[8] = {
		D3DXVECTOR3(-1.0f,  1.0f, ndcNear),	// near plane
		D3DXVECTOR3( 1.0f,  1.0f, ndcNear),
		D3DXVECTOR3( 1.0f, -1.0f, ndcNear),
		D3DXVECTOR3(-1.0f, -1.0f, ndcNear),
		D3DXVECTOR3(-1.0f,  1.0f, ndcFar),	// far plane
		D3DXVECTOR3( 1.0f,  1.0f, ndcFar),
		D3DXVECTOR3( 1.0f, -1.0f, ndcFar),
		D3DXVECTOR3(-1.0f, -1.0f, ndcFar),
	};
	for (auto i = 0; i < 8; ++i) D3DXVec3TransformCoord(&corners[i], &corners[i], &TheRenderManager->InvViewProjMatrix);

	// Cut the slice: each near corner moves along its edge to the slice's near depth, each far corner to the slice's far depth.
	for (auto i = 0; i < 4; ++i) {
		const D3DXVECTOR3 edge = corners[i + 4] - corners[i];
		corners[i + 4] = corners[i] + edge * sliceFar;
		corners[i] = corners[i] + edge * sliceNear;
	}

	// The centre of the slice.
	D3DXVECTOR3 centre(0.0f, 0.0f, 0.0f);
	for (auto i = 0; i < 8; ++i) centre = centre + corners[i];
	centre *= 1.0f / 8.0f;

	// The up direction must stay fixed, so the texels do not swim as the camera turns.
	const D3DXVECTOR3 upDir(0.0f, 0.0f, 1.0f);

	// The radius of the sphere round the slice's corners.
	float radius = 0.0f;
	for (auto i = 0; i < 8; ++i) {
		const D3DXVECTOR3 toCorner = corners[i] - centre;
		radius = (std::max)(radius, D3DXVec3Length(&toCorner));
	}
	radius = std::ceil(radius * 16.0f) / 16.0f;

	// A narrower FOV (aiming, zooming) shrinks the view's slice, so the radius grows back by the FOV's ratio to the default.
	const float defaultFov = *(float*)(0x120315C + 4);
	const float currentFov = WorldSceneGraph->cameraFOV;
	radius *= tan(defaultFov * 0.5f * (3.1416f / 180.0f)) / tan(currentFov * 0.5f * (3.1416f / 180.0f));

	// The box: the sphere's square across and its depth from the sphere's diameter.
	const D3DXVECTOR3 maxExtents(radius, radius, radius);
	const D3DXVECTOR3 minExtents = -maxExtents;
	const D3DXVECTOR3 extents = maxExtents - minExtents;

	ShadowMap->ShadowMapCascadeCenterRadius = D3DXVECTOR4(centre.x, centre.y, centre.z, radius);
	// The smallest bound a caster may have in this map.
	ShadowMap->Forms.MinRadius = ShadowMap->Forms.OrigMinRadius * radius * ShadowMap->ShadowMapInverseResolution;

	const float nearPlane = 0.0f;	// casters are pancaked to the near plane in the vertex shader
	const float farPlane = extents.z;
	const D3DXVECTOR3 lightPos = centre + D3DXVECTOR3(*SunDir) * -minExtents.z;

	D3DXMATRIX lightView, lightProj, lightViewProj;
	D3DXMatrixLookAtRH(&lightView, &lightPos, &centre, &upDir);
	D3DXMatrixOrthoOffCenterRH(&lightProj, minExtents.x, maxExtents.x, minExtents.y, maxExtents.y, nearPlane, farPlane);
	lightViewProj = lightView * lightProj;

	// Texel snapping: project the world origin into the map and move the projection by the fraction that falls between texels, so
	// that a moving camera shifts the map by whole texels only.
	const float mapTexels = ShadowMap->ShadowMapResolution;
	D3DXVECTOR4 originInMap(-cameraPos.x, -cameraPos.y, -cameraPos.z, 1.0f);	// camera-relative world space: the camera is the fixed point
	D3DXVec4Transform(&originInMap, &originInMap, &lightViewProj);
	D3DXVec4Scale(&originInMap, &originInMap, mapTexels / 2.0f);
	D3DXVECTOR4 snapped, shift;
	Vector4Round(&snapped, &originInMap);
	D3DXVec4Subtract(&shift, &snapped, &originInMap);
	D3DXVec4Scale(&shift, &shift, 2.0f / mapTexels);
	lightProj._41 = lightProj._41 + shift.x;
	lightProj._42 = lightProj._42 + shift.y;
	lightViewProj = lightView * lightProj;

	const NiFrustum frustum(minExtents.x, maxExtents.x, maxExtents.y, minExtents.y, nearPlane, farPlane, true);
	TheCameraManager->SetFrustumPlanes(&ShadowMap->ShadowMapFrustumPlanes, &lightViewProj, lightPos, frustum);
	ShadowMap->ShadowMapFrustumPlanes.SetActivePlaneState(62);

	// The camera position the map was drawn from; the cached map is offset by its movement since.
	ShadowMap->CameraTranslation = D3DXVECTOR3(cameraPos.x, cameraPos.y, cameraPos.z);
	return lightViewProj;
}
