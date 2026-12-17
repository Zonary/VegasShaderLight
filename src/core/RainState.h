#pragma once

#include <algorithm>	// (std::max)

// The ONE rain state (UNOFFICIAL 2026-11-12 RainStateGuard).
//
// "It rains" and "the ground is wet" are facts of the weather. Two amounts, both 0-1:
//   rain    - the rain falling now: up over 0.05 game hours when the weather turns rainy (GameState.isRainy, the game's weather type),
//             down over 0.07 when it stops;
//   puddles - the standing water: up over PuddlesFill game hours, down over PuddlesDry.
// Readers: Factor() = max(rain, puddles) for the Rain setting groups of the land and the objects (Terrain.cpp, PBR.cpp), skin's
// RainWetness (Skin.cpp) and the heat haze (HeatHaze.cpp); Rain() for the Reflections effect's wetness, Specular's Rain look and the
// volumetric light.
//
// (2026-11-28, native D3D9 fork) The Weather & water menu and its effects were removed. The two amounts were kept in the WetWorld and
// Precipitations effects' constants, with the puddles' times in [Shaders.WetWorld.Main] Increase / Decrease; they live here now, and the
// times are the values this fork's user had (0.3 and 1.2), so the readers get the same numbers as before. ForceRain went with the menu.
//
// Tick() drives both animators. It needs no hook of its own: every reader calls it, and PBRShaders::UpdateConstants runs every frame
// whether or not the object shaders are on (ShaderManager::UpdateConstants). It is a few compares and may run several times a frame
// (the same answer each time). The animators are moved by where they are or are going, not by remembered edges, and:
//   - a restart in the middle of a fade goes on from the value it had (Move);
//   - an animator runs on the game clock: a save loaded from before its start sends it to its target (SnapIfRewound).
namespace RainState {

	constexpr float PuddlesFill = 0.3f, PuddlesDry = 1.2f;	// game hours

	inline float	RainNow = 0.0f, PuddlesNow = 0.0f;
	inline int		SeenLevel = -1;		// the last end the factor reached: 0 dry, 2 fully wet
	inline UInt32	LogLines = 0;		// at most MaxLogLines a session
	const UInt32	MaxLogLines = 60;

	inline bool MayLog() {
		if (LogLines >= MaxLogLines) return false;
		LogLines++;
		return true;
	}

	// 0-1 (a NaN gives 0)
	inline float Unit(float value) {
		return value > 0.0f ? (value < 1.0f ? value : 1.0f) : 0.0f;
	}

	// The game clock is before the animation's start (an earlier save loaded while it ran): it ends at its target now.
	inline void SnapIfRewound(Animator& animator, const char* name) {
		if (!animator.running || !animator.time || !animator.time->GameDaysPassed) return;
		if (animator.time->GameDaysPassed->data * 24 >= animator.startTime) return;
		const float read = animator.GetValue();	// (nothing changes while the clock is before the end)
		animator.running = false;
		animator.startValue = animator.endValue;
		if (MayLog()) Logger::Log("UNOFFICIAL RainState: the game clock is before the start of the %s fade (an earlier save loaded while it ran): "
			"it read %.2f, set to its target %.2f.", name, read, animator.endValue);
	}

	// The animator sent to a new target from where it is now.
	inline void Move(Animator& animator, float hours, float target) {
		const float from = Unit(animator.GetValue());	// by the old times
		animator.Start(hours, target);
		animator.startValue = from;
	}

	// At the target, or on its way there.
	inline bool Heading(const Animator& animator, float target) {
		return (animator.running ? animator.endValue : animator.startValue) == target;
	}

	inline void Tick() {
		if (!TheShaderManager) return;
		static Animator fall, puddles;	// (made at the first call: the game's clock exists by then; both start at 0, still)
		const bool raining = TheShaderManager->GameState.isRainy;
		const float rainBefore = RainNow, puddlesBefore = PuddlesNow;

		SnapIfRewound(fall, "rain");
		SnapIfRewound(puddles, "puddle");
		const float target = raining ? 1.0f : 0.0f;
		const bool edge = !Heading(fall, target);
		if (edge) Move(fall, raining ? 0.05f : 0.07f, target);
		if (!Heading(puddles, target)) Move(puddles, raining ? PuddlesFill : PuddlesDry, target);	// they fill in the rain and drain after it
		RainNow = Unit(fall.GetValue());
		PuddlesNow = Unit(puddles.GetValue());

		const float after = (std::max)(RainNow, PuddlesNow);
		if (edge && MayLog()) Logger::Log("UNOFFICIAL RainState: the rain %s: rain %.2f to %d over %.2f game hours, puddles %.2f to %d over %.2f; factor %.2f -> %.2f.",
			raining ? "started" : "stopped", rainBefore, raining ? 1 : 0, raining ? 0.05f : 0.07f, puddlesBefore, raining ? 1 : 0,
			raining ? PuddlesFill : PuddlesDry, (std::max)(rainBefore, puddlesBefore), after);
		const int level = after <= 0.0f ? 0 : after >= 1.0f ? 2 : 1;	// the log: each time the factor arrives at dry or fully wet
		if (level != 1 && level != SeenLevel) {
			if (SeenLevel >= 0 && MayLog()) Logger::Log("UNOFFICIAL RainState: %s (factor %.2f; rain %.2f, puddles %.2f; raining %s).",
				level == 2 ? "fully wet" : "dry again", after, RainNow, PuddlesNow, raining ? "yes" : "no");
			SeenLevel = level;
		}
	}

	// The rain falling now, 0-1.
	inline float Rain() { Tick(); return RainNow; }
	// The standing water, 0-1.
	inline float Puddles() { Tick(); return PuddlesNow; }
	// The dry-to-wet blend: the stronger of the two.
	inline float Factor() { Tick(); return (std::max)(RainNow, PuddlesNow); }
}
