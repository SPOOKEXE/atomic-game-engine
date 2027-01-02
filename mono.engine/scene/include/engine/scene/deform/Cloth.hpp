#pragma once

// The authored half of cloth: five instance classes whose rows `deform`
// simulates.
//
//   ClothGroup    simulates every ClothLattice under it together, with one
//                 gravity, wind, substep count and collision setting
//   ClothLattice  a grid of particles laid in its CFrame's XY plane; drawn as
//                 its own EditableMesh, two triangles a cell, with Color,
//                 Transparency and its Material's maps
//   ClothSeam     joins an edge of one lattice to an edge of another
//   ClothAnchor   under a lattice: holds a point, an edge, a corner or the
//                 whole lattice to its Target (a part, attachment, bone or
//                 tracked vertex), or to where it was built when Target is nil
//   ClothStrand   under a part or bone: a thread, strap, cable or fringe
//                 through points in its parent's frame, its leading points
//                 held to the parent; drawn as its own EditableMesh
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

	// What a lattice's cloth is made of: its own settings (Custom), or a
	// preset whose settings are read in their place (`ClothMaterialOf`), as
	// a part's Material is unless its PhysicsProperties are Custom.
	enum class ClothFabric : uint8_t {
		Custom,
		// Spring, stretchy and bouncy, never tears; its links stiffen
		// toward 3 x their rest.
		RubberMat,
		// The catch net: Fixed, a little elastic, never tears, and catches
		// dead (Bounciness 0).
		Net,
		// Spring and stiff; tears at 1.75 x its rest.
		Canvas,
		// Fixed, barely stretches, folds freely, never tears.
		Silk,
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
		// What parts fall by, from `Gravity`. The world's own setting is not read.
		core::Vector3 Gravity{0.0f, -9.81f, 0.0f};
		core::Vector3 Wind;
		// How strongly cloth is carried toward the wind's speed, per second.
		float WindDrag = 1.0f;
		// Velocity kept per second.
		float Damping = 0.98f;
		// Below 0, unset: Damping steps as typed. 0 to 1, the share of its
		// speed a ball thrown into the cloth at 15 studs a second comes back
		// with, by measured tables clamped to the band each reaches (deform's
		// `Bounciness.hpp`): with a Fixed lattice it replaces Damping. Under
		// XPBD a group of only Spring lattices gives a part it pushes back at
		// most that share of the speed it came in at (its contact loss); under
		// VBD it damps each Spring link's stretching, from 0.5 up.
		float Bounciness = -1.0f;
		// Distance kept from parts and, with SelfCollision, from itself.
		float Thickness = 0.05f;
		float Friction = 0.3f;
		// Substeps each 1/60 s, 1 to 64: a 30 Hz tick takes twice as many.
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
		// Push back the unanchored parts it meets, by the momentum their
		// contacts give it: bricks heaped on a sheet rest on it and sag it.
		bool PushParts = false;
		// Paint each drawn vertex by its particle's most stretched whole link's
		// strain past rest over the strain allowed: white at rest, red at the
		// group's TearStretch, else the lattice's MaxStretch, else twice its
		// rest. Off writes no colours.
		bool ShowStress = false;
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
		// Spring: above 1, the stretch its links stiffen toward, so they
		// store what a load puts in and give it back rather than stretching
		// without end; 0 for none.
		float MaxStretch = 0.0f;
		// Studs of cloth one image repeat covers with UVMode Unrolled.
		float TextureScale = 4.0f;
		ClothStretchMode StretchMode = ClothStretchMode::Fixed;
		ClothUVMode UVMode = ClothUVMode::Rest;
		// Whether parts push this lattice's particles out; off lets it pass
		// through them. Self collision is the group's and stays on.
		bool CollideParticles = true;
		ClothFabric Fabric = ClothFabric::Custom;
	};

	// The settings a lattice is stepped with: its own where its Fabric is
	// Custom, else its fabric's, which replace them without writing them.
	struct ClothMaterial {
		ClothStretchMode StretchMode = ClothStretchMode::Fixed;
		float Elasticity = 0.1f;
		float Rigidity = 0.2f;
		float StretchStrength = 10.0f;
		float TearStretch = 0.0f;
		float MaxStretch = 0.0f;
		// The fabric's Bounciness for its group, below 0 for none (Custom). A
		// group whose own Bounciness is unset takes the lowest of its
		// lattices' fabrics'.
		float Bounciness = -1.0f;
	};

	// What `lattice` is stepped with. The one rule: deform reads a lattice's
	// material only through it.
	ClothMaterial ClothMaterialOf(const ClothLattice &lattice, const ClothLatticeTuning &tuning);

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
		core::Vector3 Gravity{0.0f, -9.81f, 0.0f};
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
	const core::Name &ClothSolverEnum();
	const core::Name &ClothStretchModeEnum();
	const core::Name &ClothUVModeEnum();
	const core::Name &ClothFabricEnum();

	ecs::ClassId ClothGroupClass();
	ecs::ClassId ClothLatticeClass();
	ecs::ClassId ClothAnchorClass();
	ecs::ClassId ClothStrandClass();

	// A strand's points as SetPoints gave them, in its parent's frame.
	std::vector<core::Vector3> StrandPointsOf(const ecs::Store &store, ecs::Entity strand);

	// Sets a strand's points. False for a non-strand or more than
	// `STRAND_CAPACITY` points.
	bool SetStrandPoints(ecs::Store &store, ecs::Entity strand, std::span<const core::Vector3> points);

	// Called by `RegisterSceneComponents`, after everything before it.
	void RegisterClothComponents();

	// `ClothLatticeTuning`, registered on its own because it came later:
	// called by `RegisterSceneComponents` at the end, where new components go.
	void RegisterClothTuningComponents();

	// Called by the class tree once `Instance` exists.
	void RegisterClothClasses(ecs::ClassId instance);

	// The ClothStrand row and class, registered after the rest of the tree
	// to keep existing ids.
	void RegisterClothStrandComponents();
	void RegisterClothStrandClasses(ecs::ClassId instance);
}
