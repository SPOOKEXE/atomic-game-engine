#pragma once

// What stands near a planet while its map, or what was dug and built there, is still on its way.
//
// Such a planet has no ground, for whatever ground it had would be another one than it gets,
// and where a thing ends would hang on how fast a file was read. So its bodies and characters
// are held where they are, with the speed they have, and go on in the tick that knows the land:
// from there everything is as if the map had been there from the start. The same holds beside ground
// whose edits lie in a `TerrainPack` when somebody is put down there.
//
// @tier L7 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/scene/planets/Planets.hpp>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::scene {
	// Metres past the highest land a planet may have within which things are held. More than
	// anything goes in one tick.
	inline constexpr double PLANET_WAIT_BESIDE = 64.0;

	// On a row that is held, beside `Suspended`, which is what holds it. Saved, never replicated.
	struct AwaitsGround {};

	// The planets of a world whose land is not known yet, in the order of `PlanetsOf`. None in
	// nearly every world and tick, and then this costs a compare.
	//@{
	PlanetSet AwaitedPlanetsOf(ecs::Store &store);
	// With their middles relative to the world's origin.
	PlanetSet LocalAwaitedPlanetsOf(ecs::Store &store);
	//@}

	// Metres from the middle of a body within which it may have ground, with `PLANET_WAIT_BESIDE`.
	double PlanetReach(const TerrainPlanet &planet);
	// Whether the ground at a place, or within some metres of it, is one of theirs.
	bool AwaitsGroundAt(const PlanetSet &awaited, const PlanetPlace &place, double beside = 0.0);

	// Decides for an authority which planets wait and which maps never come, telling once of each,
	// and holds and lets go what is near them or near packed edits close to somebody.
	void StepPlanetWait(ecs::Store &store);

	// Registers `StepPlanetWait` as "scene.planet-wait" in PreSimulation, once what a host reads
	// in the tick is there and before anything moves. `RegisterTerrainSystem` calls it.
	void RegisterPlanetWaitSystem(ecs::Scheduler &scheduler);

	// Called by the scene's own registration.
	void RegisterPlanetWaitComponent();
}
