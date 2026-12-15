#pragma once

// Parts welded together, moved and solved as one body.
//
// An assembly has one root part. Its mass, centre and inertia come from its
// members, contacts and joints on any member act on it, and every member's
// transform and motion follow the root's. A root nothing may move (anchored,
// kinematic or a character's) holds the whole assembly.
//
// One step: `BeginAssemblies` before integration, `MoveAssemblies` after it,
// `HoldAssemblies` after the continuous sweep, and `PlaceAssemblies` once the
// solver has published the root.
//
// A part that collides as convex pieces is an assembly by itself: the weight of
// a bowl sits below the middle of its box, and this is where a body may have its
// centre of mass away from its frame.
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstdint>
#include <vector>

namespace engine::physics {
	class PhysicsWorld;
	struct PhysicsScope;

	// One part of an assembly.
	struct AssemblyMember {
		ecs::Entity Part;
		// The part in the root's frame.
		core::CFrame Local;
		// The part's own centre of mass in the root's frame.
		core::Vector3 Centre{};
		// Kilograms, and the moments in the root's axes about the part's own
		// centre: xx, yy, zz, xy, xz, yz. Zero for a part that is not dynamic.
		float Mass = 0.0f;
		float Inertia[6] = {};
	};

	struct RigidAssembly {
		ecs::Entity Root;
		// Its range of `AssemblySet::Members`. The root comes first.
		uint32_t FirstMember = 0;
		uint32_t MemberCount = 0;
		// Whether the solver may move it.
		bool Movable = false;
		bool Turns = false;
		float Mass = 0.0f;
		// The centre of mass, and the inertia about it, in the root's frame.
		core::Vector3 Centre;
		float Inertia[6] = {};
		// The root's frame when the step began, and the world velocity of the
		// centre of mass over the step.
		core::CFrame Began;
		core::Vector3 Linear;
	};

	struct AssemblySet {
		// Sorted by root.
		std::vector<RigidAssembly> List;
		std::vector<AssemblyMember> Members;

		// The assembly `root` leads, or null.
		const RigidAssembly *Find(ecs::Entity root) const;
	};

	// Finds this step's assemblies and gives each the momentum its members carry.
	// A push on any one member, from a script, a load or gravity, therefore moves
	// the whole by the right amount. A change to the welds wakes what it touches.
	void BeginAssemblies(ecs::Store &store, const PhysicsScope &scope);

	// Turns each integrated root about its assembly's centre of mass instead of
	// its own origin, and places the members.
	void MoveAssemblies(ecs::Store &store, const PhysicsScope &scope);

	// Stops a whole assembly where the sweep stopped the first of its members.
	void HoldAssemblies(ecs::Store &store, const PhysicsScope &scope);

	// Puts every member where its root is, moving as it does. The members of a
	// root with no `scene::Motion` lose theirs.
	//
	// @param publish Whether the step is over, so the writes are claimed as
	//                changes for replication.
	void PlaceAssemblies(ecs::Store &store, const PhysicsScope &scope, bool publish);

	// Moves a whole assembly at the velocity `part` was just given. Called by
	// `BodyMotion`; a part welded to nothing known yet is remembered until
	// `BeginAssemblies` has found its welds.
	void SpreadVelocity(ecs::Store &store, PhysicsWorld &world, ecs::Entity part);

	// Where a body's frame is after it has moved by `linear` and turned by
	// `angular` about `centre` for `seconds`.
	core::CFrame AdvancedAbout(
		const core::CFrame &frame,
		const core::Vector3 &centre,
		const core::Vector3 &linear,
		const core::Vector3 &angular,
		float seconds
	);
}
