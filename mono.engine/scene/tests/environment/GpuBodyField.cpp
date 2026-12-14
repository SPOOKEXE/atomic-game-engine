#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/environment/GpuBodyField.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>

TEST_SUITE_ID("engine.scene.gpubodyfield")

using namespace engine;
using scene::GpuBodyField;

namespace {
	constexpr float NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();

	struct BodyWorld {
		BodyWorld() {
			scene::RegisterSceneClasses();
			Field = Store.CreateInstance(ecs::Classes::Find(core::Name("GpuBodyField")), "Debris");
			Store.Observe<GpuBodyField>();
		}

		const GpuBodyField &Row() const {
			return *Store.Get<GpuBodyField>(Field);
		}

		ecs::Store Store{"body-field"};
		ecs::Entity Field;
	};
}

TEST_CASE("a body field keeps its shapes and commands through a save and a definition", "[scene][bodies]") {
	BodyWorld world;
	scene::GpuBodyShape hull;
	hull.Kind = scene::GpuBodyShapeKind::Hull;
	hull.Points = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
	hull.Events = scene::gpu_body_event::ENTER;
	hull.ImpulseThreshold = 3.0f;
	REQUIRE(scene::SetGpuBodyShape(world.Store, world.Field, 3, hull));
	world.Store.ClearChanges();
	REQUIRE(scene::SetGpuBodyShape(world.Store, world.Field, 3, hull));
	CHECK_FALSE(world.Store.Changed<GpuBodyField>(world.Field));

	scene::GpuBodyCommand burst;
	burst.Count = 5000;
	burst.Frame = core::CFrame::Angles(0.2f, 0.4f, 0.0f);
	burst.Region = {2, 1, 2};
	burst.Lifetime = 30.0f;
	REQUIRE(scene::BurstGpuBodies(world.Store, world.Field, burst));
	REQUIRE(scene::PushGpuBodies(world.Store, world.Field, {1, 2, 3}, 8.0f, 12.0f));
	const GpuBodyField authored = world.Row();
	REQUIRE(authored.Commands.size() == 2);
	CHECK(authored.Commands[0].Seed != 0);
	CHECK(authored.Commands[1].Sequence == authored.Commands[0].Sequence + 1);

	GpuBodyField decoded;
	const std::string definition = scene::GpuBodyDefinition(authored);
	REQUIRE(scene::ReadGpuBodyDefinition(definition, decoded));
	CHECK(decoded.Shapes == authored.Shapes);
	CHECK(decoded.Commands == authored.Commands);
	CHECK(decoded.NextCommand == authored.NextCommand);
	CHECK_FALSE(scene::ReadGpuBodyDefinition(definition.substr(0, definition.size() - 4), decoded));
	CHECK_FALSE(scene::ReadGpuBodyDefinition("v1:AAAA", decoded));
	CHECK(decoded.Commands == authored.Commands);

	core::ByteWriter saved;
	REQUIRE(world.Store.Save(saved));
	ecs::Store restored("restored");
	core::ByteReader reader(saved.Bytes());
	REQUIRE(restored.Load(reader));
	CHECK(restored.Get<GpuBodyField>(world.Field)->Shapes == authored.Shapes);
	CHECK(restored.Get<GpuBodyField>(world.Field)->Commands == authored.Commands);

	REQUIRE(scene::ClearGpuBodies(world.Store, world.Field));
	CHECK(world.Row().Commands.empty());
	CHECK(world.Row().ClearedBefore > authored.Commands[1].Sequence);
	CHECK(scene::ValidGpuBodyField(world.Row()));
}

TEST_CASE("a body field refuses shapes and commands out of range", "[scene][bodies]") {
	BodyWorld world;
	scene::GpuBodyShape shape;
	shape.Kind = scene::GpuBodyShapeKind::Box;
	CHECK_FALSE(scene::SetGpuBodyShape(world.Store, world.Field, scene::MAX_GPU_BODY_SHAPES, shape));
	shape.HalfExtent = {1, NOT_A_NUMBER, 1};
	CHECK_FALSE(scene::SetGpuBodyShape(world.Store, world.Field, 0, shape));
	shape.HalfExtent = {1, 100, 1};
	CHECK_FALSE(scene::SetGpuBodyShape(world.Store, world.Field, 0, shape));
	shape.HalfExtent = {1, 0.5f, 1};
	REQUIRE(scene::SetGpuBodyShape(world.Store, world.Field, 0, shape));
	shape.Kind = scene::GpuBodyShapeKind::Capsule;
	CHECK_FALSE(scene::SetGpuBodyShape(world.Store, world.Field, 0, shape));
	shape.Kind = scene::GpuBodyShapeKind::Hull;
	shape.Points = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {2, 1, 0}};
	CHECK_FALSE(scene::SetGpuBodyShape(world.Store, world.Field, 0, shape));
	shape.Points.assign(scene::MAX_GPU_BODY_HULL_POINTS + 1, {1, 1, 1});
	CHECK_FALSE(scene::SetGpuBodyShape(world.Store, world.Field, 0, shape));

	scene::GpuBodyCommand command;
	CHECK_FALSE(scene::BurstGpuBodies(world.Store, world.Field, command));
	command.Count = scene::MAX_GPU_BODIES + 1;
	CHECK_FALSE(scene::BurstGpuBodies(world.Store, world.Field, command));
	command.Count = 1;
	command.Velocity.Y = NOT_A_NUMBER;
	CHECK_FALSE(scene::BurstGpuBodies(world.Store, world.Field, command));
	CHECK_FALSE(scene::PushGpuBodies(world.Store, world.Field, {}, 0.0f, 1.0f));
	CHECK_FALSE(scene::PushGpuBodies(world.Store, world.Field, {}, NOT_A_NUMBER, 1.0f));
	CHECK(world.Row().Commands.empty());
	CHECK(world.Row().Shapes[0].Kind == scene::GpuBodyShapeKind::Box);

	const core::Vector3 unbounded{1.0e9f, 1, 1};
	CHECK_FALSE(
		world.Store.SetPropertyAuthored(world.Field, core::Name("Bounds"), &unbounded, sizeof(unbounded))
	);
	const int32_t many = 100'000'000;
	CHECK(world.Store.SetPropertyAuthored(world.Field, core::Name("MaxBodies"), &many, sizeof(many)));
	CHECK(world.Row().MaxBodies == scene::MAX_GPU_BODIES);
}

TEST_CASE("a full command list refuses recent commands and drops old ones", "[scene][bodies]") {
	BodyWorld world;
	scene::GpuBodyCommand command;
	command.Count = 1;
	for (size_t index = 0; index < scene::MAX_GPU_BODY_COMMANDS; index++)
		REQUIRE(scene::BurstGpuBodies(world.Store, world.Field, command));
	CHECK_FALSE(scene::BurstGpuBodies(world.Store, world.Field, command));
	CHECK(world.Row().RefusedCommands == 1);
	CHECK(world.Row().Commands.size() == scene::MAX_GPU_BODY_COMMANDS);

	world.Store.AdvanceTick(static_cast<float>(scene::GPU_BODY_COMMAND_SECONDS));
	REQUIRE(scene::BurstGpuBodies(world.Store, world.Field, command));
	CHECK(world.Row().Commands.size() == scene::MAX_GPU_BODY_COMMANDS);
	CHECK(world.Row().Commands.front().Sequence == 2);
	CHECK(scene::ValidGpuBodyField(world.Row()));
}

TEST_CASE("a replica changes only body fields of its own", "[scene][bodies]") {
	BodyWorld world;
	const auto local =
		world.Store.CreatePredictedInstance(ecs::Classes::Find(core::Name("GpuBodyField")), "Local");
	world.Store.Set(local, ecs::ClientLocal{});
	world.Store.SetAdoptOnly(true);
	scene::GpuBodyCommand command;
	command.Count = 1;
	CHECK_FALSE(scene::BurstGpuBodies(world.Store, world.Field, command));
	CHECK_FALSE(scene::ClearGpuBodies(world.Store, world.Field));
	CHECK_FALSE(scene::SetGpuBodyShape(world.Store, world.Field, 0, {}));
	CHECK(scene::BurstGpuBodies(world.Store, local, command));
	CHECK(scene::SetGpuBodyShape(world.Store, local, 0, {}));
}
