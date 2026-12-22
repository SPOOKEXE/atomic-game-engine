#pragma once

// arch-waiver public-header: forward physics API. `PhysicsWorld` holds this
// state by value.

// What a contact is made of: two surfaces and the rule between them, resolved
// to plain numbers before the solver sees the contact.
//
// `scene::SurfaceTable` holds what a material feels like and the contact rules
// between named materials or collision groups. Both are compiled to sorted
// arrays when the table changes, and each touching pair is resolved once per
// step. A rule can also let a pair pass: a disabled one always, a one-way one
// from the wrong side. Such a contact never reaches the solver or the events.
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace engine::physics {

	// What two surfaces agreed on, parallel to one manifold.
	struct ContactResponse {
		// Never below `DynamicFriction`.
		float StaticFriction = 0.5f;
		float DynamicFriction = 0.5f;
		float Restitution = 0.0f;

		// Resisting torque per newton of normal force, in metres.
		float RollingResistance = 0.0f;

		// The velocity of `B` relative to `A` that friction drives the contact
		// towards, in world space and in the contact plane. Zero unless one of
		// the surfaces is a conveyor.
		core::Vector3 TangentVelocity;

		bool operator==(const ContactResponse &) const = default;
	};

	// One side's contribution to a contact.
	struct ContactSurface {
		// The part's material, or invalid for none.
		core::Name Material;

		// The collider's group. Filled only when a rule names groups.
		core::Name Group;

		float StaticFriction = 0.5f;
		float DynamicFriction = 0.5f;
		float Restitution = 0.0f;
		float RollingResistance = 0.0f;

		scene::CombineRule FrictionCombine{scene::CombineMode::GeometricMean, 0};
		scene::CombineRule RestitutionCombine{scene::CombineMode::Maximum, 0};
		scene::CombineRule RollingCombine{scene::CombineMode::Maximum, 0};

		// Where the material's name falls among the table's rows as text, or
		// `NO_CLAIM` when it is not in the table and so claims no combine mode.
		static constexpr uint32_t NO_CLAIM = std::numeric_limits<uint32_t>::max();
		uint32_t TextOrder = NO_CLAIM;

		// How fast the surface itself moves, in world space.
		core::Vector3 Velocity;
	};

	// What two surfaces agree on with no rule between them.
	//
	// The higher combine priority wins; at equal priority, the surface whose
	// name sorts first as text. Symmetric in its arguments except for
	// `TangentVelocity`, which changes sign.
	//
	// @param normal The contact's normal, from `a` to `b`.
	ContactResponse
	CombineSurfaces(const ContactSurface &a, const ContactSurface &b, const core::Vector3 &normal);

	// The surface table and rules, sorted for lookup.
	struct CompiledContactRules {
		// One surface by its material id, with where its name falls in text order.
		struct Row {
			uint32_t Material = 0;
			uint32_t TextOrder = 0;
			scene::SurfaceProperties Properties;
		};

		// One contact rule with its names turned into ids.
		struct Rule {
			scene::ContactMatch Match = scene::ContactMatch::Material;
			// The two names' process-local ids, low then high. A rule against
			// anything keeps its one name in `Low` and `ANYTHING` in `High`.
			uint32_t Low = 0;
			uint32_t High = 0;
			// The rule's place in the authored list.
			uint32_t Order = 0;

			static constexpr uint32_t ANYTHING = core::Name::INVALID;
		};

		// arch-waiver ecs-copy: the table the rows below were built from, compared with
		// the store's to decide whether to build them again.
		scene::SurfaceTable Source;
		std::vector<Row> Rows;
		std::vector<Rule> Rules;
		// Whether any rule names collision groups.
		bool NamesGroups = false;
		// Whether any rule can let a pair pass.
		bool CanPass = false;

		void Compile(const scene::SurfaceTable &table);

		const Row *FindRow(core::Name material) const;

		// The one rule that answers a pair, or `nullptr`. See
		// `scene::ContactRule` for which one that is.
		const scene::ContactRule *Find(const ContactSurface &a, const ContactSurface &b) const;
	};

	// A one-way pair in contact, and which way it was decided. The decision
	// holds until the two separate.
	struct OneWayPair {
		ecs::Entity A;
		ecs::Entity B;
		bool Passing = false;
	};

	// One physics world's resolved surfaces, rewritten by each narrow phase.
	struct ContactSurfaceState {
		// Positions in `Surfaces` of a manifold's two sides.
		struct Sides {
			uint32_t First = 0;
			uint32_t Second = 0;
		};

		CompiledContactRules Rules;

		// Parallel to `PhysicsWorld::Manifolds`.
		std::vector<ContactResponse> Responses;
		std::vector<Sides> ManifoldSides;

		// One entry per collider a touching pair names.
		std::vector<ContactSurface> Surfaces;

		// Sorted by pair.
		std::vector<OneWayPair> OneWay;
		std::vector<OneWayPair> OneWayNext;

		// Scratch. The slot arrays map a proxy to one past its entry in
		// `Surfaces`, and hold zero between steps.
		std::vector<uint32_t> DynamicSlots;
		std::vector<uint32_t> StaticSlots;
		std::vector<uint32_t> Loaded;
		std::vector<uint8_t> Passing;
	};
}
