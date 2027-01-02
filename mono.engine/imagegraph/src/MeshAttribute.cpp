#include "MeshTile.hpp"
#include "Properties.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/imagegraph/Document.hpp>

#include <algorithm>
#include <cmath>

namespace engine::imagegraph {
	namespace {
		bool Refuse(Diagnostic &diagnostic, std::string_view message) {
			diagnostic = {{}, std::string(message)};
			return false;
		}
	}

	// Covered pixels take their triangle's barycentric value; later triangles overwrite.
	bool RasteriseMeshAttribute(
		const MeshAttribute &node,
		const MeshAttributeData &mesh,
		std::vector<float> &out,
		Diagnostic &diagnostic
	) {
		ENGINE_PROFILE_CAT("imagegraph mesh attribute rasterize", core::ProfileCategory::Images);
		const std::string failure = detail::Validate(node);
		if (!failure.empty()) return Refuse(diagnostic, failure);
		if (mesh.Indices.size() % 3 != 0) return Refuse(diagnostic, "mesh triangle list is incomplete");
		if (mesh.Values.empty())
			return Refuse(diagnostic, "mesh has no values in the selected attribute channel");
		const size_t vertices = std::min(mesh.UVs.size(), mesh.Values.size());
		if (std::any_of(mesh.Indices.begin(), mesh.Indices.end(), [&](uint32_t index) {
				return index >= vertices;
			}))
			return Refuse(diagnostic, "mesh index exceeds its vertex streams");
		const uint32_t width = node.Width, height = node.Height;
		const size_t pixels = size_t(width) * height;
		std::array<size_t, 3> components{};
		const size_t count = node.Components.size();
		for (size_t index = 0; index < count; ++index)
			components[index] = std::string_view("xyzw").find(node.Components[index]);
		const double range = node.Maximum - node.Minimum;
		std::vector<float> rgba(pixels * 4, 0.0f);
		const bool walked = detail::CoverTile(
			{width, height, node.TileU, node.TileV},
			mesh,
			[&](size_t index, size_t triangle, const std::array<double, 3> &weights) {
				float *pixel = &rgba[index * 4];
				std::array<double, 3> values{};
				for (size_t component = 0; component < count; ++component) {
					double value = 0;
					for (size_t corner = 0; corner < 3; ++corner)
						value += weights[corner] *
								 mesh.Values[mesh.Indices[triangle + corner]][components[component]];
					values[component] = std::clamp((value - node.Minimum) / range, 0.0, 1.0);
				}
				for (size_t channel = 0; channel < 3; ++channel)
					pixel[channel] = static_cast<float>(count == 1 ? values[0] : values[channel]);
				pixel[3] = 1.0f;
			}
		);
		if (!walked) return Refuse(diagnostic, "mesh rasterization work budget exceeded");
		detail::DilateTile(width, height, node.Padding, rgba);
		out = std::move(rgba);
		diagnostic = {};
		return true;
	}
}
