// Shadow hooks: NVR's maps (ortho, light grid sun map, reflection cube) drawn via an entry detour on TESMain::DrawWorld_UpdateOffscreenBuffers (0x00871290),
// and the name of the leaves node of a SpeedTree.

#include "../../core/GpuProfiler.h"
#include "../../core/SessionLog.h"	// 2026-11-04: CRASH lines' stage

// The detoured function (0x00871290); after DetourAttach this points at its original body (the trampoline).
RenderShadowMapFn RenderShadowMap = (RenderShadowMapFn)0x00871290;

void __fastcall RenderShadowMapHook(void* apThis, UInt32) {
	// UNOFFICIAL TAA: the jitter covers the world scene only, on the understanding that shadow maps are rendered before it.
	// If that ever stops being true, the cascades get fitted to a jittered frustum and shadow edges shimmer -- say so.
	static bool jitterWarned = false;
	if (!jitterWarned) {
		TAAEffect* taa = TheShaderManager->Effects.TAA;
		if (taa && taa->IsJitterActive()) {
			Logger::Log("[WARNING] TAA : shadow maps rendered while the world camera was jittered; cascades will shimmer");
			jitterWarned = true;
		}
	}

	{
		SessionLog::StageScope stage("shadow maps");
		TheShadowManager->RenderShadowMaps();
	}

	// Then the game's own body (Native D3D9 fork, 2026-11-28): this fork draws no shadows, so the game's actor shadow maps are built as
	// in vanilla when the game INI asks for them (fnv_decomp main.cpp ShadowHost::Main_DrawWorld_UpdateOffscreenBuffers). The body
	// ends with the call VS used to make alone (0x871A50, TESMain::UpdateOffscreenInterface: the Pip-Boy / menu offscreen render).
	static GpuTimer gameShadowTimer("Game DrawWorld_UpdateOffscreenBuffers (vanilla shadows)");
	GpuProfileScope scope(gameShadowTimer, TheRenderManager->device);
	RenderShadowMap(apThis);
}

// The second child of a tree's node holds its leaves; name it so it can be told apart later.
static void NameTreeLeaves(BSTreeNode* TreeNode) {
	auto* leavesChild = TreeNode->m_children.data[1];
	leavesChild->SetName("Leaves");
}

__declspec(naked) void LeavesNodeNameHook() {
	__asm {
		mov		dword ptr [ebp - 70h], eax
		push	eax
		call	NameTreeLeaves
		pop		eax
		jmp		Jumpers::Shadows::LeavesNodeNameReturn
	}
}
