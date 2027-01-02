#include <engine/parallel/Jobs.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <numeric>
#include <resources/IndexResidency.hpp>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.indexresidency")

using engine::render::IndexResidency;

namespace {
	struct RunningJobs {
		RunningJobs() {
			engine::parallel::Jobs::Start(4);
		}
		~RunningJobs() {
			engine::parallel::Jobs::Stop();
		}
	};
}

TEST_CASE("a camera whitelist submits only the resident index rows that changed", "[render][residency]") {
	IndexResidency indices;
	std::array<uint32_t, 5> whitelist{8, 3, 5, 1, 13};

	indices.Plan(0, whitelist, true);
	REQUIRE(indices.DirtyRanges().size() == 1);
	CHECK(indices.DirtyCount() == whitelist.size());
	indices.Acknowledge();

	// Unchanged submits nothing.
	indices.Plan(0, whitelist, false);
	CHECK(indices.DirtyRanges().empty());
	CHECK(indices.DirtyCount() == 0);
	indices.Acknowledge();

	// One edit submits only that index.
	whitelist[2] = 21;
	indices.Plan(0, whitelist, false);
	REQUIRE(indices.DirtyRanges().size() == 1);
	CHECK(indices.DirtyRanges()[0].First == 2);
	CHECK(indices.DirtyRanges()[0].Count == 1);
	CHECK(indices.DirtyCount() == 1);
	indices.Acknowledge();

	// A replaced device whitelist is rebuilt in full.
	indices.Plan(0, whitelist, true);
	REQUIRE(indices.DirtyRanges().size() == 1);
	CHECK(indices.DirtyRanges()[0].First == 0);
	CHECK(indices.DirtyRanges()[0].Count == whitelist.size());
	indices.Acknowledge();

	// Growth submits only the new tail, and a shrink submits nothing.
	const std::span<const uint32_t> rows(whitelist);
	indices.Plan(0, rows.first(2), true);
	indices.Acknowledge();
	indices.Plan(0, rows.first(4), false);
	REQUIRE(indices.DirtyRanges().size() == 1);
	CHECK(indices.DirtyRanges()[0].First == 2);
	CHECK(indices.DirtyRanges()[0].Count == 2);
	indices.Acknowledge();
	indices.Plan(0, rows.first(1), false);
	CHECK(indices.DirtyCount() == 0);
	indices.Acknowledge();
	indices.Plan(0, rows.first(1), false);
	CHECK(indices.DirtyCount() == 0);

	// Each in-flight version is acknowledged on its own.
	IndexResidency versions;
	for (uint32_t version = 0; version < IndexResidency::VERSIONS; version++) {
		versions.Plan(version, whitelist, false);
		CHECK(versions.DirtyCount() == whitelist.size());
		versions.Acknowledge();
	}
	for (uint32_t version = 0; version < IndexResidency::VERSIONS; version++) {
		versions.Plan(version, whitelist, false);
		CHECK(versions.DirtyCount() == 0);
		versions.Acknowledge();
	}
}
TEST_CASE("a large camera whitelist compares in chunks without widening its delta", "[render][residency]") {
	const RunningJobs jobs;
	IndexResidency indices;
	std::vector<uint32_t> whitelist(100'000);
	std::iota(whitelist.begin(), whitelist.end(), 0u);

	indices.Plan(0, whitelist, true);
	indices.Acknowledge();
	whitelist[4095] = 91'000;
	whitelist[4096] = 92'000;
	whitelist[18'321] = 93'000;
	indices.Plan(0, whitelist, false);

	REQUIRE(indices.DirtyRanges().size() == 2);
	CHECK(indices.DirtyRanges()[0].First == 4095);
	CHECK(indices.DirtyRanges()[0].Count == 2);
	CHECK(indices.DirtyRanges()[1].First == 18'321);
	CHECK(indices.DirtyRanges()[1].Count == 1);
	CHECK(indices.DirtyCount() == 3);
}

TEST_CASE("a promised front is not compared until its stamp or its length moves", "[render][residency]") {
	const RunningJobs jobs;
	// With a tail short enough for one thread, and one that is shared.
	for (const size_t count : {size_t{30'000}, size_t{120'000}}) {
		IndexResidency indices;
		std::vector<uint32_t> whitelist(count);
		std::iota(whitelist.begin(), whitelist.end(), 0u);
		const size_t front = 20'000;
		const auto dirty = [&](size_t standing, uint64_t stamp) {
			indices.Plan(0, whitelist, false, standing, stamp);
			const uint32_t found = indices.DirtyCount();
			indices.Acknowledge();
			return found;
		};
		CHECK(dirty(front, 1) == count);
		CHECK(dirty(front, 1) == 0);

		// What moves behind the front is found, though the front alone is promised.
		whitelist[front] = 7;
		whitelist.back() = 8;
		CHECK(dirty(front, 1) == 2);
		// A broken promise shows that the front was not read, and the next stamp that it is.
		whitelist[5] = 9;
		CHECK(dirty(front, 1) == 0);
		CHECK(dirty(front, 2) == 1);
		// The same stamp says nothing of another length, and no stamp says nothing at all.
		whitelist[5] = 10;
		CHECK(dirty(front - 1, 2) == 1);
		whitelist[5] = 11;
		CHECK(dirty(front - 1, 0) == 1);
		whitelist[5] = 12;
		CHECK(dirty(front - 1, 0) == 1);

		// A version whose plan was never acknowledged keeps the promise of the one before.
		CHECK(dirty(front, 3) == 0);
		whitelist[5] = 13;
		indices.Plan(0, whitelist, false, front, 4);
		CHECK(indices.DirtyCount() == 1);
		CHECK(dirty(front, 4) == 1);

		// A list that ends inside the promised front, and one that grows again.
		whitelist.resize(100);
		CHECK(dirty(front, 4) == 0);
		whitelist.resize(count, 1);
		CHECK(dirty(0, 5) == count - 100);
	}
}
