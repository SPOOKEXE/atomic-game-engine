#pragma once

// The authored half of cloth: four instance classes whose rows `deform`
// simulates.
//
//   ClothGroup    simulates every ClothLattice under it together, with one
//                 gravity, wind, substep count and collision setting
//   ClothLattice  a grid of particles laid in its CFrame's XY plane; drawn as
//                 its own EditableMesh, two triangles a cell, with Color,
//                 Transparency and its SurfaceAppearance's maps
//   ClothSeam     joins an edge of one lattice to an edge of another
//   ClothAnchor   under a lattice: holds a point, an edge, a corner or the
//                 whole lattice to its Target (a part, attachment, bone or
//                 tracked vertex), or to where it was built when Target is nil
//
// Only authored values live here. Particles live in `deform`'s runtime and are
// rebuilt when any of these rows changes, so nothing per tick replicates. The
// one exception is `ClothLatticeTuning`, every lattice's second row: it is read
// each step, so changing it never rebuilds or resets the cloth.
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

	// How a lattice's row and column links hold their length.
	enum class ClothStretchMode : uint8_t {
		// Stiff links (their compliance from Elasticity) and long-range tethers
		// to its pinned particles: the lattice keeps its cell size, however
		// hard its anchors pull.
		Fixed,
		// Soft springs and no tethers: the lattice grows to whatever size its
		// anchors and forces pull it to. Its cells take the size its pinned
		// particles hold it at (rows and columns apart), so it stays an even
		// grid; its springs give under everything else by its strengths.
		Spring,
	};

	// How a lattice's texture coordinates are laid.
	enum class ClothUVMode : uint8_t {
		// Fixed per particle: the image covers the lattice once and stretches
		// with it.
		Rest,
		// Measured each frame along the lattice's current rows and columns from
		// its centre, TextureScale studs per image: texels stay one size however
		// far it stretches, and more of the image shows as it grows.
		Unrolled,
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
		uint8_t Reserved[3] = {};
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

	// Every ClothLattice's second row: settings read each step, so changing
	// one takes effect on the running cloth, never rebuilding or resetting it.
	struct ClothLatticeTuning {
		// Rest length of the links along X (between columns) and along Y
		// (between rows), in studs; 0 takes Width / (Columns - 1) and
		// Height / (Rows - 1). Fixed holds them exactly; Spring pulls toward
		// them.
		float CellWidth = 0.0f;
		float CellHeight = 0.0f;
		// Spring: a sheet hung by one edge lengthens by about 1 /
		// StretchStrength under its own weight, whatever its size and
		// resolution.
		float StretchStrength = 10.0f;
		// Spring: cell diagonals' and bend links' strength as a share of
		// StretchStrength.
		float ShearStrength = 0.5f;
		float BendStrength = 0.05f;
		// Spring: how fast a stretching or shrinking spring loses that speed,
		// per second; 0 leaves it to the group's Damping.
		float SpringDamping = 4.0f;
		// Studs of cloth one image repeat covers with UVMode Unrolled.
		float TextureScale = 4.0f;
		ClothStretchMode StretchMode = ClothStretchMode::Fixed;
		ClothUVMode UVMode = ClothUVMode::Rest;
		// Whether parts push this lattice's particles out; off lets it pass
		// through them. Self collision is the group's and stays on.
		bool CollideParticles = true;
		uint8_t Reserved = 0;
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
	const core::Name &ClothStretchModeEnum();
	const core::Name &ClothUVModeEnum();

	ecs::ClassId ClothGroupClass();
	ecs::ClassId ClothLatticeClass();
	ecs::ClassId ClothSeamClass();
	ecs::ClassId ClothAnchorClass();

	// Called by `RegisterSceneComponents`, after everything before it.
	void RegisterClothComponents();

	// `ClothLatticeTuning`, registered on its own because it came later:
	// called by `RegisterSceneComponents` at the end, where new components go.
	void RegisterClothTuningComponents();

	// Called by the class tree once `Instance` exists.
	void RegisterClothClasses(ecs::ClassId instance);
}
