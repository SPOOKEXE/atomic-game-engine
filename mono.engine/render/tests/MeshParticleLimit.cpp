// Which mesh particles a picture keeps when all of them are too many triangles.

#include "nodes/MeshParticleLimit.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <vector>

TEST_SUITE_ID("engine.render.meshparticlelimit")

using engine::render::LimitMeshParticles;
using engine::render::MeshParticleShare;

namespace {
	uint64_t TrianglesOf(const std::vector<MeshParticleShare> &shares) {
		uint64_t total = 0;
		for (const auto &share : shares)
			total += uint64_t(share.Far ? share.FarTriangles : share.NearTriangles) * share.Count;
		return total;
	}
}

TEST_CASE("too many mesh particles lose the furthest first", "[render][particles][particle-mesh]") {
	std::vector<uint32_t> order;
	// The third is nearest and the second furthest. The first has no mesh for afar.
	const std::vector<MeshParticleShare> all{
		{.Distance = 20, .NearTriangles = 100, .FarTriangles = 100, .Count = 10},
		{.Distance = 30, .NearTriangles = 100, .FarTriangles = 10, .Count = 10},
		{.Distance = 5, .NearTriangles = 100, .FarTriangles = 10, .Count = 10},
	};
	const auto limited = [&](uint64_t limit, uint64_t gone, uint64_t madeFar) {
		auto shares = all;
		const auto cut = LimitMeshParticles(shares, limit, order);
		CHECK(cut.Gone == gone);
		CHECK(cut.MadeFar == madeFar);
		CHECK(TrianglesOf(shares) <= limit);
		return shares;
	};
	const auto is = [](const MeshParticleShare &share, uint32_t count, bool far) {
		return share.Count == count && share.Far == far;
	};

	auto shares = limited(3000, 0, 0);
	CHECK((is(shares[0], 10, false) && is(shares[1], 10, false) && is(shares[2], 10, false)));
	// One over, and the furthest takes its mesh for afar, whole.
	shares = limited(2999, 0, 10);
	CHECK((is(shares[0], 10, false) && is(shares[1], 10, true) && is(shares[2], 10, false)));
	shares = limited(2099, 0, 20);
	CHECK((is(shares[0], 10, false) && is(shares[1], 10, true) && is(shares[2], 10, true)));
	// No cheaper mesh is left, so the furthest loses particles, then the next.
	shares = limited(1199, 1, 20);
	CHECK((is(shares[0], 10, false) && is(shares[1], 9, true) && is(shares[2], 10, true)));
	shares = limited(1000, 11, 20);
	CHECK((is(shares[0], 9, false) && is(shares[1], 0, true) && is(shares[2], 10, true)));
	shares = limited(0, 30, 20);
	CHECK(TrianglesOf(shares) == 0);

	// A mesh for afar with more triangles is never the way to save some.
	std::vector<MeshParticleShare> wrong{{.NearTriangles = 10, .FarTriangles = 50, .Count = 10}};
	CHECK(LimitMeshParticles(wrong, 50, order).Gone == 5);
	CHECK(is(wrong[0], 5, false));
	// Of two as far away the first stays, whatever the eye did.
	std::vector<MeshParticleShare> even(
		2, {.Distance = 7, .NearTriangles = 10, .FarTriangles = 10, .Count = 10}
	);
	CHECK(LimitMeshParticles(even, 100, order).Gone == 10);
	CHECK((is(even[0], 10, false) && is(even[1], 0, false)));

	// Any crowd fits, wastes less than one particle, and keeps nothing behind a cut.
	std::mt19937 random(28);
	for (int round = 0; round < 200; ++round) {
		std::vector<MeshParticleShare> crowd(1 + random() % 60);
		for (auto &share : crowd) {
			share.Distance = float(random() % 40);
			share.NearTriangles = 1 + random() % 5000;
			share.FarTriangles = random() % 2 == 0 ? share.NearTriangles : 1 + random() % 5000;
			share.Far = random() % 4 == 0;
			share.Count = random() % 4096;
		}
		const auto before = crowd;
		const uint64_t limit = random() % (TrianglesOf(before) + 1);
		const uint64_t left = LimitMeshParticles(crowd, limit, order).Gone;
		CHECK(TrianglesOf(crowd) <= limit);
		uint64_t gone = 0;
		float nearestCut = 1.0e9f, furthestKept = -1.0f;
		uint32_t dearest = 0;
		for (size_t index = 0; index < crowd.size(); ++index) {
			gone += before[index].Count - crowd[index].Count;
			dearest = std::max(dearest, crowd[index].NearTriangles);
			if (crowd[index].Count < before[index].Count)
				nearestCut = std::min(nearestCut, crowd[index].Distance);
			else if (crowd[index].Count > 0)
				furthestKept = std::max(furthestKept, crowd[index].Distance);
		}
		CHECK(gone == left);
		if (left == 0) continue;
		CHECK(furthestKept <= nearestCut);
		CHECK(limit - TrianglesOf(crowd) < std::max(dearest, 5000u));
	}
}
