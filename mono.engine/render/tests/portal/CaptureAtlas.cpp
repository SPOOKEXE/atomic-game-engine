// Where mirror captures sit in atlas pages: cells handed out never overlap,
// freed ones join back into whole pages, and shelves keep every rectangle
// inside its page.

#include "portal/CaptureAtlas.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.render.captureatlas")

namespace {
	using namespace engine::render;

	bool Overlap(const CaptureCells::Cell &left, const CaptureCells::Cell &right) {
		if (left.Page != right.Page) return false;
		const uint32_t a = CaptureCells::SideOf(left.Level);
		const uint32_t b = CaptureCells::SideOf(right.Level);
		return left.X < right.X + b && right.X < left.X + a && left.Y < right.Y + b && right.Y < left.Y + a;
	}
}

TEST_CASE("capture cells never overlap and join back into whole pages", "[render][capture-atlas]") {
	CaptureCells cells;
	std::vector<CaptureCells::Cell> held;
	// A mirror ball's mix: mostly small, some larger, one odd shape.
	for (uint32_t at = 0; at < 600; ++at) {
		const uint32_t side = at % 7 == 0 ? 256 : at % 3 == 0 ? 64 : 32;
		const auto cell = cells.Allocate(side, at % 11 == 0 ? side / 2 : side, 4);
		REQUIRE(cell);
		CHECK(CaptureCells::SideOf(cell->Level) == side);
		CHECK(cell->X + side <= CAPTURE_ATLAS_PAGE);
		CHECK(cell->Y + side <= CAPTURE_ATLAS_PAGE);
		held.push_back(*cell);
	}
	for (size_t left = 0; left < held.size(); ++left)
		for (size_t right = left + 1; right < held.size(); ++right) REQUIRE_FALSE(Overlap(held[left], held[right]));

	const uint32_t pages = cells.Pages();
	CHECK(pages <= 4);
	for (const auto &cell : held) cells.Free(cell);
	// Every page is whole again, so each holds one cell of a whole page.
	for (uint32_t page = 0; page < pages; ++page) {
		const auto whole = cells.Allocate(CAPTURE_ATLAS_PAGE, CAPTURE_ATLAS_PAGE, pages);
		REQUIRE(whole);
		CHECK(whole->Level == 0);
	}
	CHECK_FALSE(cells.Allocate(16, 16, pages));
	CHECK_FALSE(cells.Allocate(CAPTURE_ATLAS_PAGE * 2, 16, 64));
}

TEST_CASE("capture shelves keep every rectangle inside its page", "[render][capture-atlas]") {
	std::vector<std::pair<uint32_t, uint32_t>> sizes;
	for (uint32_t at = 0; at < 900; ++at) sizes.emplace_back(16u << (at % 4), 16u << ((at / 4) % 3));
	std::vector<CaptureRegion> placed;
	const auto pages = PackCaptureShelves(sizes, placed);
	REQUIRE(pages);
	REQUIRE(placed.size() == sizes.size());
	for (size_t left = 0; left < sizes.size(); ++left) {
		const auto &a = placed[left];
		CHECK(a.Page < *pages);
		CHECK(a.X + sizes[left].first <= CAPTURE_ATLAS_PAGE);
		CHECK(a.Y + sizes[left].second <= CAPTURE_ATLAS_PAGE);
		for (size_t right = left + 1; right < sizes.size(); ++right) {
			const auto &b = placed[right];
			const bool apart = a.Page != b.Page || a.X + sizes[left].first <= b.X ||
							   b.X + sizes[right].first <= a.X || a.Y + sizes[left].second <= b.Y ||
							   b.Y + sizes[right].second <= a.Y;
			REQUIRE(apart);
		}
	}
	const std::pair<uint32_t, uint32_t> tooLarge{CAPTURE_ATLAS_PAGE + 1, 16};
	CHECK_FALSE(PackCaptureShelves(std::span(&tooLarge, 1), placed));
}
