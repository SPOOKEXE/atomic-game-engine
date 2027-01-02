#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/meshes/MeshFit.hpp>

#include <algorithm>

namespace engine::scene {

	MeshFit FitMesh(const core::AABB &box, const core::Vector3 &size) {
		const auto stretch = [](float side, float across) {
			const float half = across * 0.5f;
			side = std::max(side, THINNEST_SIDE);
			return half > 1e-6f ? side * 0.5f / half : side;
		};
		const core::Vector3 across = box.Size();
		return MeshFit{
			box.Centre(),
			{stretch(size.X, across.X), stretch(size.Y, across.Y), stretch(size.Z, across.Z)},
		};
	}

	core::AABB DrawnBoxOf(const EditableMesh &mesh, const EditableMeshFit *fit) {
		if (fit != nullptr) return {fit->Minimum, fit->Maximum};
		core::AABB box{mesh.Positions.front(), mesh.Positions.front()};
		for (const core::Vector3 &position : mesh.Positions)
			box = box.Union({position, position});
		return box;
	}
}
