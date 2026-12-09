#include "diagnostics/TextureAtlasProbe.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>

TEST_SUITE_ID("engine.render.textureatlasprobe")

TEST_CASE("atlas plans pack 4k sources disjointly and refuse impossible layouts", "[render][texture-atlas]") {
	const auto checkDisjoint = [](uint32_t sources, uint32_t page) {
		const auto plan = engine::render::PlanTextureAtlas(sources, 4096);
		REQUIRE(plan.Valid());
		CHECK(plan.PageWidth == page);
		CHECK(plan.PageHeight == page);
		REQUIRE(plan.Rects.size() == sources);
		for (size_t index = 0; index < plan.Rects.size(); index++) {
			const auto &rect = plan.Rects[index];
			CHECK(rect.Width == 4096);
			CHECK(rect.Height == 4096);
			for (size_t other = index + 1; other < plan.Rects.size(); other++) {
				const auto &candidate = plan.Rects[other];
				const bool separate =
					rect.X + rect.Width <= candidate.X || candidate.X + candidate.Width <= rect.X ||
					rect.Y + rect.Height <= candidate.Y || candidate.Y + candidate.Height <= rect.Y;
				CHECK(separate);
			}
		}
	};
	checkDisjoint(4, 8192);
	checkDisjoint(16, 16384);

	// Empty, zero-sized, overflowing, and mips without gutters.
	CHECK_FALSE(engine::render::PlanTextureAtlas(0, 4096).Valid());
	CHECK_FALSE(engine::render::PlanTextureAtlas(4, 0).Valid());
	CHECK_FALSE(engine::render::PlanTextureAtlas(4, 0x80000000u).Valid());
	CHECK_FALSE(engine::render::PlanTextureAtlas(4, 4, 2).Valid());
}

TEST_CASE("atlas residency counts only committed device work", "[render][texture-atlas]") {
	{
		// A cold request asks for a page and an upload; counters move only when the caller
		// reports the allocation and the copy, and a warm request asks for neither.
		engine::render::TextureAtlasResidency atlas(engine::render::PlanTextureAtlas(4, 4));
		const auto cold = atlas.Request(2);
		REQUIRE(cold.Valid());
		CHECK(cold.AllocatePage);
		CHECK(cold.Upload);
		CHECK(atlas.Usage().Misses == 1);
		CHECK(atlas.Usage().PageAllocations == 0);
		atlas.PageAllocated(cold.Page);
		atlas.Copied(2);
		CHECK(atlas.Usage().PageAllocations == 1);
		CHECK(atlas.Usage().CopyCalls == 1);
		const auto warm = atlas.Request(2);
		CHECK(warm.Valid());
		CHECK_FALSE(warm.AllocatePage);
		CHECK_FALSE(warm.Upload);
		CHECK(atlas.Usage().Hits == 1);
	}

	// Four sequential pages of four 4k sources: one page allocation and four uploads each, and
	// the second pass over a page uploads nothing.
	constexpr uint32_t SOURCES_PER_PAGE = 4;
	constexpr uint32_t PAGE_COUNT = 4;
	uint64_t pages = 0;
	uint64_t uploads = 0;
	for (uint32_t page = 0; page < PAGE_COUNT; page++) {
		engine::render::TextureAtlasResidency atlas(engine::render::PlanTextureAtlas(SOURCES_PER_PAGE, 4096));
		for (uint32_t source = 0; source < SOURCES_PER_PAGE; source++) {
			const auto request = atlas.Request(source);
			REQUIRE(request.Valid());
			CHECK(request.Upload);
			if (request.AllocatePage) {
				atlas.PageAllocated(request.Page);
				pages++;
			}
			atlas.Copied(source);
			uploads++;
		}
		for (uint32_t source = 0; source < SOURCES_PER_PAGE; source++) {
			CHECK_FALSE(atlas.Request(source).Upload);
		}
		CHECK(atlas.Usage().PageAllocations == 1);
		CHECK(atlas.Usage().CopyCalls == SOURCES_PER_PAGE);
		CHECK(atlas.Usage().Hits == SOURCES_PER_PAGE);
		CHECK(atlas.Usage().Misses == SOURCES_PER_PAGE);
	}
	CHECK(pages == PAGE_COUNT);
	CHECK(uploads == uint64_t(SOURCES_PER_PAGE) * PAGE_COUNT);
}
