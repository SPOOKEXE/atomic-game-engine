// The images of views on a real device: two viewports of different sizes drawn
// in turn stop making textures, and one out of sight gives its own back.

#include "../RenderFixture.hpp"

#include <engine/render/capture/SceneTextures.hpp>
#include <engine/testing/Suite.hpp>

#include <array>

TEST_SUITE_ID("engine.render.targetpoolgpu")
TEST_DEPENDS("engine.render.targetpool")

TEST_CASE("viewports drawn in turn keep their images until they are out of sight", "[render][gpu][.]") {
	using namespace engine;
	using namespace engine::render;
	test::FixtureDevice fixture;
	fixture.Initialise();

	std::array<SceneTarget, 2> targets{SceneTarget{200, 120}, SceneTarget{130, 310}};
	std::array<View, 2> views;
	for (size_t slot = 0; slot < views.size(); ++slot) {
		views[slot].World = 71;
		views[slot].WorldName = core::Name("target-pool");
		views[slot].Slot = slot;
		views[slot].Target = &targets[slot];
	}
	OverlayImage overlay;
	const auto draw = [&](size_t slot) {
		REQUIRE(fixture.Render.Render(std::span(&views[slot], 1), overlay, nullptr, false).Submitted);
		SDL_Delay(1);
	};
	for (int frame = 0; frame < 40; ++frame)
		draw(size_t(frame % 2));
	const uint64_t made = fixture.Render.MemoryStatistics().TextureAllocations;
	for (int frame = 0; frame < 40; ++frame)
		draw(size_t(frame % 2));
	CHECK(fixture.Render.MemoryStatistics().TextureAllocations == made);

	// The second goes out of sight. What it held is parked for a while first.
	const uint64_t both = fixture.Render.MemoryStatistics().TextureBytes;
	for (int tries = 0; !ReleaseSceneImages(fixture.Render, 1); ++tries) {
		REQUIRE(tries < 200);
		draw(0);
	}
	CHECK(fixture.Render.SceneTexture(1) == nullptr);
	for (int frame = 0; frame < 120; ++frame)
		draw(0);
	const uint64_t one = fixture.Render.MemoryStatistics().TextureBytes;
	CHECK(one < both);
	// Asked again, there is nothing more to give.
	CHECK(ReleaseSceneImages(fixture.Render, 1));

	// It comes back as it was.
	for (int frame = 0; frame < 20; ++frame)
		draw(size_t(frame % 2));
	CHECK(fixture.Render.SceneTexture(1) != nullptr);
	CHECK(fixture.Render.SceneTexture(0) != nullptr);
}
