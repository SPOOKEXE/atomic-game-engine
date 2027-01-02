#pragma once

// What makes things fall, which is a scene's business rather than physics'.
//
// **`Engine::physics` deliberately has no gravity and should not gain one.**
// Its own suites say why in as many words: a scene that wants weight applies
// it, and a top-down game should not have to switch one off. `RigidBody` has no
// gravity scale and the pipeline has no gravity step, so weight is a rule the
// world holds rather than a constant the solver assumes.
//
// **What was missing is that nothing applied it.** The physics module was
// complete, tested and connected to nothing for four versions - `D00039` - and
// wiring `RegisterPhysicsSystems` alone would not have made a single thing fall,
// because every body would have been integrated at zero acceleration for ever.
// The two halves are separate features and this is the second one.
//
// **A resource rather than a constant**, because it is authored: a world under
// water, on the moon, or seen from above wants a different vector, and one that
// wants none deletes the system rather than fighting a number.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/planets/Planets.hpp>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::scene {

	// How fast a body gains speed, and in which direction.
	//
	// @since v0.13
	struct Gravity {
		// **Metres per second squared, down.** Earth's, because this engine
		// measures parts in metres - a part sized `2` is two metres - so the
		// number that makes a two-metre crate fall the way a two-metre crate
		// falls is the real one. Roblox's 196.2 is the same acceleration in
		// studs, and copying it here would make everything fall twenty times
		// too fast.
		core::Vector3 Acceleration{0.0f, -9.81f, 0.0f};
	};

	// How a thing is pulled where it is.
	struct Weight {
		// Metres per second squared. Zero where nothing pulls.
		core::Vector3 Pull;
		// Of length one: the way its feet point away from, also where nothing pulls.
		core::Vector3 Up = core::Vector3::YAxis;

		bool operator==(const Weight &) const = default;
	};

	// All that pulls in one world: its `Gravity`, or its round bodies.
	//
	// **The one place that says what falls which way.** Read it once a system and ask it for
	// each row. What a `GravityController` changes for a single thing is `WeightOf`.
	struct WorldGravity {
		// What everything feels in a flat world. With a round body it is not used.
		core::Vector3 Flat;
		// With their middles relative to the world's origin, as a `Transform` is.
		PlanetSet Bodies;

		// Whether the pull depends on the place.
		bool Round() const {
			return Bodies.Any();
		}
		// @param local Relative to the world's origin.
		//@{
		core::Vector3 At(const core::Vector3 &local) const {
			return Round() ? Bodies.GravityAt({local.X, local.Y, local.Z}, Flat) : Flat;
		}
		core::Vector3 UpAt(const core::Vector3 &local) const {
			return Round() ? Bodies.UpAt({local.X, local.Y, local.Z}) : core::Vector3::YAxis;
		}
		//@}
	};

	// Nothing pulls in a world with neither a `Gravity` nor a round body.
	WorldGravity WorldGravityOf(const ecs::Store &store);

	// What pulls `body` at `local`: its `GravityController`, or the world.
	//
	// @param world Of this tick.
	// @param body  A part, or a character's root.
	// @param local Relative to the world's origin. A prediction asks for where it is going.
	Weight WeightOf(
		const ecs::Store &store, const WorldGravity &world, ecs::Entity body, const core::Vector3 &local
	);

	// Whether the up of `body` is its own to follow: on a round body, and under a
	// `GravityController` or just let go by one. Everything else stands along +Y.
	bool HasOwnUp(const ecs::Store &store, const WorldGravity &world, ecs::Entity body);

	// An acceleration that was authored for ground that is level along +Y, such as the
	// `Gravity` of a cloth, turned to the up of a place.
	//
	// @param near  What it hangs on. That or the nearest thing above it under a
	//              `GravityController` has its up from there.
	// @param local Relative to the world's origin.
	// @return `authored` itself, to the bit, where up is +Y.
	core::Vector3 TurnedGravity(
		const ecs::Store &store,
		const WorldGravity &world,
		ecs::Entity near,
		const core::Vector3 &local,
		const core::Vector3 &authored
	);

	// The moving bodies physics leaves out of the tick under way.
	//
	// **They take no weight for it either.** A body parked for five ticks of six
	// falls at a sixth of the rate, and one that went on gaining speed the whole
	// time lands several times faster than the height it fell from allows.
	// Physics writes this at admission and clears it as the tick ends.
	struct ParkedMotion {
		// Whether any body is parked. Nothing below is read when not.
		bool Any = false;
		// One bit for each id from `ActiveLow`, set for a body that moves this
		// tick. Empty when the ids spread too far, and `Active` is searched.
		uint64_t ActiveLow = 0;
		std::vector<uint64_t> ActiveBits;
		// The sorted ids of every body that moves, when `ActiveBits` is empty.
		std::vector<uint64_t> Active;
		// The tick whose weight the bodies carry; `TakeBackWeight` reads it.
		uint64_t WeighedTick = UINT64_MAX;

		// Whether `body` sits this tick out.
		bool Parks(ecs::Entity body) const {
			if (!Any) return false;
			if (ActiveBits.empty()) return !std::binary_search(Active.begin(), Active.end(), body.Id);
			// An id below `ActiveLow` wraps to far past the last word.
			const uint64_t offset = body.Id - ActiveLow;
			return offset / 64 >= ActiveBits.size() || ((ActiveBits[offset / 64] >> (offset % 64)) & 1u) == 0;
		}
	};

	// Adds the gravity step to a world's scheduler.
	//
	// **`PreSimulation`, and the phase is the whole of the ordering argument.**
	// `physics.simulation` runs in `Simulation`, and a system sharing that phase
	// has no ordering against it - so gravity applied there is gravity applied
	// after the integrate on some ticks, which is one tick of fall lost each
	// time and reads as a body that is slightly too light.
	//
	// Applies to dynamic bodies only. A static or kinematic one is moved by
	// whatever owns it, and accelerating it here would fight that owner. A body
	// `ParkedMotion` holds back is passed over too.
	//
	// **Does nothing in a flat world with no `Gravity` resource**, so installing the
	// system and authoring the weight are two decisions. `PrepareGravity` sets
	// the default.
	//
	// Round bodies pull each row to their middle, and a `GravityController` pulls what it
	// is under its own way (`GravityController.hpp`).
	//
	// @param scheduler The scheduler to add to.
	// @since v0.13
	void RegisterGravitySystem(ecs::Scheduler &scheduler);

	// Takes this tick's weight off every body the gravity step gave it to, because
	// physics could not finish the tick. A body that is weighed each tick and moved
	// in none would set off with all of that speed at once.
	//
	// Call it with the bodies where the step found them, before `ParkedMotion`
	// changes. Does nothing in a tick nobody weighed, or the second time.
	//
	// @param store The world.
	// @since v0.28
	void TakeBackWeight(ecs::Store &store);

	// Gives a world Earth's gravity, if it has none.
	//
	// **Idempotent and non-overwriting**, so a host may call it on every world
	// it opens without undoing a value a game file authored.
	//
	// @param store The world.
	// @since v0.13
	void PrepareGravity(ecs::Store &store);
}
