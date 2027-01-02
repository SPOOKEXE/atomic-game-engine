#pragma once

// The step of a body whose `CollisionDetection` is `Continuous`: it moves to
// its first impact, the contact is solved there, and it goes on with what it
// is left with, until the step is spent or its segments are.
//
// `SweepFastBodies` gathers, finds the islands and writes the poses. This owns
// what happens inside an island that holds such a body. Every island runs on
// one worker in the order of its own events, so the answer does not depend on
// how many workers there are.
//
// @tier L8 · shared

#include "ContactResponseInternal.hpp"
#include "TimeOfImpact.hpp"

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Shapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/Query.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace engine::physics {

	struct PhysicsScope;

	// How one gathered body is checked this step.
	enum class SweepMode : uint8_t {
		Swept,
		Discrete,
		Continuous,

		// Asked for `Continuous` and has a joint, which the impact's own solve
		// knows nothing about. It is swept, and its stops are counted.
		Jointed,

		// A character's root. Its own step already moved it, so it stands still
		// here, and only continuous bodies meet it.
		Character,
	};

	// The set of a body no joint holds to another.
	inline constexpr uint32_t NO_JOINT_SET = std::numeric_limits<uint32_t>::max();

	// What the continuous pass gathered, by packed body slot.
	struct SweepTables {
		const ecs::Store &Store;
		// arch-waiver ecs-copy: a reference for one pass, which the store outlives.
		const PhysicsWorld &World;
		std::span<const PlacedCollider> Shapes;
		std::span<const ColliderRecord> Records;
		std::span<const spatial::Proxy> Proxies;
		std::span<const float> Thresholds;
		std::span<const SweepMode> Modes;

		// What joints hold together stops together, so each body's set or
		// `NO_JOINT_SET`.
		std::span<const uint32_t> Sets;

		// Every moving collider's reach, or null when no two can meet.
		const spatial::HashGrid *Moving = nullptr;

		float Delta = 0.0f;
		bool RulesPass = false;

		// Gravity is added once a tick, ahead of the motion it will cause. This
		// is how much a body carries when the step begins, and what it loses a
		// second.
		core::Vector3 GravityAhead;
		core::Vector3 Gravity;

		// Where the pull depends on the place or on the body: what to ask, and for how
		// many seconds the bodies carry it when the step begins. Null in a flat world,
		// where the two above say it all.
		const scene::WorldGravity *Pulls = nullptr;
		float SecondsAhead = 0.0f;

		// The part of its gravity that `body`, now at `place`, has not fallen under yet.
		core::Vector3 GravityLeft(ecs::Entity body, const core::Vector3 &place, float seconds) const {
			if (Pulls == nullptr) return GravityAhead - Gravity * seconds;
			return scene::WeightOf(Store, *Pulls, body, place).Pull * (SecondsAhead - seconds);
		}
	};

	// One event of a continuous island.
	struct SegmentImpact {
		float Seconds = 0.0f;
		uint32_t First = 0;
		uint32_t Second = 0;

		// How often each body had changed course when this was found.
		uint32_t FirstCourse = 0;
		uint32_t SecondCourse = 0;

		// `Second` is a body slot; a static one when false.
		bool Dynamic = false;

		// Found by the sweep, so both stop instead of being solved.
		bool Stops = false;

		// How much longer a stopped body moves to press into the contact.
		float Bite = 0.0f;

		ImpactTime Impact;
	};

	// The work one worker may still do.
	struct SegmentMeter {
		spatial::TraversalBudget &Budget;
		bool Limited = false;
		bool Exhausted = false;

		// False once the budget is dry.
		bool Charge(uint64_t units);
	};

	// One island's answer.
	struct SegmentResult {
		std::vector<PlacedBody> Placed;
		std::vector<SweptContact> Contacts;
		std::vector<PathTurn> Turns;
		uint64_t Segments = 0;
		uint64_t Clamped = 0;
		uint64_t Fallbacks = 0;

		void Clear();
	};

	// Each slot's mode, or an empty list when every body is `Swept`.
	//
	// @param owners Each slot's collider, in slot order.
	// @param sets Each slot's joint set.
	void ReadSweepModes(
		ecs::Store &store,
		const PhysicsScope &scope,
		std::span<const ColliderRecord> owners,
		std::span<const uint32_t> sets,
		std::vector<SweepMode> &modes
	);

	// Joins the slots of every movable assembly with each other.
	template <class Join>
	void JoinAssemblies(const PhysicsWorld &world, std::span<const ColliderRecord> records, Join &&join) {
		static thread_local std::vector<std::pair<uint64_t, uint32_t>> members;
		members.clear();
		for (size_t slot = 0; slot < records.size(); slot++) {
			const ecs::Entity root = world.RigidAssemblyRoot(records[slot].Owner);
			if (root != ecs::NULL_ENTITY) members.emplace_back(root.Id, static_cast<uint32_t>(slot));
		}
		std::sort(members.begin(), members.end());
		for (size_t at = 1; at < members.size(); at++)
			if (members[at].first == members[at - 1].first) join(members[at - 1].second, members[at].second);
	}

	// Sorts the pairs the step solved and leaves one row each: the first
	// impact's, with the impulses of all of them.
	void MergeSweptContacts(std::vector<SweptContact> &contacts);

	// The path a slot takes when nothing is in its way.
	ImpactPath WholePath(const SweepTables &tables, uint32_t slot);

	// The first still collider a path meets after `begin`. Returns false when
	// the budget ran dry. `found.Impact.Hit` says there was one, and
	// `found.Stops` one only the sweep could answer.
	bool FindStaticImpact(
		const SweepTables &tables,
		uint32_t slot,
		const ImpactPath &path,
		float begin,
		std::span<uint64_t> scratch,
		SegmentMeter &meter,
		SegmentImpact &found
	);

	// The same against one other body.
	bool FindBodyImpact(
		const SweepTables &tables,
		uint32_t first,
		const ImpactPath &firstPath,
		uint32_t second,
		const ImpactPath &secondPath,
		float begin,
		SegmentMeter &meter,
		SegmentImpact &found
	);

	// Runs one island to the end of the step.
	//
	// @param members Its body slots, ascending.
	// @param impacts The first impacts of its continuous bodies.
	// @param stops The sweep's events among its other bodies.
	// @param actorOf One entry a slot, shared by every island; an island reads
	// and writes only its own members' entries.
	// @param fractions Takes the share of the step each stopped body moved for.
	void RunSegments(
		const SweepTables &tables,
		std::span<const uint32_t> members,
		std::span<const SegmentImpact> impacts,
		std::span<const ContinuousImpactEvent> stops,
		std::span<uint32_t> actorOf,
		std::span<float> fractions,
		std::span<uint64_t> scratch,
		SegmentMeter &meter,
		SegmentResult &result
	);
}
