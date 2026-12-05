#pragma once

// The `SurfaceWetness` instance methods. Strokes and drops queue on this
// machine's copy of the instance for the renderer to apply; `GetWetness`
// answers from the renderer's last reading, a frame or more late.
namespace engine::script {
	class ScriptCall;

	// `wetness:Splash(point, radius, amount?)`: adds film (1 by default) and
	// drops within `radius` metres of `point`.
	void WetnessSplash(ScriptCall &call);

	// `wetness:Wipe(point, radius)`: takes the film and drops off within
	// `radius` metres of `point`; soaked water stays.
	void WetnessWipe(ScriptCall &call);

	// `wetness:SetDrops(buffer)`: replaces the drops a script simulates, five
	// float32 each (u, v, radius in UV units, velocity u, v in UV units a
	// second), at most 512.
	void WetnessSetDrops(ScriptCall &call);

	// `wetness:GetWetness(point?)` -> { Film, Soak, Drops, Covered, Readings }:
	// the means over the surface, or the reading at the surface point nearest
	// `point`.
	void WetnessGetWetness(ScriptCall &call);
}
