#include "Properties.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/core/math/Raster.hpp>
#include <engine/imagegraph/Document.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine::imagegraph {
	namespace {
		bool RefuseCapsules(Diagnostic &diagnostic, std::string_view message) {
			diagnostic = {{}, std::string(message)};
			return false;
		}
		template <class T> void Append(std::vector<std::byte> &bytes, T value) {
			const size_t at = bytes.size();
			bytes.resize(at + sizeof(T));
			std::memcpy(bytes.data() + at, &value, sizeof(T));
		}
	}

	MeshAttribute MeshRequest(const MeshCapsules &node) {
		MeshAttribute request;
		request.Width = node.Width;
		request.Height = node.Height;
		request.Mesh = node.Mesh;
		request.Attribute = node.ValueAttribute < 0 ? 0 : uint32_t(node.ValueAttribute);
		return request;
	}

	const std::string *MeshReference(const Operation &operation) {
		if (const auto *attribute = std::get_if<MeshAttribute>(&operation)) return &attribute->Mesh;
		if (const auto *capsules = std::get_if<MeshCapsules>(&operation)) return &capsules->Mesh;
		if (const auto *map = std::get_if<MeshMap>(&operation)) return &map->Mesh;
		return nullptr;
	}

	bool MeshReadsValues(const Operation &operation) {
		if (const auto *capsules = std::get_if<MeshCapsules>(&operation))
			return capsules->ValueAttribute >= 0;
		return std::holds_alternative<MeshAttribute>(operation);
	}

	MeshAttribute MeshRequestFor(const Operation &operation) {
		if (const auto *capsules = std::get_if<MeshCapsules>(&operation)) return MeshRequest(*capsules);
		if (const auto *map = std::get_if<MeshMap>(&operation)) return MeshRequest(*map);
		return std::get<MeshAttribute>(operation);
	}

	bool RasteriseMesh(
		const Operation &operation,
		const MeshAttributeData &mesh,
		std::vector<float> &out,
		Diagnostic &diagnostic
	) {
		if (const auto *capsules = std::get_if<MeshCapsules>(&operation))
			return RasteriseMeshCapsules(*capsules, mesh, out, diagnostic);
		if (const auto *map = std::get_if<MeshMap>(&operation))
			return RasteriseMeshMap(*map, mesh, out, diagnostic);
		return RasteriseMeshAttribute(std::get<MeshAttribute>(operation), mesh, out, diagnostic);
	}

	// Packs the resolved mesh as the raster's streams (one UV per vertex, so each
	// corner is its vertex) and the node's rows as f32 capsules and f64 kinds, then
	// rasterizes over the fill the script bake starts from.
	bool RasteriseMeshCapsules(
		const MeshCapsules &node,
		const MeshAttributeData &mesh,
		std::vector<float> &out,
		Diagnostic &diagnostic
	) {
		ENGINE_PROFILE_CAT("imagegraph mesh capsules rasterize", core::ProfileCategory::Images);
		const std::string failure = detail::Validate(node);
		if (!failure.empty()) return RefuseCapsules(diagnostic, failure);
		if (mesh.Indices.size() % 3 != 0)
			return RefuseCapsules(diagnostic, "mesh triangle list is incomplete");
		const bool valued = node.ValueAttribute >= 0;
		if (valued && mesh.Values.empty())
			return RefuseCapsules(diagnostic, "mesh has no values in the selected attribute channel");
		size_t vertices = std::min(mesh.UVs.size(), mesh.Positions.size());
		if (valued) vertices = std::min(vertices, mesh.Values.size());
		if (std::any_of(mesh.Indices.begin(), mesh.Indices.end(), [&](uint32_t index) {
				return index >= vertices;
			}))
			return RefuseCapsules(diagnostic, "mesh index exceeds its vertex streams");

		// The raster visits each in-tile triangle's texel bounds once per near capsule.
		uint64_t work = 0;
		for (size_t triangle = 0; triangle < mesh.Indices.size(); triangle += 3) {
			const auto &first = mesh.UVs[mesh.Indices[triangle]];
			if (std::floor(double(first[0])) != double(node.Tile)) continue;
			double low[2] = {INFINITY, INFINITY}, high[2] = {-INFINITY, -INFINITY};
			for (size_t corner = 0; corner < 3; ++corner) {
				const auto &uv = mesh.UVs[mesh.Indices[triangle + corner]];
				const double x = (double(uv[0]) - node.Tile) * node.Width, y = double(uv[1]) * node.Height;
				low[0] = std::min(low[0], x), high[0] = std::max(high[0], x);
				low[1] = std::min(low[1], y), high[1] = std::max(high[1], y);
			}
			const double w =
				std::clamp(high[0], 0.0, double(node.Width)) - std::clamp(low[0], 0.0, double(node.Width));
			const double h =
				std::clamp(high[1], 0.0, double(node.Height)) - std::clamp(low[1], 0.0, double(node.Height));
			if (!(w >= 0 && h >= 0)) continue;
			work += uint64_t((w + 2) * (h + 2));
			if (work > Limits::MaximumRasterWork)
				return RefuseCapsules(diagnostic, "mesh rasterization work budget exceeded");
		}

		const auto count = uint32_t(vertices);
		std::vector<std::byte> streams;
		streams.reserve(mesh.Indices.size() * 4 + size_t(count) * 24);
		core::math::raster::SurfaceStreams layout;
		layout.Triangles = 0;
		layout.TriangleCount = uint32_t(mesh.Indices.size() / 3);
		for (const uint32_t index : mesh.Indices)
			Append(streams, index);
		layout.CornerVertex = uint32_t(streams.size());
		for (uint32_t vertex = 0; vertex < count; ++vertex)
			Append(streams, vertex);
		layout.CornerUV = uint32_t(streams.size());
		for (uint32_t vertex = 0; vertex < count; ++vertex) {
			Append(streams, mesh.UVs[vertex][0]);
			Append(streams, mesh.UVs[vertex][1]);
		}
		layout.Positions = uint32_t(streams.size());
		for (uint32_t vertex = 0; vertex < count; ++vertex)
			for (size_t axis = 0; axis < 3; ++axis)
				Append(streams, mesh.Positions[vertex][axis]);
		std::vector<std::byte> values;
		values.reserve(size_t(count) * 4);
		for (uint32_t vertex = 0; vertex < count; ++vertex)
			Append(values, valued ? mesh.Values[vertex][0] : 0.0f);
		std::vector<std::byte> capsules, kinds;
		for (const auto &capsule : node.Capsules)
			for (const double number : capsule)
				Append(capsules, float(number));
		for (const auto &kind : node.Kinds)
			for (const double number : kind)
				Append(kinds, number);

		const size_t pixels = size_t(node.Width) * node.Height;
		std::vector<std::byte> rgba(pixels * 4, std::byte{0});
		if (!node.Channels)
			for (size_t pixel = 0; pixel < pixels; ++pixel) {
				rgba[pixel * 4] = std::byte{128};
				rgba[pixel * 4 + 2] = std::byte{128};
			}
		const auto drawn = core::math::raster::Capsules(
			rgba,
			node.Width,
			node.Height,
			uint32_t(node.Tile),
			streams,
			layout,
			values,
			capsules,
			uint32_t(node.Capsules.size()),
			kinds,
			node.Cell,
			node.Channels
		);
		if (!drawn) return RefuseCapsules(diagnostic, "capsule rasterization refused its streams");
		std::vector<float> result(rgba.size());
		for (size_t index = 0; index < rgba.size(); ++index)
			result[index] = float(uint8_t(rgba[index])) / 255.0f;
		out = std::move(result);
		diagnostic = {};
		return true;
	}
}
