#pragma once

// The shapes a mesh can move toward, for code that has no renderer.
//
// An `EditableMesh` made in a world carries its own in a `MorphTargets` row
// beside it; a mesh loaded from content keeps them in its `MeshSource`. Either
// way a target is the vertices it moves and by how much, and the mesh's own
// vertices already hold the shape at the target's default weight.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/scene/characters/Faces.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::scene {

	// How one vertex moves when its target is fully on.
	struct MorphVertex {
		uint32_t Vertex = 0;
		core::Vector3 Position;
		core::Vector3 Normal;

		bool operator==(const MorphVertex &) const = default;
	};

	// One target: the vertices it moves and how far.
	struct MorphShape {
		core::Name Name;
		// The weight the mesh's own vertices already hold it at.
		float DefaultWeight = 0.0f;
		// In vertex order, each vertex once.
		std::vector<MorphVertex> Vertices;
	};

	// The targets of an `EditableMesh`. They follow its vertices by number, so
	// one naming a vertex the mesh no longer has moves nothing there.
	struct MorphTargets {
		static constexpr size_t MAXIMUM_TARGETS = 256;
		static constexpr size_t MAXIMUM_VERTICES = 1u << 21u;

		std::vector<MorphShape> Shapes;
	};

	// Gives an `EditableMesh` a target, or takes it away when `vertices` is
	// empty, and moves the mesh's revision so every reader builds it again.
	// @return `false` for something that is not an `EditableMesh`, an invalid
	//         name, a vertex it does not have or too many of either.
	bool SetMorphShape(
		ecs::Store &store, ecs::Entity mesh, core::Name name, std::span<const MorphVertex> vertices
	);

	// The targets of what a part draws, or of an `EditableMesh` itself. Empty
	// when it has none or its content is not here.
	std::span<const MorphShape> MorphShapesOf(const ecs::Store &store, ecs::Entity part);

	// The weights a part shows: this frame's on a machine that draws, and the
	// authored ones elsewhere.
	std::span<const MorphWeight> ShownMorphWeights(const ecs::Store &store, ecs::Entity part);

	void RegisterMorphTargetComponents();
}
