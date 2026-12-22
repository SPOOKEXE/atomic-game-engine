#pragma once

// What scripts ask about water, and the one thing they do to it: pour.
//
// Each answer is a table of `Body`, `Height`, `RestHeight`, `Depth`, `Normal`,
// `Velocity` and `Rapids`, or nil. The authority and its replicas answer from
// the waves the picture shows.
namespace engine::script {
	class ScriptCall;

	// `workspace:GetWaterAt(position)`: the water over or under a point, waves
	// included, or nil where there is none.
	void WorkspaceGetWaterAt(ScriptCall &call);

	// `waterBody:GetSurfaceAt(position)`: the same for one body.
	void WaterGetSurfaceAt(ScriptCall &call);

	// `waterBody:GetVolume()`: cubic metres in it; 0 for an ocean.
	void WaterGetVolume(ScriptCall &call);

	// `waterBody:AddWater(cubicMetres, position?, radius?)` -> boolean: pours in,
	// or takes out below zero. Only the authority may.
	void WaterAddWater(ScriptCall &call);

	// `part:GetWaterContact()` -> { Body, Submerged, SurfaceHeight, Impact }, or
	// nil when the part is dry.
	void PartGetWaterContact(ScriptCall &call);
}
