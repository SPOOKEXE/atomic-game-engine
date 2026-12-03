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

#include <cstdint>

namespace engine::scene {

	enum class SoftBodyPreview : uint8_t {
		Deformed,
		Rest,
		Both,
	};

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
		uint8_t Reserved[7] = {};
	};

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
	ecs::ClassId SoftBodyLayerClass();

	void RegisterSoftBodyComponents();
	void RegisterSoftBodyClasses(ecs::ClassId instance);
}
