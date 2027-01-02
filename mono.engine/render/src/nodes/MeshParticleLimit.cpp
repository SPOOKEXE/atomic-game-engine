#include "nodes/MeshParticleLimit.hpp"

#include "presentation/ParticleCover.hpp"

#include <algorithm>
#include <numeric>

namespace engine::render {
	MeshParticleCut
	LimitMeshParticles(std::span<MeshParticleShare> shares, uint64_t limit, std::vector<uint32_t> &order) {
		const auto cost = [](const MeshParticleShare &share) -> uint64_t {
			return share.Far ? share.FarTriangles : share.NearTriangles;
		};
		uint64_t total = 0;
		for (const MeshParticleShare &share : shares)
			total += cost(share) * share.Count;
		MeshParticleCut cut;
		if (total <= limit) return cut;

		order.resize(shares.size());
		std::iota(order.begin(), order.end(), 0u);
		// Of two as far away the later one goes first, so they do not take turns.
		std::ranges::sort(order, [&](uint32_t left, uint32_t right) {
			const float a = shares[left].Distance, b = shares[right].Distance;
			return a != b ? a > b : left > right;
		});
		for (const uint32_t index : order) {
			MeshParticleShare &share = shares[index];
			if (share.Far || share.FarTriangles >= share.NearTriangles) continue;
			total -= uint64_t(share.NearTriangles - share.FarTriangles) * share.Count;
			share.Far = true;
			cut.MadeFar += share.Count;
			if (total <= limit) return cut;
		}
		for (const uint32_t index : order) {
			MeshParticleShare &share = shares[index];
			const uint64_t each = cost(share);
			if (each == 0) continue;
			const uint32_t gone =
				uint32_t(std::min<uint64_t>(share.Count, (total - limit + each - 1) / each));
			share.Count -= gone;
			cut.Gone += gone;
			total -= each * gone;
			if (total <= limit) break;
		}
		return cut;
	}

	uint64_t ThinMeshParticles(
		std::span<MeshParticleShare> shares,
		float limit,
		std::vector<float> &screens,
		std::vector<float> &scratch
	) {
		screens.clear();
		for (const MeshParticleShare &share : shares)
			screens.push_back(share.Screens * static_cast<float>(share.Count));
		const float ceiling = CoverCeiling(screens, limit, scratch);
		uint64_t gone = 0;
		for (size_t index = 0; index < shares.size(); index++) {
			shares[index].Gone = ThinnedShare(screens[index], ceiling);
			gone += ThinnedCount(shares[index].Count, shares[index].Gone);
		}
		return gone;
	}
}
