#include "MeshTile.hpp"
#include "Properties.hpp"
#include "Surface.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/TriangleTree.hpp>
#include <engine/imagegraph/Document.hpp>

#include <cmath>
#include <cstring>
#include <map>
#include <numbers>
#include <numeric>

namespace engine::imagegraph {
	namespace {
		using detail::Dot;
		using detail::Unit;
		using detail::Vector;

		bool RefuseMap(Diagnostic &diagnostic, std::string_view message) {
			diagnostic = {{}, std::string(message)};
			return false;
		}
		Vector Widen(const std::array<float, 3> &value) {
			return {value[0], value[1], value[2]};
		}
		Vector Minus(const Vector &a, const Vector &b) {
			return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
		}
		Vector Cross(const Vector &a, const Vector &b) {
			return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
		}

		// The mesh with vertices at one place joined, so UV seams and hard edges do not split
		// the surface that curvature and pieces are read from. One corner worked out along two
		// edges differs in its last bits, so one place is a millionth of the largest coordinate.
		struct Welded {
			// First vertex at each vertex's position.
			std::vector<uint32_t> Of;

			explicit Welded(const MeshAttributeData &mesh) : Of(mesh.Positions.size()) {
				double reach = 0;
				for (const auto &position : mesh.Positions)
					for (const float axis : position)
						if (std::isfinite(axis)) reach = std::max(reach, std::abs(double(axis)));
				const double same = std::max(reach * 1e-6, 1e-30), cell = same * 4;
				using Cell = std::array<int64_t, 3>;
				std::map<Cell, std::vector<uint32_t>> seen;
				for (uint32_t vertex = 0; vertex < Of.size(); ++vertex) {
					Vector at = Widen(mesh.Positions[vertex]);
					for (double &axis : at)
						if (!std::isfinite(axis)) axis = 0;
					Cell low{}, high{};
					for (size_t axis = 0; axis < 3; ++axis) {
						low[axis] = int64_t(std::floor((at[axis] - same) / cell));
						high[axis] = int64_t(std::floor((at[axis] + same) / cell));
					}
					Of[vertex] = vertex;
					const auto search = [&] {
						for (int64_t x = low[0]; x <= high[0]; ++x)
							for (int64_t y = low[1]; y <= high[1]; ++y)
								for (int64_t z = low[2]; z <= high[2]; ++z) {
									const auto found = seen.find({x, y, z});
									if (found == seen.end()) continue;
									for (const uint32_t other : found->second) {
										const Vector apart = Minus(at, Widen(mesh.Positions[other]));
										if (Dot(apart, apart) > same * same) continue;
										Of[vertex] = other;
										return;
									}
								}
					};
					search();
					if (Of[vertex] != vertex) continue;
					Cell own{};
					for (size_t axis = 0; axis < 3; ++axis)
						own[axis] = int64_t(std::floor(at[axis] / cell));
					seen[own].push_back(vertex);
				}
			}
		};

		// Area-weighted normals of the welded surface, stored at each group's first vertex.
		std::vector<Vector> SmoothNormals(const MeshAttributeData &mesh, const Welded &welded) {
			std::vector<Vector> normals(mesh.Positions.size(), Vector{});
			for (size_t triangle = 0; triangle < mesh.Indices.size(); triangle += 3) {
				const Vector a = Widen(mesh.Positions[mesh.Indices[triangle]]);
				const Vector face = Cross(
					Minus(Widen(mesh.Positions[mesh.Indices[triangle + 1]]), a),
					Minus(Widen(mesh.Positions[mesh.Indices[triangle + 2]]), a)
				);
				for (size_t corner = 0; corner < 3; ++corner)
					for (size_t axis = 0; axis < 3; ++axis)
						normals[welded.Of[mesh.Indices[triangle + corner]]][axis] += face[axis];
			}
			for (auto &normal : normals)
				normal = Unit(normal);
			return normals;
		}

		// Mean bend along the edges at each welded vertex, in inverse mesh units: how far the
		// normal turns outwards for each unit walked.
		std::vector<double>
		Curvatures(const MeshAttributeData &mesh, const Welded &welded, const std::vector<Vector> &normals) {
			std::vector<double> sums(mesh.Positions.size()), weights(mesh.Positions.size());
			for (size_t triangle = 0; triangle < mesh.Indices.size(); triangle += 3)
				for (size_t corner = 0; corner < 3; ++corner) {
					const uint32_t a = welded.Of[mesh.Indices[triangle + corner]];
					const uint32_t b = welded.Of[mesh.Indices[triangle + (corner + 1) % 3]];
					const Vector along = Minus(Widen(mesh.Positions[b]), Widen(mesh.Positions[a]));
					const double square = Dot(along, along);
					if (!(square > 0)) continue;
					const double bend = Dot(Minus(normals[b], normals[a]), along) / square;
					const double length = std::sqrt(square);
					for (const uint32_t vertex : {a, b}) {
						sums[vertex] += bend * length;
						weights[vertex] += length;
					}
				}
			for (size_t vertex = 0; vertex < sums.size(); ++vertex)
				if (weights[vertex] > 0) sums[vertex] /= weights[vertex];
			return sums;
		}

		// A colour for each welded vertex, one per connected piece, numbered by first triangle.
		std::vector<Vector> PieceColours(const MeshAttributeData &mesh, const Welded &welded) {
			std::vector<uint32_t> parent(mesh.Positions.size());
			std::iota(parent.begin(), parent.end(), 0u);
			const auto root = [&](uint32_t vertex) {
				while (parent[vertex] != vertex)
					vertex = parent[vertex] = parent[parent[vertex]];
				return vertex;
			};
			for (size_t triangle = 0; triangle < mesh.Indices.size(); triangle += 3)
				for (size_t corner = 1; corner < 3; ++corner)
					parent[root(welded.Of[mesh.Indices[triangle + corner]])] =
						root(welded.Of[mesh.Indices[triangle]]);
			std::vector<Vector> colours(mesh.Positions.size(), Vector{});
			std::map<uint32_t, uint32_t> pieces;
			for (const uint32_t index : mesh.Indices) {
				const uint32_t vertex = welded.Of[index];
				const uint32_t piece =
					pieces.try_emplace(root(vertex), uint32_t(pieces.size())).first->second;
				// Hues a golden step apart stay far from their neighbours; whole bytes survive
				// eight-bit storage unchanged.
				const double hue = std::fmod(piece * 0.6180339887498949, 1.0) * 6;
				const double level = piece % 2 == 0 ? 1.0 : 0.7;
				for (size_t channel = 0; channel < 3; ++channel) {
					const double phase = std::fmod(hue + 6 - 2.0 * double(channel), 6.0);
					const double rise = std::clamp(std::abs(phase - 3) - 1, 0.0, 1.0);
					colours[vertex][channel] = std::round(level * rise * 255) / 255;
				}
			}
			return colours;
		}

		core::Vector3 Narrow(const Vector &v) {
			return {float(v[0]), float(v[1]), float(v[2])};
		}
	}

	MeshAttribute MeshRequest(const MeshMap &node) {
		MeshAttribute request;
		request.Width = node.Width;
		request.Height = node.Height;
		request.Mesh = node.Mesh;
		return request;
	}

	bool RasteriseMeshMap(
		const MeshMap &node, const MeshAttributeData &mesh, std::vector<float> &out, Diagnostic &diagnostic
	) {
		ENGINE_PROFILE_CAT("imagegraph mesh map bake", core::ProfileCategory::Images);
		ENGINE_DELTA("imagegraph.meshes.map.bake");
		const std::string failure = detail::Validate(node);
		if (!failure.empty()) return RefuseMap(diagnostic, failure);
		if (mesh.Indices.size() % 3 != 0) return RefuseMap(diagnostic, "mesh triangle list is incomplete");
		const size_t vertices = std::min(mesh.UVs.size(), mesh.Positions.size());
		if (std::any_of(mesh.Indices.begin(), mesh.Indices.end(), [&](uint32_t index) {
				return index >= vertices;
			}))
			return RefuseMap(diagnostic, "mesh index exceeds its vertex streams");

		// The triangle over each pixel is settled first, so rays are cast once a pixel however
		// many triangles share its UV.
		struct Texel {
			uint32_t Triangle = UINT32_MAX;
			float Second = 0;
			float Third = 0;
		};
		const size_t pixels = size_t(node.Width) * node.Height;
		std::vector<Texel> texels(pixels);
		if (!detail::CoverTile(
				{node.Width, node.Height, node.TileU, node.TileV},
				mesh,
				[&](size_t index, size_t triangle, const std::array<double, 3> &weights) {
					texels[index] = {uint32_t(triangle), float(weights[1]), float(weights[2])};
				}
			))
			return RefuseMap(diagnostic, "mesh rasterization work budget exceeded");
		const auto covered = uint64_t(std::count_if(texels.begin(), texels.end(), [](const Texel &texel) {
			return texel.Triangle != UINT32_MAX;
		}));

		const bool casts = node.Map == MeshMapKind::Occlusion || node.Map == MeshMapKind::Visible;
		const uint64_t rays = covered * (node.Map == MeshMapKind::Occlusion ? node.Samples : 1);
		if (casts && rays > Limits::MaximumMeshRays)
			return RefuseMap(diagnostic, "mesh map ray budget exceeded; use fewer samples or pixels");

		const bool given = mesh.Normals.size() >= vertices && !mesh.Normals.empty();
		const bool welds = node.Map == MeshMapKind::Curvature || node.Map == MeshMapKind::Id ||
						   (!given && node.Map != MeshMapKind::Position);
		std::vector<Vector> normals, colours;
		std::vector<double> bends;
		std::vector<uint32_t> joined;
		if (welds) {
			const Welded welded(mesh);
			if (node.Map == MeshMapKind::Id)
				colours = PieceColours(mesh, welded);
			else
				normals = SmoothNormals(mesh, welded);
			if (node.Map == MeshMapKind::Curvature) bends = Curvatures(mesh, welded, normals);
			joined = welded.Of;
		}
		const auto normalOf = [&](uint32_t vertex) {
			return given ? Widen(mesh.Normals[vertex]) : normals[joined[vertex]];
		};

		std::vector<std::byte> tree;
		double skin = 0;
		if (casts && !mesh.Indices.empty()) {
			std::vector<std::byte> positions(mesh.Positions.size() * 12), triangles(mesh.Indices.size() * 4);
			std::memcpy(positions.data(), mesh.Positions.data(), positions.size());
			std::memcpy(triangles.data(), mesh.Indices.data(), triangles.size());
			auto built = core::math::tree::Build(positions, triangles, uint32_t(mesh.Indices.size() / 3));
			if (!built) return RefuseMap(diagnostic, "mesh triangles cannot be searched");
			tree = std::move(*built);
			Vector low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
			for (const uint32_t index : mesh.Indices)
				for (size_t axis = 0; axis < 3; ++axis) {
					low[axis] = std::min(low[axis], double(mesh.Positions[index][axis]));
					high[axis] = std::max(high[axis], double(mesh.Positions[index][axis]));
				}
			// Rays start this far off the surface, so they miss the triangle they leave.
			const Vector size = Minus(high, low);
			skin = std::sqrt(Dot(size, size)) * 1e-4;
		}

		const double range = node.Maximum - node.Minimum;
		const auto spread = [&](double value) {
			return std::clamp((value - node.Minimum) / range, 0.0, 1.0);
		};
		std::vector<float> rgba(pixels * 4, 0.0f);
		for (size_t index = 0; index < pixels; ++index) {
			const Texel &texel = texels[index];
			if (texel.Triangle == UINT32_MAX) continue;
			const std::array<uint32_t, 3> corners{
				mesh.Indices[texel.Triangle],
				mesh.Indices[texel.Triangle + 1],
				mesh.Indices[texel.Triangle + 2]
			};
			const std::array<double, 3> weights{
				1 - double(texel.Second) - texel.Third, texel.Second, texel.Third
			};
			const auto mix = [&](const auto &read) {
				Vector sum{};
				for (size_t corner = 0; corner < 3; ++corner) {
					const Vector value = read(corners[corner]);
					for (size_t axis = 0; axis < 3; ++axis)
						sum[axis] += weights[corner] * value[axis];
				}
				return sum;
			};
			const auto position = [&](uint32_t vertex) { return Widen(mesh.Positions[vertex]); };
			Vector value{};
			switch (node.Map) {
			case MeshMapKind::Position:
				value = mix(position);
				for (double &axis : value)
					axis = spread(axis);
				break;
			case MeshMapKind::Normal:
				value = Unit(mix(normalOf));
				for (double &axis : value)
					axis = axis * 0.5 + 0.5;
				break;
			case MeshMapKind::Curvature:
				value.fill(spread(mix([&](uint32_t vertex) {
					return Vector{bends[joined[vertex]], 0, 0};
				})[0]));
				break;
			case MeshMapKind::Id:
				value = colours[joined[corners[0]]];
				break;
			case MeshMapKind::Occlusion:
			case MeshMapKind::Visible: {
				const Vector at = mix(position), normal = Unit(mix(normalOf));
				Vector face = Unit(Cross(
					Minus(position(corners[1]), position(corners[0])),
					Minus(position(corners[2]), position(corners[0]))
				));
				// The normals say which side is out, whichever way the triangle winds.
				if (Dot(face, normal) < 0) face = {-face[0], -face[1], -face[2]};
				const Vector origin{at[0] + face[0] * skin, at[1] + face[1] * skin, at[2] + face[2] * skin};
				if (node.Map == MeshMapKind::Visible) {
					const Vector away = Minus({node.EyeX, node.EyeY, node.EyeZ}, origin);
					const double length = std::sqrt(Dot(away, away));
					const Vector towards = Unit(away);
					const bool seen =
						Dot(face, away) > 0 &&
						!core::math::tree::Cast(tree, Narrow(origin), Narrow(towards), float(length), true);
					value.fill(seen ? 1.0 : 0.0);
					break;
				}
				const Vector side =
					Unit(Cross(std::abs(normal[2]) < 0.9 ? Vector{0, 0, 1} : Vector{1, 0, 0}, normal));
				const Vector other = Cross(normal, side);
				const double reach = node.Distance > 0 ? node.Distance : 1e30;
				uint32_t open = 0, cast = 0;
				for (uint32_t sample = 0; sample < node.Samples; ++sample) {
					// Hammersley points spread by the cosine of the angle to the normal.
					uint32_t bits = sample;
					bits = (bits << 16) | (bits >> 16);
					bits = ((bits & 0x55555555u) << 1) | ((bits & 0xAAAAAAAAu) >> 1);
					bits = ((bits & 0x33333333u) << 2) | ((bits & 0xCCCCCCCCu) >> 2);
					bits = ((bits & 0x0F0F0F0Fu) << 4) | ((bits & 0xF0F0F0F0u) >> 4);
					bits = ((bits & 0x00FF00FFu) << 8) | ((bits & 0xFF00FF00u) >> 8);
					const double turn = 2 * std::numbers::pi * bits / 4294967296.0;
					const double square = (sample + 0.5) / node.Samples;
					const double across = std::sqrt(square), up = std::sqrt(1 - square);
					Vector towards{};
					for (size_t axis = 0; axis < 3; ++axis)
						towards[axis] = side[axis] * std::cos(turn) * across +
										other[axis] * std::sin(turn) * across + normal[axis] * up;
					// A smoothed normal can lean a ray into its own flat triangle.
					if (Dot(towards, face) <= 1e-3) continue;
					++cast;
					if (!core::math::tree::Cast(tree, Narrow(origin), Narrow(towards), float(reach), true))
						++open;
				}
				value.fill(cast == 0 ? 1.0 : double(open) / cast);
				break;
			}
			}
			float *pixel = &rgba[index * 4];
			for (size_t channel = 0; channel < 3; ++channel)
				pixel[channel] = static_cast<float>(value[channel]);
			pixel[3] = 1.0f;
		}
		if (casts) core::Metrics::Count("imagegraph.mesh_rays", double(rays));
		// Two pieces' colours mixed would name a third piece.
		detail::DilateTile(node.Width, node.Height, node.Padding, rgba, node.Map != MeshMapKind::Id);
		out = std::move(rgba);
		diagnostic = {};
		return true;
	}
}
