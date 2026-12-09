#pragma once

// The authored half of cloth: five instance classes whose rows `deform`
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
//   ClothStrand   under a part or bone: a thread, strap, cable or fringe
//                 through points in its parent's frame, its leading points
//                 held to the parent; drawn as its own EditableMesh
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
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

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
		// Push back the unanchored parts it meets, by the momentum their
		// contacts give it: bricks heaped on a sheet rest on it and sag it.
		bool PushParts = false;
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

	// How many points a ClothStrand holds.
	inline constexpr size_t STRAND_CAPACITY = 64;

	// The ClothStrand row: a thread through Points (SetPoints) in its parent's
	// frame, its first Held points following the parent and the rest hanging.
	// Each segment barely stretches; Bending resists folding over two
	// segments and AngleLimit bounds the turn between two from its rest turn.
	// Strands under one parent are one solve: Gravity, Wind, WindDrag,
	// Damping, CollideWithParts, ColliderGroup and the inertia block are read
	// from the first of them, and they keep out of shapes by the largest
	// Radius among them.
	struct ClothStrand {
		core::Vector3 Gravity{0.0f, -196.2f, 0.0f};
		core::Vector3 Wind;
		// How strongly the strand is carried toward the wind's speed, per second.
		float WindDrag = 1.0f;
		// Velocity kept per second.
		float Damping = 0.98f;
		// Studs: how thick it draws and how far it stays from what it meets.
		float Radius = 0.05f;
		// 0 folds freely, 1 hardly bends.
		float Bending = 0.1f;
		// Degrees a segment may turn from its rest angle to the one before; 0
		// for no limit.
		float AngleLimit = 0.0f;
		// The whole strand's mass, shared by its points.
		float Mass = 0.1f;
		// Stretch past which a segment tears; 0 never tears.
		float TearStretch = 0.0f;
		// How many leading points follow the parent.
		int32_t Held = 1;
		// Sides of the drawn tube, 3 to 8; 0 draws a ribbon facing the camera.
		int32_t Sides = 4;
		// How many of Points are used.
		uint32_t Count = 0;
		bool Enabled = true;
		// Keep out of the parts it passes, other than its own parent.
		bool CollideWithParts = true;
		// Draw every particle as a sphere of Radius (see ClothGroup).
		bool ShowParticles = false;
		uint8_t Reserved[1] = {};
		// In the parent's frame, from the held end.
		core::Vector3 Points[STRAND_CAPACITY] = {};
	};

	// Enum names, for `EnumTable` and properties.
	const core::Name &ClothEdgeEnum();
	const core::Name &ClothAnchorRegionEnum();
	const core::Name &ClothCollisionModeEnum();

	ecs::ClassId ClothGroupClass();
	ecs::ClassId ClothLatticeClass();
	ecs::ClassId ClothSeamClass();
	ecs::ClassId ClothAnchorClass();
	ecs::ClassId ClothStrandClass();

	// A strand's points as SetPoints gave them, in its parent's frame.
	std::vector<core::Vector3> StrandPointsOf(const ecs::Store &store, ecs::Entity strand);

	// Sets a strand's points. False for a non-strand or more than
	// `STRAND_CAPACITY` points.
	bool SetStrandPoints(ecs::Store &store, ecs::Entity strand, std::span<const core::Vector3> points);

	// Called by `RegisterSceneComponents`, after everything before it.
	void RegisterClothComponents();

	// Called by the class tree once `Instance` exists.
	void RegisterClothClasses(ecs::ClassId instance);

	// The ClothStrand row and class, registered after the rest of the tree
	// to keep existing ids.
	void RegisterClothStrandComponents();
	void RegisterClothStrandClasses(ecs::ClassId instance);
}
