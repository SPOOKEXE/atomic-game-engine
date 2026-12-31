// `InstanceGroup`'s points: how they are kept, saved, changed and shared out.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/meshes/InstanceGroup.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <set>
#include <string>

TEST_SUITE_ID("engine.scene.instancegroup")

using namespace engine;
using Catch::Approx;
using scene::InstanceGroup;
using scene::InstancePoint;

namespace {
	struct GroupWorld {
		GroupWorld() {
			scene::RegisterSceneClasses();
			Group = Store.CreateInstance(ecs::Classes::Find(core::Name("InstanceGroup")), "Shoal");
			Store.Observe<InstanceGroup>();
		}

		const InstanceGroup &Row() const {
			return *Store.Get<InstanceGroup>(Group);
		}

		ecs::Entity AddMesh(int32_t index, float weight, bool withTemplate = true) {
			const ecs::Entity child =
				Store.CreateInstance(ecs::Classes::Find(core::Name("InstanceMesh")), "Mesh");
			Store.SetParent(child, Group);
			auto *mesh = Store.GetMutable<scene::InstanceMesh>(child);
			mesh->Index = index;
			mesh->Weight = weight;
			if (withTemplate)
				mesh->Template = Store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "Part");
			return child;
		}

		ecs::Store Store{"instance-group"};
		ecs::Entity Group;
	};

	std::vector<InstancePoint> RowOfPoints(size_t count) {
		std::vector<InstancePoint> points(count);
		for (size_t at = 0; at < count; ++at)
			points[at].Position = {static_cast<float>(at), 1.0f, -2.0f};
		return points;
	}
}

TEST_CASE("a point keeps the frame it was made from", "[scene][instances]") {
	for (const float yaw : {0.0f, 1.0f, 3.1f, -2.4f, 3.14159265f}) {
		const core::CFrame frame = core::CFrame({3, -4, 5}) * core::CFrame::Angles(0.4f, yaw, -1.1f);
		const InstancePoint point = scene::MakeInstancePoint(frame, {1, 2, 3}, {1.0f, 0.5f, 0.0f}, 7, 0.25f);
		const core::CFrame back = scene::InstancePointFrame(point);
		CHECK(back.Position == frame.Position);
		for (const core::Vector3 axis :
			 {core::Vector3{1, 0, 0}, core::Vector3{0, 1, 0}, core::Vector3{0, 0, 1}}) {
			const core::Vector3 told = frame.VectorToWorldSpace(axis), kept = back.VectorToWorldSpace(axis);
			CHECK((told - kept).Magnitude() < 0.001f);
		}
		CHECK(point.Scale == core::Vector3{1, 2, 3});
		CHECK(point.Colour == 0xFF0080FFu);
		CHECK(point.Mesh == 7);
		CHECK(point.Value == 0.25f);
	}
}

TEST_CASE("a group changes only the blocks it is written in", "[scene][instances]") {
	GroupWorld world;
	const size_t many = scene::INSTANCE_BLOCK_POINTS * 2 + 100;
	REQUIRE(scene::SetInstancePoints(world.Store, world.Group, RowOfPoints(many)));
	REQUIRE(world.Row().Blocks.size() == 3);
	CHECK(scene::InstancePointCount(world.Row()) == many);
	CHECK(world.Row().Blocks[1].Minimum.X == float(scene::INSTANCE_BLOCK_POINTS));
	CHECK(world.Row().Blocks[1].LargestScale == 1.0f);
	const std::vector<scene::InstanceBlock> before = world.Row().Blocks;

	// Over the seam of the first two blocks.
	std::vector<InstancePoint> patch(2);
	patch[0].Position = {0, 500, 0};
	patch[0].Scale = {1, -4, 1};
	REQUIRE(scene::WriteInstancePoints(world.Store, world.Group, scene::INSTANCE_BLOCK_POINTS - 1, patch));
	CHECK(world.Row().Blocks[0].Key != before[0].Key);
	CHECK(world.Row().Blocks[1].Key != before[1].Key);
	CHECK(world.Row().Blocks[2].Points == before[2].Points);
	CHECK(world.Row().Blocks[0].Maximum.Y == 500.0f);
	CHECK(world.Row().Blocks[0].LargestScale == 4.0f);
	// The older copy still has the older points.
	CHECK((*before[0].Points)[scene::INSTANCE_BLOCK_POINTS - 1].Position.Y == 1.0f);

	// Past the end, into a block that did not exist.
	REQUIRE(
		scene::WriteInstancePoints(
			world.Store, world.Group, many - 50, RowOfPoints(scene::INSTANCE_BLOCK_POINTS)
		)
	);
	const std::vector<InstancePoint> points = scene::InstancePointsOf(world.Row());
	REQUIRE(points.size() == many - 50 + scene::INSTANCE_BLOCK_POINTS);
	CHECK(world.Row().Blocks.size() == 4);
	CHECK(points[many - 51].Position.X == float(many - 51));
	CHECK(points[many - 50].Position.X == 0.0f);
	CHECK(points.back().Position.X == float(scene::INSTANCE_BLOCK_POINTS - 1));

	REQUIRE(scene::SetInstancePoints(world.Store, world.Group, {}));
	CHECK(world.Row().Blocks.empty());
}

TEST_CASE("a group refuses points that can not be drawn", "[scene][instances]") {
	GroupWorld world;
	REQUIRE(scene::SetInstancePoints(world.Store, world.Group, RowOfPoints(3)));
	std::vector<InstancePoint> points(1);
	const float nan = std::numeric_limits<float>::quiet_NaN();
	points[0].Position.Y = nan;
	CHECK_FALSE(scene::SetInstancePoints(world.Store, world.Group, points));
	points[0].Position.Y = 1.0e9f;
	CHECK_FALSE(scene::SetInstancePoints(world.Store, world.Group, points));
	points[0] = {};
	points[0].Turn = {1, 1, 0};
	CHECK_FALSE(scene::SetInstancePoints(world.Store, world.Group, points));
	points[0] = {};
	points[0].Value = nan;
	CHECK_FALSE(scene::WriteInstancePoints(world.Store, world.Group, 0, points));
	points[0] = {};
	CHECK_FALSE(scene::WriteInstancePoints(world.Store, world.Group, 4, points));
	CHECK_FALSE(
		scene::WriteInstancePoints(world.Store, world.Group, std::numeric_limits<size_t>::max(), points)
	);
	CHECK(scene::InstancePointCount(world.Row()) == 3);
	std::vector<InstancePoint> read;
	CHECK_FALSE(scene::ReadInstancePoints(std::array<std::byte, 47>{}, read));

	const auto local =
		world.Store.CreatePredictedInstance(ecs::Classes::Find(core::Name("InstanceGroup")), "Local");
	world.Store.Set(local, ecs::ClientLocal{});
	world.Store.SetAdoptOnly(true);
	CHECK_FALSE(scene::SetInstancePoints(world.Store, world.Group, points));
	CHECK(scene::SetInstancePoints(world.Store, local, points));
}

TEST_CASE("a group keeps its points through a save, a file and a copy", "[scene][instances]") {
	GroupWorld world;
	std::vector<InstancePoint> points = RowOfPoints(5000);
	points[17] = scene::MakeInstancePoint(core::CFrame::Angles(1, 2, 3), {2, 2, 2}, {1, 0, 0}, 3, 0.5f);
	REQUIRE(scene::SetInstancePoints(world.Store, world.Group, points));
	world.Store.GetMutable<InstanceGroup>(world.Group)->Seed = 0xFFFFFFF0u;
	world.Store.GetMutable<InstanceGroup>(world.Group)->CullDistance = 120.0f;

	core::ByteWriter saved;
	REQUIRE(world.Store.Save(saved));
	ecs::Store restored("restored");
	core::ByteReader reader(saved.Bytes());
	REQUIRE(restored.Load(reader));
	const auto *row = restored.Get<InstanceGroup>(world.Group);
	REQUIRE(row != nullptr);
	CHECK(scene::InstancePointsOf(*row) == points);
	CHECK(row->Seed == 0xFFFFFFF0u);
	CHECK(row->CullDistance == 120.0f);
	CHECK(row->Blocks[0].Key == world.Row().Blocks[0].Key);

	std::string text;
	REQUIRE(world.Store.GetProperty(world.Group, core::Name("Points"), &text, sizeof(text)));
	const auto other = world.Store.CreateInstance(ecs::Classes::Find(core::Name("InstanceGroup")), "Other");
	REQUIRE(world.Store.SetPropertyAuthored(other, core::Name("Points"), &text, sizeof(text)));
	CHECK(scene::InstancePointsOf(*world.Store.Get<InstanceGroup>(other)) == points);
	const std::string broken = text.substr(0, text.size() / 2);
	CHECK_FALSE(world.Store.SetPropertyAuthored(other, core::Name("Points"), &broken, sizeof(broken)));
	CHECK(scene::InstancePointCount(*world.Store.Get<InstanceGroup>(other)) == points.size());
}

TEST_CASE("chance shares points out by weight and never moves them", "[scene][instances]") {
	const std::array<float, 4> weights{1.0f, 0.0f, 3.0f, 0.0f};
	std::array<scene::InstanceChoice, 4> choices{{{0}, {5}, {6}, {9}}};
	scene::ShareInstanceMeshes(weights, choices);
	CHECK(choices[0].Ends == 0.25f);
	CHECK(choices[2].Ends == 1.0f);
	std::array<int, 5> told{};
	constexpr uint32_t MANY = 40'000;
	for (uint32_t at = 0; at < MANY; ++at)
		told[scene::PickInstanceMesh({}, at, 11, choices)]++;
	CHECK(told[0] == Approx(MANY * 0.25).epsilon(0.03));
	CHECK(told[2] == Approx(MANY * 0.75).epsilon(0.03));
	CHECK(told[1] + told[3] + told[4] == 0);

	InstancePoint named;
	named.Mesh = 5;
	CHECK(scene::PickInstanceMesh(named, 0, 11, choices) == 1);
	named.Mesh = 77;
	CHECK(scene::PickInstanceMesh(named, 0, 11, choices) == choices.size());
	named.Mesh = scene::HIDDEN_INSTANCE_POINT;
	CHECK(scene::PickInstanceMesh(named, 0, 11, choices) == choices.size());

	// No weight at all reaches nobody.
	scene::ShareInstanceMeshes(std::array{0.0f, 0.0f, 0.0f, 0.0f}, choices);
	CHECK(scene::PickInstanceMesh({}, 3, 11, choices) == choices.size());

	std::set<uint32_t> words;
	for (uint32_t at = 0; at < 1000; ++at)
		for (uint32_t what = 0; what < 4; ++what)
			words.insert(scene::InstanceRandom(at, 11, static_cast<scene::InstanceChance>(what)));
	CHECK(words.size() > 3990);
}

TEST_CASE("a group's meshes come in order and only those with a template", "[scene][instances]") {
	GroupWorld world;
	world.AddMesh(4, 1.0f);
	world.AddMesh(1, 2.0f);
	world.AddMesh(2, 1.0f, false);
	const auto gone = world.AddMesh(3, 1.0f);
	world.Store.DestroyInstance(world.Store.Get<scene::InstanceMesh>(gone)->Template);
	const std::vector<scene::InstanceMesh> meshes = scene::InstanceMeshesOf(world.Store, world.Group);
	REQUIRE(meshes.size() == 2);
	CHECK(meshes[0].Index == 1);
	CHECK(meshes[1].Index == 4);
	for (size_t more = 0; more < scene::MAX_INSTANCE_MESHES + 3; ++more)
		world.AddMesh(static_cast<int32_t>(10 + more), 1.0f);
	CHECK(scene::InstanceMeshesOf(world.Store, world.Group).size() == scene::MAX_INSTANCE_MESHES);
}
