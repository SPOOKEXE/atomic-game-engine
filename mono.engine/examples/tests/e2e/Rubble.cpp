// The quarry: a script fills a device body field with four shapes, drops loads
// on the things that catch them, blasts and sweeps, and turns its hollow into a
// mesh collider once the shape is baked, run under the real physics step.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/GpuBodyField.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

TEST_SUITE_ID("engine.examples.e2e.rubble")
TEST_TIER("e2e")

using engine::ecs::Entity;
using engine::ecs::Store;
namespace scene = engine::scene;

namespace {
	struct QuarryAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		QuarryAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~QuarryAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	struct Quarry {
		Store World{"rubble"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		Quarry() {
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("Rubble.luau"), error, &Runtime
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
			engine::physics::PreparePhysicsWorld(World);
			engine::physics::RegisterPhysicsSystems(Systems);
			scene::PrepareGravity(World);
			scene::RegisterGravitySystem(Systems);
		}

		void Run(float seconds) {
			for (int tick = 0; tick < static_cast<int>(seconds * 60.0f); ++tick) {
				Systems.Tick(World, 1.0f / 60.0f);
				World.FlushSignals();
				INFO("tick " << tick << ": " << Runtime->LastError());
				REQUIRE(Runtime->LastError().empty());
			}
		}

		Entity Find(std::string_view name) {
			const Entity found = World.FindFirstChild(scene::WorkspaceOf(World), name);
			REQUIRE(found != engine::ecs::NULL_ENTITY);
			return found;
		}

		const scene::GpuBodyField &Field() {
			const auto *field = World.Get<scene::GpuBodyField>(Find("Rubble"));
			REQUIRE(field != nullptr);
			return *field;
		}
	};
}

TEST_CASE(
	"the quarry drops rubble on everything that catches it, blasts it and sweeps it",
	"[examples][scene][bodies]"
) {
	const QuarryAssets assets;
	Quarry quarry;
	quarry.Run(0.5f);

	const scene::GpuBodyField &field = quarry.Field();
	CHECK(field.CollideWithWorld);
	CHECK_FALSE(field.SolidBounds);
	CHECK(field.MaxBodies == 30000);
	CHECK(field.Shapes[0].Kind == scene::GpuBodyShapeKind::Box);
	CHECK(field.Shapes[1].Kind == scene::GpuBodyShapeKind::Sphere);
	CHECK(field.Shapes[2].Kind == scene::GpuBodyShapeKind::Capsule);
	CHECK(field.Shapes[3].Kind == scene::GpuBodyShapeKind::Hull);
	CHECK(field.Shapes[3].Points.size() == 7);
	// One load is a burst of each shape.
	REQUIRE(field.Commands.size() == 4);
	for (uint8_t shape = 0; shape < 4; ++shape)
		CHECK(field.Commands[shape].Shape == shape);
	CHECK(field.Commands[0].Count == 600);

	// The hollow collides as its own triangles once they are baked.
	const auto *hollow = quarry.World.Get<scene::Collider>(quarry.Find("Hollow"));
	REQUIRE(hollow != nullptr);
	CHECK(hollow->Shape == scene::ShapeKind::Mesh);
	CHECK_FALSE(hollow->Trigger);
	const scene::CollisionShapes *shapes = scene::CollisionShapesOf(quarry.World);
	REQUIRE(shapes != nullptr);
	const auto *mesh = shapes->FindMesh(hollow->Geometry);
	REQUIRE(mesh != nullptr);
	// The bowl and its four walls.
	CHECK(mesh->TriangleCount() == (16 * 16 + 4 * 16) * 2);
	// It stands on the floor, so nothing rolls under it and no floor shows in it.
	const auto *bowl = quarry.World.Get<scene::Transform>(quarry.Find("Hollow"));
	const auto *box = quarry.World.Get<scene::Bounds>(quarry.Find("Hollow"));
	REQUIRE(bowl != nullptr);
	REQUIRE(box != nullptr);
	CHECK(std::abs(bowl->Frame.Position.Y - box->HalfExtent.Y) < 1e-4f);
	CHECK(std::abs(mesh->Bounds.Minimum.Y) < 1e-4f);
	CHECK(std::ranges::count_if(mesh->Vertices, [](const engine::core::Vector3 &v) {
			  return v.Y < 0.1f && std::abs(v.X) < 9.0f && std::abs(v.Z) < 9.0f;
		  }) == 0);
	CHECK(quarry.World.Get<scene::Collider>(quarry.Find("Boulder"))->Shape == scene::ShapeKind::Sphere);
	CHECK(quarry.World.Get<scene::Collider>(quarry.Find("Drum"))->Shape == scene::ShapeKind::Cylinder);

	// Loads every five seconds and a blast at eleven, each a command the
	// viewers run in order; the lift moves under them.
	const float liftBefore = quarry.World.Get<scene::Transform>(quarry.Find("Lift"))->Frame.Position.X;
	quarry.Run(11.0f);
	const scene::GpuBodyField &later = quarry.Field();
	const auto bursts = std::ranges::count_if(later.Commands, [](const scene::GpuBodyCommand &command) {
		return command.Kind == scene::GpuBodyCommandKind::Burst;
	});
	const auto blasts = std::ranges::count_if(later.Commands, [](const scene::GpuBodyCommand &command) {
		return command.Kind == scene::GpuBodyCommandKind::Impulse;
	});
	CHECK(bursts == 12);
	CHECK(blasts == 1);
	CHECK(later.RefusedCommands == 0);
	for (size_t at = 1; at < later.Commands.size(); ++at)
		CHECK(later.Commands[at].Sequence == later.Commands[at - 1].Sequence + 1);
	CHECK(quarry.World.Get<scene::Transform>(quarry.Find("Lift"))->Frame.Position.X != liftBefore);

	// A minute in, the sweep clears every command before it.
	quarry.Run(49.0f);
	const scene::GpuBodyField &swept = quarry.Field();
	CHECK(swept.ClearedBefore > 0);
	CHECK(std::ranges::none_of(swept.Commands, [&](const scene::GpuBodyCommand &command) {
		return command.Sequence < swept.ClearedBefore;
	}));
}
