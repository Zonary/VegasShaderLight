#pragma once

// The game's render pass record and the shaders bound for the run being drawn. Native D3D9 fork (2026-11-27): these were in
// PointShadowForward.h, removed with the shadows; every other part of the renderer reads them.
namespace GamePass {

	// BSShaderProperty::RenderPass, from the game's code: constructor 0x00BA8EC0, SetLights 0x00BA8C50,
	// ShadowLightShader::SetupGeometryConstants_Lights 0x00B78A90 (reads +0x09 and +0x0C),
	// BSShaderLightingProperty::SetLight1x2x 0x00B70820 (light k -> kShaderLightConstants[k + 1] = PSLightColor[k]).
	struct RenderPassView {
		NiGeometry*			geometry;	// 00
		UInt16				passEnum;	// 04
		UInt8				unk06;		// 06
		UInt8				unk07;		// 07
		UInt8				unk08;		// 08
		UInt8				numLights;	// 09
		UInt8				maxLights;	// 0A
		UInt8				unk0B;		// 0B
		ShadowSceneLight**	lights;		// 0C  light k = PSLightColor[k - FirstShaderLight(pass)]
	};
	static_assert(offsetof(RenderPassView, numLights) == 0x09 && offsetof(RenderPassView, lights) == 0x0C, "RenderPass layout");

	// UNOFFICIAL (2026-10-08): which light of the pass the pixel shader's PSLightColor[0] is. Every pass goes through
	// SetupGeometryConstants_Lights (light k -> PSLightColor[k], light 0 usually the cell's directional light) except the
	// two many-lamp OPT passes, which BSBatchRenderer::RenderPassImmediately_Standard 0x00B98E80 sets up itself:
	// 0xCA Setup_ADT4_Opt 0x00B7DED0 (ObjectTemplate PS SLS2032) and 0xD1 Setup_ADTS10_Opt 0x00B7DFE0 (SLS2035). Their
	// SetupGeometryOpt_Lights 0x00B7C850 / _LightsSpecular 0x00B7CB00 start at light 1 and write light k's colour to
	// kShaderLightConstants[k] (SetLight1x2x: [k + 1]), so there PSLightColor[0] is light 1 (its .w the lamp count, the
	// shader's lightsUsed; PSLightColor[1].w the gloss) and the directional light is not in the shader at all.
	inline int FirstShaderLight(const RenderPassView* pass) { return pass->passEnum == 0xCA || pass->passEnum == 0xD1 ? 1 : 0; }

	// The shaders of the run being drawn (SetShadersHook, Render.cpp), and whether each is Vegas Shaders' own record.
	inline const char* LastPixelShaderName = nullptr;
	inline const char* LastVertexShaderName = nullptr;
	inline bool LastVertexShaderNvr = false, LastPixelShaderNvr = false;
}
