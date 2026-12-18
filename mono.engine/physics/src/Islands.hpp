#pragma once

// Bodies that fell asleep together wake together, in the step that disturbs one
// of them.
//
// Nothing finds the contacts between two sleepers, so each set of bodies keeps
// the contacts it fell asleep with. One touched in the middle of a step is then
// solved with everything it was holding up, as if it had never slept.
//
// @tier L8 · shared

#include "PairLinks.hpp"

#include <engine/core/IdMap.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/physics/ContactResponse.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/physics/PhysicsWorld.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::physics {
	struct PhysicsScope;
	struct RigidSolverState;

	// One contact two sleepers, or a sleeper and what holds it, went to sleep
	// with. The two are in `SleepGroups::Pairs`, at the same slot.
	struct DormantContact {
		core::Vector3 Normal;
		uint32_t FirstPoint = 0;
		uint32_t PointCount = 0;
		uint32_t Group = 0;
		// The next contact of the set, or `SleepGroups::NONE`.
		uint32_t Next = 0;
		ContactResponse Response;
	};

	// One point of it, and the impulses it was carrying.
	struct DormantPoint {
		ContactPoint Point;
		float Normal = 0.0f;
		float Tangent[2] = {};
	};

	// The bodies that are asleep, and the sets of them that sleep as one.
	// `RestingBody::Island` names a body's set. Zero is no set: a body put to
	// sleep by hand, which wakes alone.
	//
	// Nothing here is visited by a step that disturbs none of it, however many
	// sleep. Each set lists its bodies and its contacts, so waking one costs that
	// set.
	struct SleepGroups {
		static constexpr uint32_t NONE = core::IdMap::NOTHING;

		// A list through the slots of `Bodies`, or of `Contacts`.
		struct List {
			uint32_t First = NONE;
			uint32_t Last = NONE;
		};

		// What each set was merged into, itself for one that stands. Indexed by
		// id, as are the next three.
		std::vector<uint32_t> Merged{0};
		// The step length each set was last solved with, seconds.
		std::vector<float> Delta{0.0f};
		std::vector<List> BodiesOf{List{}};
		std::vector<List> ContactsOf{List{}};
		// Sets to wake when the next step begins.
		std::vector<uint32_t> Waking;
		// Sets asleep now.
		size_t Live = 0;

		// The sleepers, by slot. The slot of one that left alone is null until its
		// set wakes.
		//@{
		std::vector<RestingBody> Bodies;
		std::vector<uint32_t> NextBody;
		std::vector<uint32_t> VacantBodies;
		core::IdMap Slots;
		//@}

		// The contacts they sleep with, by slot, and their points in runs of one
		// to four. A run let go is given to the next contact with as many points.
		//@{
		PairLinks Pairs;
		std::vector<DormantContact> Contacts;
		std::vector<DormantPoint> Points;
		std::array<std::vector<uint32_t>, ContactManifold::MAXIMUM_POINTS + 1> VacantPoints;
		//@}

		// Opens a set.
		uint32_t Open(float delta);
		// The set that stands for `group`.
		uint32_t Find(uint32_t group) const;
		// Makes one set of two and returns it.
		uint32_t Join(uint32_t first, uint32_t second);
		// Has a body's set wake when the next step begins.
		void Disturb(uint32_t group);

		// The row of a body that is asleep, or null.
		const RestingBody *Sleeper(ecs::Entity body) const;
		// Puts a body to sleep in the set it names. It may not be asleep already.
		void Lay(const RestingBody &body);
		// Takes one sleeper out and leaves its set as it is.
		//
		// @return Whether it was asleep.
		bool Lift(ecs::Entity body);
		// Takes out every body of a set that stands, adding them to `bodies`.
		void LiftAll(uint32_t group, std::vector<RestingBody> &bodies);

		// Keeps a contact with a set that stands.
		//
		// @return Its points, to be filled in.
		std::span<DormantPoint> Keep(
			uint32_t group, const ContactManifold &manifold, uint32_t points, const ContactResponse &response
		);
		// Calls `visit` with the slot of each contact of a set that stands, then
		// lets go of them all.
		template <class Visit> void Release(uint32_t group, Visit &&visit) {
			for (uint32_t slot = ContactsOf[group].First; slot != NONE;) {
				const DormantContact &contact = Contacts[slot];
				const uint32_t next = contact.Next;
				visit(slot);
				if (contact.PointCount != 0) VacantPoints[contact.PointCount].push_back(contact.FirstPoint);
				Pairs.Erase(slot);
				slot = next;
			}
			ContactsOf[group] = List{};
		}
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
	// With `RigidSolverState::SleepInMovingIslands`, gives a set to each part of
	// a moving island whose bodies have all rested `SLEEP_SETTLE_SECONDS` and
	// touch no body still moving, joined through contacts between two of them,
	// and keeps the part's contacts with each other and with what cannot move.
	// A rested body touching a mover stays awake between the two, listed in
	// `RigidSolverState::PartWatches`, and wakes the part once it moves faster
	// than `WAKE_SPEED`.
	//
	// @param rest    Seconds each body has rested.
	// @param islands Seconds each island has been at rest.
	// @param sleeping The set each body was already asleep in, or zero.
	// @param groups  Filled with each body's set, or zero.
	void SettlePartsOfIslands(
		PhysicsWorld &world,
		RigidSolverState &state,
		std::span<const float> rest,
		std::span<const float> islands,
		std::span<const uint32_t> sleeping,
		float delta,
		std::vector<uint32_t> &groups
	);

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
	void CompactIslands(RigidSolverState &state);

	// Forgets the sleepers that were destroyed and wakes what they slept with, for
	// a world whose changes were not listed. One that was listed is seen to where
	// it leaves the static set.
	void SweepSleepers(const ecs::Store &store, RigidSolverState &state);
}
