// The Biomes demo without a picture: every thing it promises wears a stack of biomes the engine
// reads, the bank has the glade inside it, and a script can ask what grows at a place.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/ScatterStyle.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <set>
#include <string>

TEST_SUITE_ID("engine.examples.e2e.biomes")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.scatterstyle")

TEST_CASE("the biomes demo grows stacks the engine reads, one inside another", "[examples][scene]") {
	namespace scene = engine::scene;
	const std::filesystem::path before = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
	engine::ecs::Store world("Biomes.luau");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::string error;
	std::shared_ptr<engine::script::Runtime> running;
	const bool loaded = engine::examples::LoadScene(
		world, systems, engine::examples::ExamplePath("Biomes.luau"), error, &running, &limits
	);
	engine::core::Paths::SetAssetsOverride(before);
	INFO(error);
	REQUIRE(loaded);
	const engine::ecs::Entity workspace = scene::WorkspaceOf(world);
	// Meshes are made while the script sleeps, and `Bank` is the last thing it places.
	for (int tick = 0; tick < 1200 && world.FindFirstChild(workspace, "Bank") == engine::ecs::NULL_ENTITY;
		 ++tick)
		systems.Tick(world, 1.0f / 60.0f);
	INFO(running->LastError());
	REQUIRE(running->LastError().empty());

	const auto stackOf = [&](const char *name) {
		INFO(name);
		const engine::ecs::Entity part = world.FindFirstChild(workspace, name);
		REQUIRE(part != engine::ecs::NULL_ENTITY);
		const engine::ecs::Entity material = scene::MaterialOf(world, part);
		REQUIRE(material != engine::ecs::NULL_ENTITY);
		const auto &row = *world.Get<scene::MaterialRef>(material);
		CHECK(row.Shader.Text() == "engine.Scatter");
		scene::ScatterStyle style;
		std::string problem;
		CHECK(scene::ParseScatterStyle(row.MaterialTexture0.Text(), style, &problem));
		INFO(problem);
		CHECK_FALSE(style.Pieces.empty());
		return style;
	};
	for (const char *const name :
		 {"Glade", "Rock1", "Rock2", "Rock3", "Dome1", "Dome2", "Dome3", "Forest", "Trunk1", "Trunk2"})
		stackOf(name);

	// The shore has every shape that is no plant's own.
	std::set<scene::ShellShape> shapes;
	for (const char *const name : {"Shore", "Egg", "Urchin", "Nestling"})
		for (const scene::ScatterPiece &piece : stackOf(name).Pieces)
			shapes.insert(static_cast<scene::ShellShape>(piece.Numbers.Shape));
	CHECK(shapes == std::set{scene::ShellShape::Cap, scene::ShellShape::Dome, scene::ShellShape::Scale});
	// One ball wears a mask of the engine's and one a mask the script codes, with a hole through it.
	for (const scene::ScatterPiece &piece : stackOf("Geode").Pieces)
		CHECK(static_cast<scene::ShellShape>(piece.Numbers.Shape) == scene::ShellShape::Crystal);
	const scene::ScatterStyle clockwork = stackOf("Clockwork");
	for (const scene::ScatterPiece &piece : clockwork.Pieces) {
		const scene::CellMask *const cog = scene::MaskOf(clockwork, piece);
		REQUIRE(cog != nullptr);
		CHECK(cog->Name == "Cog");
		for (uint32_t layer = 0; layer < cog->Layers; ++layer) {
			CHECK(cog->Solid[cog->At(cog->Cells / 2, cog->Cells / 2, layer)] == 0);
			// Its hub stands over its teeth.
			CHECK(cog->Solid[cog->At(cog->Cells * 6 / 10, cog->Cells / 2, layer)] == 1);
			CHECK(cog->Solid[cog->At(cog->Cells * 9 / 10, cog->Cells / 2, layer)] == (layer < 6 ? 1 : 0));
		}
	}

	// The bed's pieces wear the pictures of its image graph.
	const scene::ScatterStyle bed = stackOf("Bed");
	CHECK(std::ranges::count_if(bed.Pieces, [](const auto &piece) {
			  return piece.Numbers.Picture > 0.0f;
		  }) == 4);
	const auto &worn =
		*world.Get<scene::MaterialRef>(scene::MaterialOf(world, world.FindFirstChild(workspace, "Bed")));
	CHECK(worn.MaterialTexture1.IsValid());

	// The bank is the meadow, with hollows, with the glade in them.
	const scene::ScatterStyle bank = stackOf("Bank");
	const auto liesIn = [&](std::string_view name) {
		INFO(name);
		const scene::ScatterBiome *const found = scene::FindBiome(bank, name);
		REQUIRE(found != nullptr);
		return found->In;
	};
	CHECK(liesIn("Hollows") == "Meadow");
	CHECK(liesIn("Small glade") == "Hollows");
	CHECK(liesIn("Mushroom ring") == "Small glade");
}
