#pragma once

// The authored half of soft bodies, simulated by `deform`.
//
//   SoftBody       makes its `Mesh` (a MeshPart, SkinnedMeshPart or a part
//                  drawing an EditableMesh) soft: the SoftBody draws the
//                  deformed copy, while the Mesh stays where it is posed - the
//                  "true position" the soft copy is pulled back toward
//   SoftBodyLayer  under a SoftBody: a sphere in the Mesh's frame whose
//                  vertices give way more (Softness) or crease more (Crease)
//
// PreviewMode chooses what a presenting side draws: the deformed copy alone,
// the rest mesh alone, or both with the rest mesh as a faint ghost.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/deform/Cloth.hpp>

#include <cstdint>

namespace engine::scene {

	enum class SoftBodyPreview : uint8_t {
		Deformed,
		Rest,
		Both,
	};

	// The SoftBody row: which Mesh it softens and how the soft copy moves.
	struct SoftBody {
		ecs::Entity Mesh = ecs::NULL_ENTITY;
		core::Vector3 Gravity{0.0f, -196.2f, 0.0f};
		// 0 is jelly, 1 holds every edge's length.
		float Stiffness = 0.6f;
		// 0 lets it squash flat, 1 keeps its volume.
		float Pressure = 0.8f;
		// How hard each vertex is pulled back to its place on the Mesh, 0 to 1.
		float ShapeRetention = 0.15f;
		// Velocity kept per second.
		float Damping = 0.9f;
		float Mass = 1.0f;
		float Thickness = 0.02f;
		float Friction = 0.4f;
		// Stretch past which a surface edge tears (1.5 is half again its rest
		// length); 0 never tears. A torn edge stops being pulled back to the
		// Mesh, and the triangles on it are no longer drawn.
		float TearStretch = 0.0f;
		// Substeps each 1/60 s, 1 to 64: a 30 Hz tick takes twice as many.
		int32_t Substeps = 4;
		int32_t Iterations = 2;
		SoftBodyPreview PreviewMode = SoftBodyPreview::Deformed;
		bool Enabled = true;
		bool CollideWithParts = true;
		// Write the deformed shape into the Mesh's own EditableMesh (as
		// rest-space offsets under skinning) instead of drawing a copy, so
		// the Mesh keeps its materials, vertex streams and tile textures.
		// The Mesh must draw an EditableMesh. Its collision, if it collides
		// by its mesh, follows the deformed shape. PreviewMode Rest writes the
		// rest shape; Both shows the deformed one. Turning this off, disabling
		// the body or removing it writes the rest shape back.
		bool DeformInPlace = false;
		// Hold the volume with tetrahedra to a centre point (Pressure). Off
		// for an open mesh (a garment) or a whole body, where one centre is
		// wrong.
		bool KeepVolume = true;
		// Draw every particle as a sphere of Thickness (see ClothGroup).
		bool ShowParticles = false;
		uint8_t Reserved[2] = {};
		// How strongly the whole body keeps its shape as one turning lump, 0
		// to 1, so a jelly turns as one; 0 off.
		float ShapeMatching = 0.0f;
	};

	// Makes its parent soft: the part (a MeshPart, a SkinnedMeshPart, a plain
	// Part or any studio primitive) it sits under. A parent drawing an
	// EditableMesh is deformed in place, keeping its own materials; any other
	// mesh (a loaded asset, a built-in primitive) is drawn by this instance
	// as a copy split `Resolution` times, in the parent's look, with the
	// parent hidden for this viewer. SoftBodyLayer children work as under a
	// SoftBody.
	struct MeshSoftBody {
		core::Vector3 Gravity{0.0f, 0.0f, 0.0f};
		// 0 lets edges stretch like jelly, 1 holds every edge's length.
		float Stiffness = 0.6f;
		// 0 folds freely, 1 resists every fold.
		float Rigidity = 0.5f;
		// How hard it springs back to its own shape, 0 to 1: the memory
		// foam factor. Low with high Damping comes back slowly.
		float Recovery = 0.2f;
		// 0 lets it squash flat, 1 keeps its volume (with KeepVolume).
		float Pressure = 0.8f;
		// Velocity kept per second.
		float Damping = 0.9f;
		float Mass = 1.0f;
		float Thickness = 0.02f;
		float Friction = 0.4f;
		// Stretch past which a surface edge tears; 0 never tears.
		float TearStretch = 0.0f;
		// Substeps each 1/60 s, 1 to 64: a 30 Hz tick takes twice as many.
		int32_t Substeps = 4;
		int32_t Iterations = 2;
		// Times each triangle is split in four for a copied mesh, 0 to 4, so a
		// box of twelve triangles has surface to dent.
		int32_t Resolution = 2;
		SoftBodyPreview PreviewMode = SoftBodyPreview::Deformed;
		bool Enabled = true;
		bool CollideWithParts = true;
		bool KeepVolume = true;
		// Draw every particle as a sphere of Thickness (see ClothGroup).
		bool ShowParticles = false;
		uint8_t Reserved[3] = {};
		// As SoftBody's.
		float ShapeMatching = 0.0f;
	};

	// Makes its parent part's mesh cloth: a garment, a flag, a sheet of any
	// shape, not only a lattice's grid. Its vertices hang free under gravity
	// and wind except where a ClothPin child holds them to the part, which
	// carries them as the part moves, poses or is skinned. Drawn like a
	// MeshSoftBody: in place on an EditableMesh, otherwise as a split copy.
	struct MeshCloth {
		// A part whose mesh surface, as it stands (posed, skinned), the cloth
		// stays outside of by Thickness: the body under a garment. Null for
		// none; parts' collision shapes still push it either way.
		ecs::Entity Body = ecs::NULL_ENTITY;
		core::Vector3 Gravity{0.0f, -196.2f, 0.0f};
		core::Vector3 Wind;
		// How far a vertex settles toward still air per second, by drag.
		float WindDrag = 0.0f;
		// 0 barely stretches, 1 stretches like elastic.
		float Elasticity = 0.1f;
		// 0 folds like silk, 1 barely folds.
		float Rigidity = 0.2f;
		// Velocity kept per second.
		float Damping = 0.98f;
		float Mass = 1.0f;
		float Thickness = 0.05f;
		float Friction = 0.3f;
		// Stretch past which an edge tears; 0 never tears.
		float TearStretch = 0.0f;
		// Substeps each 1/60 s, 1 to 64: a 30 Hz tick takes twice as many.
		int32_t Substeps = 4;
		int32_t Iterations = 2;
		// Times each triangle is split in four for a copied mesh, 0 to 4.
		int32_t Resolution = 0;
		bool Enabled = true;
		bool CollideWithParts = true;
		// Keep the cloth from passing through itself.
		bool SelfCollision = false;
		// Draw every particle as a sphere of Thickness (see ClothGroup).
		bool ShowParticles = false;
		ClothCollisionMode CollisionMode = ClothCollisionMode::Point;
		// See ClothGroup; with VBD, SelfCollision keeps faces and edges apart.
		ClothSolver Solver = ClothSolver::XPBD;
		// Push back the unanchored parts it meets (see ClothGroup).
		bool PushParts = false;
		uint8_t Reserved[1] = {};
		// Where the Body's regions come from, for cloth caught in a fold of
		// it (a hip crease): the fourth component of that attribute channel
		// (0 to 3), or -1 for the bone that moves each vertex most.
		int32_t RegionAttribute = -1;
	};

	// Holds the vertices of its MeshCloth's mesh inside a sphere to the part,
	// so they follow it. A pin under a MeshCloth.
	struct ClothPin {
		// In the part's frame.
		core::Vector3 Center;
		float Radius = 1.0f;
		// 1 holds them exactly; less pulls them that fraction of the way each
		// substep, a looser attachment.
		float Strength = 1.0f;
	};

	// Soft tissue on its parent part (a skinned body most often): the surface
	// follows the part, its pose and its bones closely, except in the regions
	// its SoftTissueRegion children mark, which lag and jiggle as lumps that
	// keep their own shape. Deforms an EditableMesh in place.
	struct SoftTissue {
		core::Vector3 Gravity{0.0f, -196.2f, 0.0f};
		// How firmly the surface outside the regions follows the part, 0 to 1.
		float Recovery = 0.8f;
		// 0 lets edges stretch, 1 holds them.
		float Stiffness = 0.4f;
		// Velocity kept per second; lower settles the jiggle sooner.
		float Damping = 0.85f;
		float Mass = 1.0f;
		float Thickness = 0.02f;
		float Friction = 0.4f;
		// Substeps each 1/60 s, 1 to 64: a 30 Hz tick takes twice as many.
		int32_t Substeps = 4;
		int32_t Iterations = 2;
		bool Enabled = true;
		bool CollideWithParts = false;
		// Draw every particle as a sphere of Thickness (see ClothGroup).
		bool ShowParticles = false;
		uint8_t Reserved[1] = {};
		// How much free motion its regions keep, 0 to 1: a garment holding
		// them (a sports bra about 0.2, a loose shirt 0.8) lowers it.
		float Support = 1.0f;
	};

	// A jiggling region of its SoftTissue's part: a sphere in the part's
	// frame whose vertices follow the part loosely and keep their shape as
	// one lump.
	//
	// With Resolution, the region is a lattice of that many cells across its
	// sphere's box (cells holding surface kept), its vertices embedded in the
	// cells, each 2 x 2 x 2 block a lump that turns and squashes as one; only
	// the lattice is simulated, and vertices outside every region follow the
	// part exactly.
	struct SoftTissueRegion {
		// The bone whose frame the region moves with and is shaped in
		// (Anisotropy, rest offsets, inertia); null for the part.
		ecs::Entity Bone = ecs::NULL_ENTITY;
		// In the part's frame.
		core::Vector3 Center;
		float Radius = 1.0f;
		// How much looser than the surface around it the region follows the
		// part, 0 to 1, fading to nothing at the edge.
		float Softness = 0.8f;
		// How strongly the region keeps its own shape as it lags, 0 to 1.
		float Jiggle = 0.5f;
		// How much free motion is kept along the bone's X, Y and Z, 0 to 1.
		core::Vector3 Anisotropy{1.0f, 1.0f, 1.0f};
		// How firmly the region keeps its total volume, 0 to 1, so a press
		// bulges round it instead of flattening it.
		float Volume = 0.0f;
		// How much a lump squashes and bulges rather than only turning, 0 to 1.
		float Squash = 0.0f;
		// Cells across the lattice, 4 to 12; 0 simulates every vertex.
		int32_t Resolution = 0;
	};

	// The SoftBodyLayer row: a sphere of its SoftBody's Mesh that gives way or creases more.
	struct SoftBodyLayer {
		// In the Mesh's frame.
		core::Vector3 Center;
		float Radius = 1.0f;
		// 0 changes nothing; 1 lets the region give way entirely.
		float Softness = 0.5f;
		// 0 changes nothing; 1 lets the region fold sharply.
		float Crease = 0.0f;
	};

	const core::Name &SoftBodyPreviewEnum();

	ecs::ClassId SoftBodyClass();
	ecs::ClassId MeshSoftBodyClass();
	ecs::ClassId MeshClothClass();
	ecs::ClassId SoftTissueClass();
	ecs::ClassId SoftTissueRegionClass();
	ecs::ClassId ClothPinClass();
	ecs::ClassId SoftBodyLayerClass();

	void RegisterSoftBodyComponents();
	void RegisterSoftBodyClasses(ecs::ClassId instance);
}
