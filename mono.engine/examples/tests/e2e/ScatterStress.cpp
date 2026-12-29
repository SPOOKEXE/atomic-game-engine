// The scatter stress scene without a picture: its attributes give as many parts, stacks and sizes as
// they say, and all of the stacks are ones the engine reads.

#include <engine/core/Flags.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/ScatterStyle.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.scatter-stress")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.scatterstyle")

namespace {
	// What the scene made of its attributes.
	struct Field {
		size_t Balls = 0, Tiles = 0, Bare = 0;
		std::set<uint32_t> Stacks;
		std::set<float> Sizes;
	};

	Field FieldOf(std::string_view attributes) {
		namespace scene = engine::scene;
		INFO(attributes);
		engine::core::Flags::Reset();
		REQUIRE(engine::examples::DeclareFlags());
		REQUIRE(
			engine::core::Flags::Set("demo.attributes", attributes, engine::core::FlagSource::CommandLine) ==
			engine::core::FlagStatus::Applied
		);
		engine::ecs::Store world("scatter-stress");
		engine::ecs::Scheduler systems;
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfBoth();
		std::string error;
		std::shared_ptr<engine::script::Runtime> running;
		const bool loaded = engine::examples::LoadScene(
			world, systems, engine::examples::ExamplePath("ScatterStress.luau"), error, &running, &limits
		);
		engine::core::Flags::Reset();
		INFO(error);
		REQUIRE(loaded);
		INFO(running->LastError());
		REQUIRE(running->LastError().empty());

		Field field;
		world.EachChild(scene::WorkspaceOf(world), [&](engine::ecs::Entity part) {
			const std::string_view name = world.InstanceNameOf(part).Text();
			if (name != "Ball" && name != "Tile") return;
			(name == "Ball" ? field.Balls : field.Tiles)++;
			const engine::ecs::Entity material = scene::MaterialOf(world, part);
			REQUIRE(material != engine::ecs::NULL_ENTITY);
			const auto &row = *world.Get<scene::MaterialRef>(material);
			if (!row.Shader.IsValid()) {
				field.Bare++;
				return;
			}
			if (name != "Ball") return;
			field.Sizes.insert(world.Get<scene::Bounds>(part)->HalfExtent.X);
			if (!field.Stacks.insert(row.MaterialTexture0.Id()).second) return;
			scene::ScatterStyle style;
			std::string problem;
			const bool read = scene::ParseScatterStyle(row.MaterialTexture0.Text(), style, &problem);
			INFO(problem);
			CHECK(read);
		});
		return field;
	}
}

TEST_CASE("the scatter stress scene has as many of each thing as it is asked for", "[examples][scene]") {
	const std::filesystem::path before = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");

	// Twenty stacks are more than the ready ones, so some are ready ones with another seed.
	const Field many = FieldOf("Balls=200,Stacks=20,Sizes=5,Tiles=3,View=In");
	CHECK(many.Balls == 200);
	CHECK(many.Tiles == 9);
	CHECK(many.Stacks.size() == 20);
	CHECK(many.Sizes.size() == 5);
	CHECK(many.Bare == 0);

	const Field bare = FieldOf("Balls=30,Tiles=0,Bare=true");
	CHECK(bare.Balls == 30);
	CHECK(bare.Tiles == 0);
	CHECK(bare.Bare == 30);

	engine::core::Paths::SetAssetsOverride(before);
}
