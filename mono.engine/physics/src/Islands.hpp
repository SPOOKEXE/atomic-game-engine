#pragma once

// Bodies that fell asleep together wake together, in the step that disturbs one
// of them.
//
// Nothing finds the contacts between two sleepers, so each set of bodies keeps
// the contacts it fell asleep with. One touched in the middle of a step is then
// solved with everything it was holding up, as if it had never slept.
//
// @tier L8 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/physics/ContactResponse.hpp>
#include <engine/physics/Contacts.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::physics {
	class PhysicsWorld;
	struct PhysicsScope;
	struct RigidSolverState;

	// One contact two sleepers, or a sleeper and what holds it, went to sleep
	// with, and the impulses it was carrying.
	struct DormantContact {
		ecs::Entity A;
		ecs::Entity B;
		core::Vector3 Normal;
		uint32_t FirstPoint = 0;
		uint32_t PointCount = 0;
		uint32_t Group = 0;
		ContactResponse Response;
	};

	struct DormantPoint {
		ContactPoint Point;
		float Normal = 0.0f;
		float Tangent[2] = {};
	};

	// The sets of bodies that sleep as one. `RestingBody::Island` names a body's.
	// Zero is no set: a body put to sleep by hand, which wakes alone.
	struct SleepGroups {
		// What each set was merged into, itself for one that stands. Indexed by
		// id.
		std::vector<uint32_t> Merged{0};
		// The step length each set was last solved with, seconds.
		std::vector<float> Delta{0.0f};
		// Sets to wake when the next step begins.
		std::vector<uint32_t> Waking;
		std::vector<DormantContact> Contacts;
		std::vector<DormantPoint> Points;
		// Sets asleep now.
		size_t Live = 0;

		// Opens a set.
		uint32_t Open(float delta);
		// The set that stands for `group`.
		uint32_t Find(uint32_t group) const;
		// Makes one set of two and returns it.
		uint32_t Join(uint32_t first, uint32_t second);
		// Has a body's set wake when the next step begins.
		void Disturb(uint32_t group);
	};

	// Wakes the sets disturbed since the last step, before anything moves.
	void RouseIslands(ecs::Store &store, const PhysicsScope &scope);

	// Wakes `bodies`, each with the whole set it sleeps in, in the middle of a
	// step: the contacts they slept with join this step's manifolds and impulses.
	// The bodies go into `RigidSolverState::Roused`.
	void WakeIslands(ecs::Store &store, const PhysicsScope &scope, std::span<const ecs::Entity> bodies);

	// Gives every island whose rest is up a set, and keeps its contacts. Run while
	// the solve that settled it is still in `state`, before the bodies of
	// `PhysicsWorld::Bodies` are marked asleep.
	//
	// @param rest    Seconds each island has been at rest.
	// @param sleeping The set each body was already asleep in, or zero.
	// @param groups  Filled with each island's set, or zero.
	void SettleIslands(
		PhysicsWorld &world,
		RigidSolverState &state,
		std::span<const float> rest,
		std::span<const uint32_t> sleeping,
		float delta,
		std::vector<uint32_t> &groups
	);

	// Renumbers the sets once most ids are used up, so a world that runs for days
	// does not keep one for every nap.
	void CompactIslands(PhysicsWorld &world, RigidSolverState &state);
}
