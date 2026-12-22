#pragma once

// What each named material feels like, once per world instead of once per row.
//
// `Surface` is a `core::Name` and this is what the name indexes. The point is
// the arithmetic: friction and restitution are the same two floats on every
// wooden crate in the world, so storing them per entity buys a column that is
// mostly duplicates and a load per body per contact. `ecs/AGENTS.md` calls this
// exact shape out - a shared fact stored per-entity belongs in a resource, and
// the loop reads it once.
//
// **There is deliberately no get-or-default.** `Find` returns `nullptr` for a
// material nobody registered, and the caller decides what that means. A silent
// default is a typo in a material name that behaves like working code for a
// month and then explains a bug nobody can reproduce.
//
// **Contact rules live here too**, because a rule overrides what two surfaces
// would have agreed on. `physics` compiles them to a sorted table once and
// resolves each contact against it; nothing here is read in a solver loop.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace engine::scene {

	// How two bodies' values for one coefficient become the pair's.
	enum class CombineMode : uint8_t {
		// The square root of the product: friction's default.
		GeometricMean,
		Average,
		Minimum,
		// Restitution's and rolling resistance's default.
		Maximum,
		Multiply,
	};

	inline constexpr uint8_t COMBINE_MODE_COUNT = 5;

	// A mode's stable name, as a file and a script spell it.
	std::string_view Describe(CombineMode mode);

	// The mode a name spells, or nothing.
	std::optional<CombineMode> CombineModeNamed(std::string_view name);

	// One surface's claim on how a coefficient combines.
	//
	// **The higher priority wins. At equal priority the mode of the surface
	// whose name sorts first wins**, compared as text so every machine agrees.
	// A part whose material is not in the table makes no claim, and with no
	// claim on either side the coefficient's default mode applies.
	struct CombineRule {
		CombineMode Mode = CombineMode::GeometricMean;
		uint8_t Priority = 0;

		bool operator==(const CombineRule &) const = default;
	};

	// The contact coefficients for one material.
	//
	// @since v0.4
	struct SurfaceProperties {
		// Coulomb friction while sliding, from 0 to `MAXIMUM_FRICTION`.
		float Friction = 0.5f;

		// Restitution, 0 for a dead stop and 1 for a lossless bounce.
		float Restitution = 0.0f;

		// Coulomb friction before sliding starts. Absent means the same as
		// `Friction`; a value below it is raised to it when a pair resolves.
		std::optional<float> StaticFriction{};

		// The resisting torque per newton of normal force, in metres: the
		// distance a wheel's contact is pushed ahead of its axle.
		float RollingResistance = 0.0f;

		CombineRule FrictionCombine{CombineMode::GeometricMean, 0};
		CombineRule RestitutionCombine{CombineMode::Maximum, 0};
		CombineRule RollingCombine{CombineMode::Maximum, 0};

		// How fast this surface moves under what rests on it, in metres per
		// second in the part's own frame. The part itself stays where it is, so
		// this is a conveyor. Only the component along the contact is used.
		core::Vector3 SurfaceVelocity{};

		bool operator==(const SurfaceProperties &) const = default;
	};

	// The largest friction coefficient a surface or a rule may hold.
	inline constexpr float MAXIMUM_FRICTION = 100.0f;

	// The largest rolling resistance, in metres.
	inline constexpr float MAXIMUM_ROLLING_RESISTANCE = 10.0f;

	// The largest speed of a conveyor surface, in metres per second.
	inline constexpr float MAXIMUM_SURFACE_SPEED = 1000.0f;

	// One row: the name, and what it resolves to.
	//
	// @since v0.4
	struct SurfaceRow {
		// The material's stable name, as a `Surface` component carries it.
		core::Name Material;

		// What that material feels like.
		SurfaceProperties Properties;

		bool operator==(const SurfaceRow &) const = default;
	};

	// What the two names of a `ContactRule` are.
	enum class ContactMatch : uint8_t {
		// `Surface::Material` names.
		Material,
		// Collision groups.
		Group,
	};

	// What happens between two named kinds of part, over what their surfaces say.
	//
	// **One rule answers a pair, the most specific one**: a rule naming both
	// materials, then one naming a material against anything, then the same two
	// for collision groups. Between two rules naming one side each, the one set
	// first wins.
	struct ContactRule {
		ContactMatch Match = ContactMatch::Material;

		// The two sides, in either order unless `OneWay` is set. An invalid
		// `First` matches anything.
		core::Name First{};
		core::Name Second;

		// Replaces both the static and the dynamic friction of the pair.
		std::optional<float> Friction{};

		std::optional<float> Restitution{};

		// `false` makes the pair pass through each other: no push and no event.
		bool Enabled = true;

		// Makes `Second` a one-way platform for `First`. Contact is solid only
		// when `First` arrives on the side `Second`'s own up axis points to and
		// is not moving away from it. Anything else, including a part that
		// starts inside or is moved inside, passes through until it has left.
		bool OneWay = false;

		bool operator==(const ContactRule &) const = default;
	};

	// The world's material table and contact rules.
	//
	// A resource, so it is one per world and reached by name rather than by a
	// query. Stored as a flat vector in insertion order and searched linearly:
	// a world has tens of materials, and insertion order is program order, so
	// two runs of one scene hold an identical table and a snapshot of it is
	// byte-identical.
	//
	// @since v0.4
	struct SurfaceTable {
		// How many materials and how many rules one world may hold.
		static constexpr size_t MAXIMUM_ROWS = 1024;
		static constexpr size_t MAXIMUM_RULES = 1024;

		// The rows, in the order they were first set.
		//
		// Public because the serialiser this module registers walks it, and a
		// friend declaration to hide four bytes from a caller that could write
		// them through `Set` anyway is ceremony.
		std::vector<SurfaceRow> Rows;

		// The rules, in the order they were first set.
		std::vector<ContactRule> Rules;

		// Records what a material feels like, replacing any existing row.
		//
		// @param material   The material's stable name.
		// @param properties What it feels like.
		// @return `false`, changing nothing, when the name is invalid, a value is
		//         outside its range or not finite, or the table is full.
		bool Set(core::Name material, const SurfaceProperties &properties);

		// Forgets a material. Parts that name it fall back to the defaults.
		bool Remove(core::Name material);

		// What a material feels like, or nothing.
		//
		// @param material The name to resolve.
		// @return A pointer into `Rows`, invalidated by the next `Set`, or
		//         `nullptr` when the material was never registered.
		const SurfaceProperties *Find(core::Name material) const;

		// Records a rule, replacing the one with the same match and names.
		//
		// @return `false`, changing nothing, when `Second` is invalid, a value is
		//         outside its range, a one-way rule names one kind twice, or the
		//         table is full.
		bool SetRule(const ContactRule &rule);

		// Removes the rule between two names, in either order.
		bool RemoveRule(ContactMatch match, core::Name first, core::Name second);

		// The number of registered materials.
		size_t Count() const {
			return Rows.size();
		}

		bool operator==(const SurfaceTable &) const = default;
	};

	// Whether every value is finite and inside its range.
	bool Valid(const SurfaceProperties &properties);
	bool Valid(const ContactRule &rule);
}
