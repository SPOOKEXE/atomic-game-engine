// See `TissueLattice.hpp`.

#include "TissueLattice.hpp"

#include <engine/deform/Lattice.hpp>

#include <algorithm>
#include <cmath>
#include <map>

namespace engine::deform::detail {

	namespace {
		float TissueLength(const Vector3 &v) {
			return std::sqrt(v.MagnitudeSquared());
		}

		// The five tetrahedra of a cube's corners (0 to 7, bit 0 x, bit 1 y,
		// bit 2 z). Only their sum is held, so neighbouring cells need not
		// split the same way.
		constexpr std::array<std::array<int, 4>, 5> TETS{
			{{0, 1, 2, 4}, {1, 3, 2, 7}, {1, 2, 4, 7}, {1, 4, 5, 7}, {2, 4, 7, 6}}
		};
	}

	void BuildTissueLattice(
		ParticleSystem &system,
		TissueLattice &lattice,
		std::span<const Vector3> rest,
		std::span<const TissueRegionInput> regions,
		float mass,
		float stiffness,
		float recovery
	) {
		system = ParticleSystem();
		lattice = TissueLattice();
		lattice.Embeds.assign(rest.size(), TissueEmbed{});
		std::vector<std::vector<std::array<uint32_t, 8>>> cellsOf(regions.size());
		const float stretch = StretchCompliance(1.0f - std::clamp(stiffness, 0.0f, 1.0f));
		for (size_t r = 0; r < regions.size(); ++r) {
			const TissueRegionInput &input = regions[r];
			TissueRegion region;
			region.Strength =
				std::clamp(recovery, 0.0f, 1.0f) * (1.0f - std::clamp(input.Softness, 0.0f, 1.0f));
			region.Anisotropy = input.Anisotropy;
			const int n = std::clamp(input.Resolution > 0 ? input.Resolution : 6, 2, 16);
			const float cell = input.Radius * 2.0f / float(n);
			const Vector3 low = input.Centre - Vector3(input.Radius, input.Radius, input.Radius);
			// Cells that hold a vertex inside the sphere.
			std::vector<uint8_t> kept(size_t(n * n * n), 0);
			auto cellOf = [&](const Vector3 &p, int c[3]) {
				const Vector3 local = (p - low) / cell;
				c[0] = std::clamp(int(std::floor(local.X)), 0, n - 1);
				c[1] = std::clamp(int(std::floor(local.Y)), 0, n - 1);
				c[2] = std::clamp(int(std::floor(local.Z)), 0, n - 1);
			};
			for (const Vector3 &p : rest) {
				if (TissueLength(p - input.Centre) >= input.Radius) continue;
				int c[3];
				cellOf(p, c);
				kept[size_t((c[2] * n + c[1]) * n + c[0])] = 1;
			}
			// A node per corner of a kept cell.
			std::map<int, uint32_t> nodeAt;
			auto node = [&](int x, int y, int z) {
				const int key = (z * (n + 1) + y) * (n + 1) + x;
				const auto found = nodeAt.find(key);
				if (found != nodeAt.end()) return found->second;
				const Vector3 at = low + Vector3(float(x), float(y), float(z)) * cell;
				const uint32_t p = system.AddParticle(at, 1.0f);
				nodeAt.emplace(key, p);
				region.Nodes.push_back(p);
				region.Local.push_back(input.Frame.PointToObjectSpace(at));
				return p;
			};
			std::vector<std::array<uint32_t, 8>> cells;
			for (int z = 0; z < n; ++z)
				for (int y = 0; y < n; ++y)
					for (int x = 0; x < n; ++x) {
						if (!kept[size_t((z * n + y) * n + x)]) continue;
						std::array<uint32_t, 8> corners{};
						for (int k = 0; k < 8; ++k)
							corners[size_t(k)] = node(x + (k & 1), y + ((k >> 1) & 1), z + ((k >> 2) & 1));
						cells.push_back(corners);
					}
			// Embed each vertex inside the sphere in its cell, blending out
			// over the outer third of the radius.
			for (size_t v = 0; v < rest.size(); ++v) {
				const float distance = TissueLength(rest[v] - input.Centre);
				if (distance >= input.Radius) continue;
				const float blend = std::clamp((1.0f - distance / input.Radius) * 3.0f, 0.0f, 1.0f);
				if (blend <= lattice.Embeds[v].Blend) continue;
				int c[3];
				cellOf(rest[v], c);
				const Vector3 f = (rest[v] - low) / cell - Vector3(float(c[0]), float(c[1]), float(c[2]));
				TissueEmbed embed;
				embed.Blend = blend;
				for (int k = 0; k < 8; ++k) {
					embed.Nodes[size_t(k)] =
						node(c[0] + (k & 1), c[1] + ((k >> 1) & 1), c[2] + ((k >> 2) & 1));
					embed.Weights[size_t(k)] = ((k & 1) ? f.X : 1.0f - f.X) *
											   (((k >> 1) & 1) ? f.Y : 1.0f - f.Y) *
											   (((k >> 2) & 1) ? f.Z : 1.0f - f.Z);
				}
				lattice.Embeds[v] = embed;
			}
			cellsOf[r] = std::move(cells);
			lattice.Regions.push_back(std::move(region));
		}

		const float inverseMass = float(std::max<size_t>(system.Count(), 1)) / std::max(mass, 1e-6f);
		std::fill(system.InverseMasses.begin(), system.InverseMasses.end(), inverseMass);
		for (size_t r = 0; r < regions.size(); ++r) {
			const TissueRegionInput &input = regions[r];
			std::map<std::pair<uint32_t, uint32_t>, uint8_t> linked;
			VolumeGroup volume;
			for (const auto &corners : cellsOf[r]) {
				// Cell edges and face diagonals.
				static constexpr int PAIRS[][2] = {
					{0, 1},
					{2, 3},
					{4, 5},
					{6, 7},
					{0, 2},
					{1, 3},
					{4, 6},
					{5, 7},
					{0, 4},
					{1, 5},
					{2, 6},
					{3, 7},
					{0, 3},
					{4, 7},
					{0, 5},
					{2, 7},
					{0, 6},
					{1, 7}
				};
				for (const auto &pair : PAIRS) {
					const uint32_t a = corners[size_t(pair[0])], b = corners[size_t(pair[1])];
					if (linked.emplace(std::pair(std::min(a, b), std::max(a, b)), 1).second)
						system.Connect(a, b, stretch, LinkKind::Stretch);
				}
				// Each cell a turning lump.
				Cluster cluster;
				Vector3 centre;
				for (const uint32_t p : corners)
					centre = centre + system.Positions[p];
				centre = centre / 8.0f;
				for (const uint32_t p : corners) {
					cluster.Members.push_back(p);
					cluster.Shape.push_back(system.Positions[p] - centre);
				}
				cluster.Share = std::clamp(input.Jiggle, 0.0f, 1.0f);
				cluster.Rotate = true;
				cluster.Squash = std::clamp(input.Squash, 0.0f, 1.0f);
				system.Clusters.push_back(std::move(cluster));
				// Its volume, for the region's sum.
				for (const auto &tet : TETS) {
					std::array<uint32_t, 4> t{
						corners[size_t(tet[0])],
						corners[size_t(tet[1])],
						corners[size_t(tet[2])],
						corners[size_t(tet[3])]
					};
					const float six = (system.Positions[t[1]] - system.Positions[t[0]])
										  .Cross(system.Positions[t[2]] - system.Positions[t[0]])
										  .Dot(system.Positions[t[3]] - system.Positions[t[0]]);
					if (six < 0.0f) std::swap(t[1], t[2]);
					volume.Tets.push_back(t);
					volume.Rest += std::abs(six) / 6.0f;
				}
			}
			if (input.Volume > 0.0f && !volume.Tets.empty()) {
				const float give = 1.0f - std::clamp(input.Volume, 0.0f, 1.0f);
				volume.Compliance = give * give * 1e-1f;
				system.VolumeGroups.push_back(std::move(volume));
			}
		}
		lattice.Targets = system.Positions;
		lattice.Places = system.Positions;
	}

	void AnchorTissueLattice(
		ParticleSystem &system,
		TissueLattice &lattice,
		std::span<const TissueRegionInput> regions,
		const Vector3 &gravity
	) {
		system.Anchors.clear();
		lattice.Targets.resize(system.Count());
		lattice.Places.resize(system.Count());
		for (size_t r = 0; r < lattice.Regions.size() && r < regions.size(); ++r) {
			TissueRegion &region = lattice.Regions[r];
			const CFrame &frame = regions[r].Frame;
			// Rest offsets blended by gravity's direction in the region's frame.
			std::vector<float> weights(region.Offsets.size(), 0.0f);
			float total = 0.0f;
			const Vector3 down =
				gravity.MagnitudeSquared() > 0.0f ? frame.VectorToObjectSpace(gravity).Unit() : Vector3();
			for (size_t k = 0; k < region.Offsets.size(); ++k) {
				const float along = std::max(0.0f, down.Dot(region.Offsets[k].first));
				weights[k] = along * along;
				total += weights[k];
			}
			const bool known = region.LastTargets.size() == region.Nodes.size();
			region.LastTargets.resize(region.Nodes.size());
			for (size_t i = 0; i < region.Nodes.size(); ++i) {
				Vector3 local = region.Local[i];
				if (total > 0.0f)
					for (size_t k = 0; k < region.Offsets.size(); ++k)
						if (i < region.Offsets[k].second.size())
							local = local + region.Offsets[k].second[i] * (weights[k] / total);
				const Vector3 target = frame.PointToWorldSpace(local);
				Anchor anchor{region.Nodes[i], target, region.Strength, std::nullopt};
				if (known) anchor.From = region.LastTargets[i];
				region.LastTargets[i] = target;
				lattice.Targets[region.Nodes[i]] = target;
				lattice.Places[region.Nodes[i]] = frame.PointToWorldSpace(region.Local[i]);
				system.Anchors.push_back(anchor);
			}
		}
	}

	void ShapeTissueMotion(
		ParticleSystem &system,
		const TissueLattice &lattice,
		std::span<const TissueRegionInput> regions,
		float support
	) {
		const float keep = std::clamp(support, 0.0f, 1.0f);
		for (size_t r = 0; r < lattice.Regions.size() && r < regions.size(); ++r) {
			const TissueRegion &region = lattice.Regions[r];
			const CFrame &frame = regions[r].Frame;
			const Vector3 scale(
				std::clamp(region.Anisotropy.X, 0.0f, 1.0f) * keep,
				std::clamp(region.Anisotropy.Y, 0.0f, 1.0f) * keep,
				std::clamp(region.Anisotropy.Z, 0.0f, 1.0f) * keep
			);
			if (scale == Vector3(1, 1, 1)) continue;
			for (const uint32_t p : region.Nodes) {
				const Vector3 target = lattice.Targets[p];
				const Vector3 free = frame.VectorToObjectSpace(system.Positions[p] - target);
				const Vector3 kept(free.X * scale.X, free.Y * scale.Y, free.Z * scale.Z);
				system.Positions[p] = target + frame.VectorToWorldSpace(kept);
			}
		}
	}

	void EmbedTissue(
		const ParticleSystem &system,
		const TissueLattice &lattice,
		std::span<const Vector3> posed,
		std::vector<Vector3> &out
	) {
		out.assign(posed.begin(), posed.end());
		for (size_t v = 0; v < out.size() && v < lattice.Embeds.size(); ++v) {
			const TissueEmbed &embed = lattice.Embeds[v];
			if (embed.Blend <= 0.0f) continue;
			Vector3 give;
			for (size_t k = 0; k < 8; ++k) {
				const uint32_t p = embed.Nodes[k];
				give = give + (system.Positions[p] - lattice.Places[p]) * embed.Weights[k];
			}
			out[v] = out[v] + give * embed.Blend;
		}
	}
}
