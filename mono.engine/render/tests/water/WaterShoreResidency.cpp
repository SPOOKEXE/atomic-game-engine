// What of a shore is on the device and when: which pieces are worked on, that the surf
// stays while the next map is on its way, and that no frame makes all of it at once.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "water/WaterGpu.hpp"

#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <memory>
#include <vector>

TEST_SUITE_ID("engine.render.water-shore-residency")
TEST_DEPENDS("engine.water.shores")

namespace {
	using namespace engine;
	using namespace engine::render;
	using core::Vector3;

	// A beach that climbs along X, with its water line at the low side of cell `line`. Waves of each heading
	// but the last end a few cells further up.
	std::shared_ptr<water::ShoreMap> Beach(int32_t cells, float cellMetres, int32_t line, size_t headings) {
		auto map = std::make_shared<water::ShoreMap>();
		map->CellsX = map->CellsZ = cells;
		map->CellMetres = cellMetres;
		map->Sea.Height = 1.0f;
		const auto count = static_cast<size_t>(cells) * static_cast<size_t>(cells);
		map->Ways.assign(headings, std::vector<water::ShoreWay>(count));
		for (size_t cell = 0; cell < count; cell++) {
			const int32_t past = static_cast<int32_t>(cell) % cells - line;
			const float ground = 0.1f * cellMetres * (static_cast<float>(past) + 0.5f);
			map->Cells.push_back({ground, std::max(-ground, 0.0f), 1.0f, 1.0f});
			for (size_t heading = 0; heading < headings; heading++)
				map->Ways[heading][cell].RunUp =
					headings > 1 && heading + 1 == headings ? 0.0f : 0.1f * static_cast<float>(heading + 1);
		}
		return map;
	}

	ShoreReach WholeReachOf(const water::ShoreMap &map) {
		ShoreReach reach = EmptyReachOf(map);
		for (size_t heading = 0; heading < map.Ways.size(); heading++)
			MarkReach(map, heading, reach);
		return reach;
	}

	// How many pieces along X from the left are reached in row `row`.
	uint32_t ReachedAcross(const std::vector<uint32_t> &pieces, size_t reached, uint32_t row) {
		return static_cast<uint32_t>(std::count_if(
			pieces.begin(), pieces.begin() + static_cast<std::ptrdiff_t>(reached), [&](uint32_t piece) {
				return piece >> 16u == row;
			}
		));
	}
}

TEST_CASE("the pieces of a shore that waves reach are found a heading at a time", "[render][water][shore]") {
	// 128 cells of 0.5 m are 64 m, 256 texels and 32 pieces of four cells.
	const auto beach = Beach(128, 0.5f, 64, 3);
	ShoreReach reach = EmptyReachOf(*beach);
	REQUIRE(reach.Width == 256);
	REQUIRE(reach.Height == 256);
	CHECK(std::ranges::count(reach.Pieces, uint8_t{1}) == 0);
	size_t before = 0;
	for (size_t heading = 0; heading < beach->Ways.size(); heading++) {
		MarkReach(*beach, heading, reach);
		const auto marked = static_cast<size_t>(std::ranges::count(reach.Pieces, uint8_t{1}));
		// A higher run-up reaches further, and a heading without any takes nothing away.
		if (heading < 2)
			CHECK(marked > before);
		else
			CHECK(marked == before);
		before = marked;
	}
	// The second heading washes 0.2 m up, and what is under 2 x 0.2 + 0.3 m counts: 14 cells of
	// 5 cm past the line, and two more to every side.
	for (uint32_t piece = 0; piece < 32; piece++) {
		INFO("piece " << piece);
		CHECK((reach.Pieces[7 * 32 + piece] != 0) == (piece <= (64 + 13 + 2) / 4));
	}

	water::ShoreView shore{{}, beach, nullptr, 1.0f};
	std::vector<uint32_t> pieces;
	const size_t alone = ShorePiecesOf(shore, reach, nullptr, pieces);
	CHECK(alone == before);
	CHECK(pieces.size() == 32 * 32);
	const uint32_t across = ReachedAcross(pieces, alone, 7);
	std::ranges::sort(pieces);
	CHECK(std::ranges::adjacent_find(pieces) == pieces.end());

	// The map before stood 16 cells further along X: four pieces more are reached, while both count.
	const auto older = Beach(128, 0.5f, 64, 3);
	const ShoreReach olderReach = WholeReachOf(*older);
	shore.Last = older;
	shore.LastShift = {8.0f, 0.0f, 0.0f};
	const size_t both = ShorePiecesOf(shore, reach, &olderReach, pieces);
	CHECK(ReachedAcross(pieces, both, 7) == across + 4);
	CHECK(pieces.size() == 32 * 32);
	std::ranges::sort(pieces);
	CHECK(std::ranges::adjacent_find(pieces) == pieces.end());
	// And back again to the other side, where it adds nothing.
	shore.LastShift = {-8.0f, 0.0f, 0.0f};
	CHECK(ShorePiecesOf(shore, reach, &olderReach, pieces) == alone);
}

TEST_CASE("a shore stays drawn until the next one is on the device", "[render][gpu][water][shore][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto &state = *RendererAccess::State(fixture.Render);
	REQUIRE(state.EnsureSurfaceSampler());
	WaterResources resources;
	resources.Device = state.Device;
	resources.Remember = state.LoadComputePipeline("water-shore-memory.comp", 4, 1, 2, 0, 8, 8, 3);
	REQUIRE(resources.Remember != nullptr);

	const ecs::Entity sea{7};
	WaterSet &set = resources.Worlds[1];
	set.Field.Bodies.emplace_back().Body = sea;
	set.Bodies.emplace_back().Row.Place = {0.0f, 0.0f, 0.0f, 10.0f};
	set.Waves.emplace_back();
	const Vector3 eye{0.0f, 40.0f, 50.0f};
	const glm::mat4 sight = glm::perspective(1.0f, 1.6f, 0.1f, 500.0f) *
							glm::lookAt(glm::vec3{0, 40, 50}, glm::vec3{0, 0, 0}, glm::vec3{0, 1, 0});
	uint64_t frame = 1;
	uint32_t dispatches = 0;
	// One frame of a view that looks at the shore, or, with `looks` off, of another world.
	const auto draw = [&](bool looks = true) {
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(state.Device);
		REQUIRE(command != nullptr);
		set.Field.Seconds += 1.0 / 60.0;
		if (looks) {
			REQUIRE(resources.UploadShores(command, set, frame));
			dispatches = resources.StepShoreMemory(
				command, set, sight, eye, state.Textures.PixelSampler(), state.SurfaceSampler, frame
			);
		} else {
			REQUIRE(resources.UploadShores(command, water::WaterField{}, frame));
		}
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		frame++;
	};
	const auto viewOf = [](std::shared_ptr<const water::ShoreMap> map,
						   std::shared_ptr<const water::ShoreMap> last,
						   float share) {
		return water::ShoreView{{-32.0f, 0.0f, -32.0f}, std::move(map), std::move(last), share};
	};
	const auto images = [&] {
		size_t made = 0;
		for (const WaterShoreMemory &memory : set.Memories)
			for (const ShoreLeft &pair : memory.Images)
				made += (pair[0] != nullptr ? 1u : 0u) + (pair[1] != nullptr ? 1u : 0u);
		return made;
	};

	// Two headings, so three images. Room is made meanwhile, two images a frame.
	const std::shared_ptr<const water::ShoreMap> first = Beach(128, 0.5f, 64, 2);
	set.Field.Bodies.front().Shore = viewOf(first, nullptr, 0.0f);
	for (const size_t made : {2u, 4u}) {
		draw();
		CHECK(images() == made);
		CHECK(dispatches == 0);
		CHECK(set.ShoreOf(sea).Map == nullptr);
		CHECK_FALSE(resources.RemembersShore(set, sea));
		CHECK(resources.IsMakingMemories(set, frame) == (made < 4));
	}
	draw();
	CHECK(set.ShoreOf(sea).Map == first);
	CHECK(resources.RemembersShore(set, sea));
	CHECK(dispatches > 1);
	draw();
	CHECK(dispatches == 1);

	// The box went on twice before either map was here. The first one is drawn until then, and
	// what the waves left on it is not begun anew.
	const std::shared_ptr<const water::ShoreMap> second = Beach(128, 0.5f, 60, 2);
	const std::shared_ptr<const water::ShoreMap> third = Beach(128, 0.5f, 56, 2);
	set.Field.Bodies.front().Shore = viewOf(third, second, 0.4f);
	for (int late = 0; late < 2; late++) {
		draw();
		CHECK(resources.ShownShore(set.Field.Bodies.front().Shore).Map == nullptr);
		CHECK(set.ShoreOf(sea).Map == first);
		CHECK(resources.RemembersShore(set, sea));
		CHECK(dispatches == 1);
	}
	// The new one comes in whole and not as from the open sea, whose bed would drown the beach.
	draw();
	CHECK(set.ShoreOf(sea).Map == third);
	CHECK(set.ShoreOf(sea).Last == nullptr);
	CHECK(set.ShoreOf(sea).Share == 1.0f);
	for (int more = 0; more < 3; more++)
		draw();
	CHECK(set.ShoreOf(sea).Last == second);
	CHECK(set.ShoreOf(sea).Share == 0.4f);
	CHECK(images() == 4);

	// A panel that is hidden for some seconds has its shore on the frame it comes back.
	set.Field.Bodies.front().Shore = viewOf(third, nullptr, 1.0f);
	for (int hidden = 0; hidden < 200; hidden++)
		draw(false);
	CHECK(set.ShoreOf(sea).Map == third);
	draw();
	CHECK(set.ShoreOf(sea).Map == third);
	CHECK(resources.ShownShore(set.Field.Bodies.front().Shore).Map == third);
	// The maps that no world has any more are gone.
	CHECK(resources.Shores.size() == 1);
}
