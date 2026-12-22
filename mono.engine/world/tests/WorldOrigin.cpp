// A world's origin: what it accepts, how a shift moves things, and cells that
// keep their names across one.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/CellGrid.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.world.worldorigin")

using namespace engine;
using core::Vector3;
using world::WorldOrigin;

namespace {
	// Stands for state no shift moves.
	struct PinnedByTest {
		uint32_t Unused = 0;
	};

	// What the test's own shift was handed, in order.
	std::vector<Vector3> &Moves() {
		static std::vector<Vector3> moves;
		return moves;
	}
	void RecordMove(ecs::Store &, const Vector3 &delta) {
		Moves().push_back(delta);
	}
}

TEST_CASE("an origin moves by exact whole steps and cells keep their names", "[world][world-origin]") {
	world::RegisterWorldOriginTypes();
	const auto valid = [](float step, float rebase, int64_t steps) {
		WorldOrigin origin;
		origin.Step = step;
		origin.RebaseDistance = rebase;
		origin.Steps = {steps, 0, 0};
		return world::IsValid(origin);
	};
	CHECK(valid(1'024.0f, 0.0f, 0));
	CHECK(valid(4.0f, 4.0f, world::MAXIMUM_ORIGIN_STEPS));
	CHECK_FALSE(valid(12.0f, 0.0f, 0));
	CHECK_FALSE(valid(0.5f, 0.0f, 0));
	CHECK_FALSE(valid(131'072.0f, 0.0f, 0));
	CHECK_FALSE(valid(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0));
	CHECK_FALSE(valid(16.0f, 8.0f, 0));
	CHECK_FALSE(valid(16.0f, std::numeric_limits<float>::infinity(), 0));
	CHECK_FALSE(valid(16.0f, 0.0f, world::MAXIMUM_ORIGIN_STEPS + 1));

	// 1,000 km out in double, and back, near the origin to the float.
	WorldOrigin origin;
	origin.Steps = {976, 0, -3};
	const world::WorldPoint far = world::WorldPointOf(origin, {576.25f, 2.0f, 10.5f});
	CHECK(far.X == 1'000'000.25);
	CHECK(far.Z == -3'061.5);
	CHECK(world::LocalPositionOf(origin, far) == Vector3{576.25f, 2.0f, 10.5f});

	// The codec carries a good origin and refuses a bad one.
	const ecs::TypeDescriptor &type = ecs::Components::Describe(ecs::Components::Of<WorldOrigin>());
	origin.RebaseDistance = 2'048.0f;
	origin.Spread = 12.0f;
	origin.Shifts = 7;
	core::ByteWriter written;
	type.Write(written, &origin, 1);
	core::ByteReader reader(written.Bytes());
	WorldOrigin read;
	type.Read(reader, &read, 1);
	CHECK_FALSE(reader.Failed());
	CHECK(read.Steps == origin.Steps);
	CHECK(read.RebaseDistance == origin.RebaseDistance);
	CHECK(read.Shifts == 7);
	WorldOrigin bad = origin;
	bad.Step = 3.0f;
	core::ByteWriter wrong;
	type.Write(wrong, &bad, 1);
	core::ByteReader refused(wrong.Bytes());
	type.Read(refused, &read, 1);
	CHECK(refused.Failed());
	CHECK(read.Step == world::DEFAULT_ORIGIN_STEP);

	// One part per owner, and a shift hands each the exact distance.
	CHECK(world::RegisterOriginShift("test.world-origin", RecordMove));
	CHECK_FALSE(world::RegisterOriginShift("test.world-origin", RecordMove));
	CHECK_FALSE(world::RegisterOriginShift("", RecordMove));
	CHECK_FALSE(world::RegisterOriginShift("test.other", nullptr));
	ecs::Store store("origin");
	WorldOrigin small;
	small.Step = 64.0f;
	store.SetResource(small);
	Moves().clear();
	REQUIRE(world::ShiftWorldOrigin(store, {3, 0, -2}));
	REQUIRE(Moves().size() == 1);
	CHECK(Moves().front() == Vector3{-192.0f, 0.0f, 128.0f});
	CHECK(world::WorldOriginOf(store).Steps == std::array<int64_t, 3>{3, 0, -2});
	CHECK(world::WorldOriginOf(store).Shifts == 1);
	CHECK(world::ShiftWorldOrigin(store, {}));
	CHECK(Moves().size() == 1);
	CHECK_FALSE(world::ShiftWorldOrigin(store, {world::MAXIMUM_SHIFT_STEPS + 1, 0, 0}));
	CHECK(world::WorldOriginOf(store).Shifts == 1);

	// A map of places keeps taking the same places to the same places.
	const core::CFrame map(
		Vector3{5.0f, -2.0f, 1.0f}, core::CFrame::FromEulerAnglesXYZ(0.3f, 1.1f, -0.4f).Rotation()
	);
	const Vector3 from{3.0f, 4.0f, 5.0f}, by{64.0f, 0.0f, -128.0f};
	const Vector3 to = map.PointToWorldSpace(from * 2.0f);
	const Vector3 mapped = world::ShiftedMap(map, 2.0f, by).PointToWorldSpace((from + by) * 2.0f);
	CHECK((mapped - (to + by)).Magnitude() < 1e-3f);

	// A feature no shift moves keeps the origin, and says which it is, only
	// in the world that uses it. A replica follows its authority all the same.
	ecs::Components::Register<PinnedByTest>("test.PinnedByTest");
	CHECK(world::RegisterOriginHold("test.pinned", [](ecs::Store &held) {
		return held.HasResource<PinnedByTest>();
	}));
	CHECK_FALSE(world::RegisterOriginHold("test.pinned", [](ecs::Store &) { return true; }));
	CHECK_FALSE(world::RegisterOriginHold("", [](ecs::Store &) { return true; }));
	CHECK_FALSE(world::RegisterOriginHold("test.null", nullptr));
	CHECK(world::OriginHeldBy(store).empty());
	store.SetResource(PinnedByTest{});
	CHECK(world::OriginHeldBy(store) == "test.pinned");
	CHECK_FALSE(world::ShiftWorldOrigin(store, {1, 0, 0}));
	CHECK(world::ShiftWorldOrigin(store, {}));
	CHECK(world::WorldOriginOf(store).Steps == std::array<int64_t, 3>{3, 0, -2});
	CHECK(Moves().size() == 1);
	store.SetResource(world::Replica{});
	CHECK(world::ShiftWorldOrigin(store, {1, 0, 0}));
	CHECK(world::WorldOriginOf(store).Steps == std::array<int64_t, 3>{4, 0, -2});
	CHECK(Moves().size() == 2);

	// A part on a cell face keeps its cell, and its name, when the origin and
	// the position move by the same steps, on both sides of zero.
	world::CellGrid grid{{32.0f, 32.0f, 32.0f}};
	for (const float x : {-96.0f, -0.25f, 0.0f, 31.75f, 32.0f, 1'000.5f}) {
		const Vector3 at{x, 5.0f, -x};
		const auto before = grid.CoordinateOf(at);
		world::CellGrid moved = grid;
		moved.Origin = {192.0, 0.0, -128.0};
		const auto after = moved.CoordinateOf(at - Vector3{192.0f, 0.0f, -128.0f});
		REQUIRE(before);
		REQUIRE(after);
		CHECK(*before == *after);
		CHECK(world::CellNameOf("w", *before) == world::CellNameOf("w", *after));
		const core::AABB box = grid.BoundsOf(*before);
		const core::AABB shifted = moved.BoundsOf(*after);
		CHECK(shifted.Minimum == box.Minimum - Vector3{192.0f, 0.0f, -128.0f});
	}
	world::CellGrid broken = grid;
	broken.Origin[1] = std::numeric_limits<double>::infinity();
	CHECK_FALSE(broken.IsValid());
}
