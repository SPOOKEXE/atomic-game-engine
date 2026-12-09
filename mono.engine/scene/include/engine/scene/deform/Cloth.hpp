#pragma once

// The authored half of cloth: four instance classes whose rows `deform`
// simulates.
//
//   ClothGroup    simulates every ClothLattice under it together, with one
//                 gravity, wind, substep count and collision setting
//   ClothLattice  a grid of particles laid in its CFrame's XY plane; drawn as
//                 its own EditableMesh, with Color and Transparency
//   ClothSeam     joins an edge of one lattice to an edge of another
//   ClothAnchor   under a lattice: holds a point, an edge, a corner or the
//                 whole lattice to its Target (a part, attachment, bone or
//                 tracked vertex), or to where it was built when Target is nil
//
// Only authored values live here. Particles live in `deform`'s runtime and are
// rebuilt when any of these rows changes, so nothing per tick replicates.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>

namespace engine::scene {

	// The four sides of a lattice. Bottom is row 0, Left is column 0.
	enum class ClothEdge : uint8_t {
		Bottom,
		Top,
		Left,
		Right,
	};

	// What a `ClothAnchor` holds.
	enum class ClothAnchorRegion : uint8_t {
		// The particle at Column, Row.
		Point,
		// Every particle along Edge.
		Edge,
		// The corner where Edge starts (its column 0 or row 0 end).
		Corner,
		// Every particle: the lattice moves rigidly with its target.
		All,
	};

	// What a cloth tests against parts' shapes: each particle, or each
	// particle and each link between two, so a bar thinner than the spacing
	// cannot slip between them.
	enum class ClothCollisionMode : uint8_t {
		Point,
		Edge,
	};

	// How a cloth's particles are solved each substep.
	enum class ClothSolver : uint8_t {
		// Each constraint projected in turn: cheap, and stretches where many
		// links pull in a line (a long strip sawn over a bar, a heavy weight
		// on a light strip) and only keeps particles, not faces, apart.
		XPBD,
		// Vertex block descent: a Newton step per particle with stiff links and
		// contacts held by multipliers kept between substeps, so it barely
		// stretches, friction holds, and with SelfCollision the cloth's faces
		// and edges keep apart (offset contact). Costs about four times XPBD.
		VBD,
	};

	// The ClothGroup row: one simulation for every ClothLattice under it.
	struct ClothGroup {
		core::Vector3 Gravity{0.0f, -196.2f, 0.0f};
		core::Vector3 Wind;
		// How strongly cloth is carried toward the wind's speed, per second.
		float WindDrag = 1.0f;
		// Velocity kept per second.
		float Damping = 0.98f;
		// Distance kept from parts and, with SelfCollision, from itself.
		float Thickness = 0.05f;
		float Friction = 0.3f;
		int32_t Substeps = 4;
		int32_t Iterations = 2;
		bool Enabled = true;
		bool SelfCollision = false;
		// Push cloth out of the parts its lattices pass through.
		bool CollideWithParts = true;
		// Draw every particle as a sphere of Thickness, white when free, red
		// when pinned and yellow while it touches something: what the solver
		// actually collides, to see where it clips.
		bool ShowParticles = false;
		ClothCollisionMode CollisionMode = ClothCollisionMode::Point;
		ClothSolver Solver = ClothSolver::XPBD;
		uint8_t Reserved[2] = {};
	};

	// The ClothLattice row: one grid of particles and its cloth material.
	struct ClothLattice {
		// Where the lattice is built: its XY plane, centred on Position.
		core::CFrame Origin;
		float Width = 4.0f;
		float Height = 4.0f;
		// Clamped to 2..256 when built.
		int32_t Columns = 16;
		int32_t Rows = 16;
		float Mass = 1.0f;
		// 0 barely stretches, 1 stretches like elastic.
		float Elasticity = 0.1f;
		// 0 folds like silk, 1 barely folds.
		float Rigidity = 0.2f;
		// Stretch past which a row or column link tears; 0 never tears.
		float TearStretch = 0.0f;
	};

	// The ClothSeam row: joins an edge of LatticeA to an edge of LatticeB.
	struct ClothSeam {
		ecs::Entity LatticeA = ecs::NULL_ENTITY;
		ecs::Entity LatticeB = ecs::NULL_ENTITY;
		ClothEdge EdgeA = ClothEdge::Right;
		ClothEdge EdgeB = ClothEdge::Left;
		// Run EdgeB backwards.
		bool Reversed = false;
		// Pull the edges together rather than keep the gap they were built with.
		bool CloseGap = true;
		float Elasticity = 0.0f;
	};

	// The ClothAnchor row: holds a region of its parent lattice to Target.
	struct ClothAnchor {
		// Nil holds the particles where they were built.
		ecs::Entity Target = ecs::NULL_ENTITY;
		ClothAnchorRegion Region = ClothAnchorRegion::Edge;
		ClothEdge Edge = ClothEdge::Top;
		uint8_t Reserved[2] = {};
		// Clamped to the lattice when built.
		int32_t Column = 0;
		int32_t Row = 0;
		// 1 pins; less pulls that fraction of the way each substep.
		float Strength = 1.0f;
		bool Enabled = true;
		uint8_t Padding[7] = {};
	};

	// Enum names, for `EnumTable` and properties.
	const core::Name &ClothEdgeEnum();
	const core::Name &ClothAnchorRegionEnum();
	const core::Name &ClothCollisionModeEnum();
	const core::Name &ClothSolverEnum();

	ecs::ClassId ClothGroupClass();
	ecs::ClassId ClothLatticeClass();
	ecs::ClassId ClothSeamClass();
	ecs::ClassId ClothAnchorClass();

	// Called by `RegisterSceneComponents`, after everything before it.
	void RegisterClothComponents();

	// Called by the class tree once `Instance` exists.
	void RegisterClothClasses(ecs::ClassId instance);
}
