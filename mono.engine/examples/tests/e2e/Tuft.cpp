// The film Tuft without a picture: every shot is played through its cut, and at each one its set
// stands in the world, Tuft is where the eye was said to be a tick before, and no script failed.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>

TEST_SUITE_ID("engine.examples.e2e.tuft")
TEST_TIER("e2e")
TEST_DEPENDS("engine.examples.scene")
TEST_DEPENDS("engine.scripthost.scripting")

namespace {
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;

	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	engine::ecs::AttributeValue Told(const Store &world, Entity instance, std::string_view name) {
		engine::ecs::AttributeValue value;
		if (instance != NULL_ENTITY) (void)engine::ecs::GetAttribute(world, instance, Name(name), value);
		return value;
	}

	size_t DescendantsOf(const Store &world, Entity instance) {
		size_t count = 0;
		world.EachDescendant(instance, [&](Entity) { ++count; });
		return count;
	}

	// Where the first drawn thing under `instance` is. A model has a place too, and stays at the middle
	// of the world while its parts move.
	std::optional<Vector3> PlaceOf(const Store &world, Entity instance) {
		std::optional<Vector3> place;
		world.EachDescendant(instance, [&](Entity thing) {
			if (place || !world.Has<engine::scene::Visual>(thing)) return;
			if (const auto *at = world.Get<engine::scene::Transform>(thing)) place = at->Frame.Position;
		});
		return place;
	}
}

TEST_CASE("the film Tuft plays through every cut and begins again", "[examples][scene][slow]") {
	const StagedAssets assets;
	Store world("Tuft.luau");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::shared_ptr<engine::script::Runtime> runtime;
	std::string error;
	const bool loaded = engine::examples::LoadScene(
		world, systems, engine::examples::ExamplePath("Tuft.luau"), error, &runtime, &limits
	);
	INFO(error);
	REQUIRE(loaded);
	REQUIRE(runtime != nullptr);

	const Entity workspace = engine::scene::WorkspaceOf(world);
	// The sets are meshes, and a script that makes one waits for the tick that takes it in.
	for (int tick = 0; tick < 2000 && Told(world, workspace, "TuftShots").Double <= 0.0; ++tick) {
		REQUIRE_NOTHROW(systems.Tick(world, 1.0f / 60.0f));
		world.FlushSignals();
		INFO(runtime->LastError());
		REQUIRE(runtime->LastError().empty());
	}
	const int shots = int(Told(world, workspace, "TuftShots").Double);
	const double first = Told(world, workspace, "TuftShot").Double;
	REQUIRE(shots > 0);
	CHECK(first == 1.0);

	struct Eye {
		double Shot = 0.0;
		std::string Set;
		Vector3 From;
		double Fov = 0.0;
	};
	const auto told = [&] {
		const Entity eye = world.FindFirstChild(workspace, "TuftEye");
		return Eye{
			Told(world, workspace, "TuftShot").Double,
			Told(world, workspace, "TuftSet").String,
			Told(world, eye, "Frame").CFrame.Position,
			Told(world, eye, "Fov").Double,
		};
	};

	// Cameras and skies hear of a cut a tick late, so the film names every eye a tick before
	// Tuft is moved for it: the eye of one tick belongs to the Tuft of the next, all the time.
	// The film moves on its own clock, so long ticks only make it play faster.
	// An id may lie between two, as 16.5 does.
	std::set<double> seen;
	int cuts = 0, strayed = 0;
	double last = 0.0;
	Eye next = told();
	for (int tick = 0; tick < 3000 && cuts <= shots; ++tick) {
		REQUIRE_NOTHROW(systems.Tick(world, 0.1f));
		world.FlushSignals();
		INFO(runtime->LastError());
		REQUIRE(runtime->LastError().empty());
		const Eye eye = std::exchange(next, told());
		INFO("shot " << eye.Shot << " in " << eye.Set);

		const Entity actor = world.FindFirstChild(workspace, "Tuft");
		REQUIRE(actor != NULL_ENTITY);
		const auto at = PlaceOf(world, actor);
		REQUIRE(at);
		INFO("Tuft at " << at->X << ' ' << at->Y << ' ' << at->Z);
		// The sets are much further apart than this.
		const bool there = (*at - eye.From).Magnitude() < 200.0f;
		strayed += !there;
		if (eye.Shot == last) continue;

		// In order, and after the last one the first again.
		CHECK((eye.Shot > last || int(seen.size()) == shots));
		last = eye.Shot;
		++cuts;
		seen.insert(eye.Shot);
		CHECK(there);

		const Entity place = world.FindFirstChild(workspace, "Set " + eye.Set);
		REQUIRE(place != NULL_ENTITY);
		CHECK(DescendantsOf(world, place) > 0);
		CHECK(std::isfinite(eye.From.X + eye.From.Y + eye.From.Z));
		CHECK(eye.Fov > 5.0);
		CHECK(eye.Fov < 120.0);
		// One of the two that take turns.
		size_t actors = 0;
		world.EachChild(actor, [&](Entity) { ++actors; });
		CHECK(actors == 1);
	}
	CHECK(strayed == 0);
	CHECK(int(seen.size()) == shots);
	// All of them, and the first once more.
	CHECK(cuts == shots + 1);
}
