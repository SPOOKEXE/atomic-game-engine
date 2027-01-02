// Spatial interest decides which cells each client is sent. These cases drive it
// through a real authority and replica, because what matters is what the far
// side ends up holding.

#include "Wire.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/replication/SpatialInterest.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/CellSpace.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.replication.spatialinterest")
// The structural half it narrows.
TEST_DEPENDS("engine.replication.batchinterest")

namespace spatial_interest_test {
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using engine::replication::Authority;
	using engine::replication::AuthoritySettings;
	using engine::replication::ClientId;
	using engine::replication::Replica;
	using engine::replication::SpatialGroup;
	using engine::replication::SpatialInterest;
	using engine::replication::SpatialRow;
	using engine::world::CellCoordinate;
	using engine::world::CellGrid;
	using engine::world::InterestSource;

	// A row with a value that moves and a handle into another cell.
	struct Thing {
		uint32_t Value = 0;
		uint32_t Reserved = 0;
		Entity Other;
	};

	void RegisterThing() {
		static const bool once = [] {
			engine::ecs::Components::Register<Thing>("spatial_interest_test.Thing");
			return true;
		}();
		(void)once;
	}

	constexpr CellGrid GRID{{64.0f, 64.0f, 64.0f}};

	InterestSource Near(const Vector3 &at) {
		InterestSource source;
		source.Name = Name("character");
		source.Kind = engine::world::InterestKind::Character;
		source.Needs = engine::world::CellNeed::Replication;
		source.Class = engine::world::CellPriority::Gameplay;
		source.Position = at;
		source.NearRange = 16.0f;
		source.EnterRange = 96.0f;
		source.LeaveRange = 128.0f;
		return source;
	}

	// A row of cells along X with the same number of things in each.
	struct Street {
		Store Server{"spatial_interest_server"};
		std::vector<Entity> Things;
		SpatialInterest Interest;
		int Cells;
		int Each;

		Street(int cells, int each) : Cells(cells), Each(each) {
			RegisterThing();
			Server.Observe<Thing>();
			for (int index = 0; index < cells * each; index++) {
				Things.push_back(Server.Create());
				Server.Set<Thing>(Things.back(), Thing{static_cast<uint32_t>(index), 0, {}});
			}
			Regroup();
		}

		void Regroup() {
			std::vector<SpatialGroup> groups;
			std::vector<SpatialRow> rows;
			for (int cell = 0; cell < Cells; cell++) {
				const CellCoordinate at{cell, 0, 0};
				groups.push_back({at, {at, at}, false});
				for (int index = 0; index < Each; index++)
					rows.push_back(
						{Things[static_cast<size_t>(cell * Each + index)].Id, static_cast<uint32_t>(cell)}
					);
			}
			std::sort(rows.begin(), rows.end(), [](const SpatialRow &left, const SpatialRow &right) {
				return left.Entity < right.Entity;
			});
			Interest.Regroup(GRID, std::move(groups), std::move(rows));
		}

		void Attach(Authority &authority) {
			authority.Replicate(Name("spatial_interest_test.Thing"));
			authority.SetInterestBatch(
				[this](
					ClientId client, const Store &, std::span<const Entity> rows, std::span<uint8_t> accepted
				) {
					for (size_t index = 0; index < rows.size(); index++)
						accepted[index] = rows[index] == Private ? 0 : 1;
					Interest.Narrow(client, rows, accepted);
				}
			);
		}

		// Never sent to anybody, wherever they stand.
		Entity Private;
	};

	// What a client does about rows it was told to forget.
	void Drop(Replica &replica, Store &world) {
		for (const Entity gone : replica.Forgotten())
			world.Destroy(gone);
		replica.ClearForgotten();
	}

	// One client of a street, with no transport between.
	struct Viewer {
		Viewer(Authority &authority) : Handle(authority.Admit()) {}

		void Receive(Authority &authority) {
			for (const std::vector<std::byte> &message : authority.Outgoing(Handle))
				Replica_.Receive(World, message);
			Drop(Replica_, World);
			if (const std::vector<std::byte> ack = Replica_.Acknowledge(); !ack.empty())
				authority.Receive(Handle, ack);
		}

		// The things it holds, as their values.
		std::vector<uint32_t> Holds(const Street &street) const {
			std::vector<uint32_t> held;
			for (const Entity thing : street.Things)
				if (const Thing *row = World.Alive(thing) ? World.Get<Thing>(thing) : nullptr)
					held.push_back(row->Value);
			return held;
		}

		ClientId Handle;
		Store World{"spatial_interest_client"};
		Replica Replica_;
	};

	struct Pool {
		explicit Pool(unsigned workers) {
			if (workers != 0) engine::parallel::Jobs::Start(workers);
		}
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	};
}

using namespace spatial_interest_test;

TEST_CASE("a client holds the cells around it and gets them back as they are now", "[replication][spatial]") {
	Street street(12, 2);
	Authority authority;
	street.Attach(authority);
	Viewer viewer(authority);
	uint64_t tick = 0;
	const auto run = [&](float x, int ticks = 6) {
		const InterestSource source = Near({x, 32.0f, 32.0f});
		size_t entered = 0;
		size_t forgotten = 0;
		for (int step = 0; step < ticks; step++) {
			street.Interest.Observe(viewer.Handle, {&source, 1}, false);
			street.Interest.Freeze(++tick);
			authority.Publish(street.Server, tick);
			entered += authority.Stats().Entered;
			forgotten += authority.Stats().Forgotten;
			viewer.Receive(authority);
			street.Server.ClearChanges();
		}
		return std::pair(entered, forgotten);
	};
	const auto value = [&](size_t thing, uint32_t now, Entity other = {}) {
		street.Server.Set<Thing>(street.Things[thing], Thing{now, 0, other});
	};

	// Things 0 and 1 are in cell 0, 2 and 3 in cell 1 and so on. One reference
	// crosses from cell 1 to cell 3, and one thing in reach is private.
	value(2, 2, street.Things[6]);
	street.Private = street.Things[1];
	run(32.0f, 24);
	REQUIRE(viewer.Replica_.Joined());
	CHECK(viewer.Holds(street) == std::vector<uint32_t>{0, 2, 3, 4, 5});
	// The far end is not here. The handle says so instead of naming something else.
	const Entity far = viewer.World.Get<Thing>(street.Things[2])->Other;
	CHECK(far == street.Things[6]);
	CHECK_FALSE(viewer.World.Alive(far));

	SECTION("walking brings the next cell in and keeps the last until it is well behind") {
		CHECK(run(96.0f) == std::pair<size_t, size_t>{2, 0});
		CHECK(viewer.Holds(street) == std::vector<uint32_t>{0, 2, 3, 4, 5, 6, 7});
		CHECK(viewer.World.Alive(viewer.World.Get<Thing>(street.Things[2])->Other));

		// Back and forth inside the gap between the ranges moves nothing.
		for (const float x : {110.0f, 96.0f, 120.0f, 100.0f})
			CHECK(run(x, 2).second == 0);

		const auto [entered, forgotten] = run(352.0f);
		CHECK(entered == 8);
		// Three cells behind, less the private thing that was never there.
		CHECK(forgotten == 5);
		CHECK(viewer.Holds(street) == std::vector<uint32_t>{6, 7, 8, 9, 10, 11, 12, 13, 14, 15});
	}

	SECTION("what changed, went and arrived while it was away is what it finds") {
		run(600.0f);
		CHECK(viewer.Holds(street).front() >= 14);
		const size_t known = authority.StatusOf(viewer.Handle).Known;

		value(0, 100);
		value(2, 102, street.Things[0]);
		street.Server.Destroy(street.Things[3]);
		CHECK(run(600.0f) == std::pair<size_t, size_t>{0, 0});
		CHECK(authority.StatusOf(viewer.Handle).Known == known);

		run(32.0f);
		CHECK(viewer.Holds(street) == std::vector<uint32_t>{100, 102, 4, 5});
		CHECK(viewer.World.Get<Thing>(street.Things[2])->Other == street.Things[0]);
		// Values sent before the cell left are not mistaken for current ones.
		value(0, 101);
		run(32.0f, 2);
		CHECK(viewer.Holds(street).front() == 101);
	}

	SECTION("a client that says nothing, or leaves, holds no cell") {
		for (int step = 0; step < 4; step++) {
			street.Interest.Observe(viewer.Handle, {}, false);
			street.Interest.Freeze(++tick);
			authority.Publish(street.Server, tick);
			viewer.Receive(authority);
			street.Server.ClearChanges();
		}
		CHECK(viewer.Holds(street).empty());
		street.Interest.Forget(viewer.Handle);
		CHECK_FALSE(street.Interest.Holds(viewer.Handle, {0, 0, 0}));
		// A slot used again does not inherit what its last owner could see.
		const InterestSource source = Near({32.0f, 32.0f, 32.0f});
		street.Interest.Observe(viewer.Handle, {&source, 1}, false);
		street.Interest.Freeze(++tick);
		CHECK(street.Interest.Holds(viewer.Handle, {0, 0, 0}));
		ClientId next = viewer.Handle;
		next.Generation++;
		CHECK_FALSE(street.Interest.Holds(next, {0, 0, 0}));
	}
}

TEST_CASE("groups move, reach, hide and refuse nonsense", "[replication][spatial]") {
	SpatialInterest interest;
	const CellCoordinate home{0, 0, 0};
	// A mover, a mountain reaching six cells, scenery a client builds itself, and
	// one in a cell that cannot exist.
	const std::vector<SpatialGroup> groups{
		{home, {home, home}, false},
		{{10, 0, 0}, {{5, 0, 0}, {10, 0, 0}}, false},
		{home, {home, home}, true},
		{{1 << 21, 0, 0}, {}, false},
	};
	interest.Regroup(GRID, groups, {{1, 0}, {2, 1}, {3, 2}, {4, 3}, {5, 99}});
	const ClientId client{0, 1};
	const std::vector<Entity> candidates{Entity{1}, Entity{2}, Entity{3}, Entity{4}, Entity{5}, Entity{6}};
	uint64_t tick = 0;
	const auto seen = [&](float x) {
		const InterestSource source = Near({x, 32.0f, 32.0f});
		interest.Observe(client, {&source, 1}, false);
		interest.Freeze(++tick);
		std::vector<uint8_t> accepted(candidates.size(), 1);
		interest.Narrow(client, candidates, accepted);
		return accepted;
	};

	CHECK(seen(32.0f) == std::vector<uint8_t>{1, 0, 0, 1, 1, 1});
	// Any part of the mountain in range brings all of it.
	CHECK(seen(300.0f) == std::vector<uint8_t>{0, 1, 0, 1, 1, 1});

	// Over the edge by less than the margin is still at home.
	interest.Move(0, {65.0f, 32.0f, 32.0f});
	CHECK(interest.Counters().OccupiedCells == 2);
	CHECK(seen(300.0f)[0] == 0);
	interest.Move(0, {300.0f, 32.0f, 32.0f});
	CHECK(seen(300.0f)[0] == 1);
	CHECK(seen(32.0f)[0] == 0);
	const float bad = std::numeric_limits<float>::quiet_NaN();
	interest.Move(0, {bad, 0.0f, 0.0f});
	interest.Move(0, {1.0e30f, 0.0f, 0.0f});
	interest.Move(77, {0.0f, 0.0f, 0.0f});
	CHECK(seen(300.0f)[0] == 1);

	InterestSource broken = Near({bad, bad, bad});
	interest.Observe(client, {&broken, 1}, false);
	interest.Freeze(++tick);
	std::vector<uint8_t> accepted(candidates.size(), 1);
	interest.Narrow(client, candidates, accepted);
	CHECK(accepted == std::vector<uint8_t>{0, 0, 0, 1, 1, 1});
	// Never widens what the host refused.
	std::fill(accepted.begin(), accepted.end(), uint8_t{0});
	(void)seen(32.0f);
	interest.Narrow(client, candidates, accepted);
	CHECK(accepted == std::vector<uint8_t>(candidates.size(), 0));
}

TEST_CASE(
	"a range gives way to a link that cannot carry it and comes back slowly", "[replication][spatial]"
) {
	Street street(40, 1);
	const ClientId client{3, 1};
	InterestSource body = Near({1280.0f, 32.0f, 32.0f});
	body.EnterRange = 512.0f;
	body.LeaveRange = 576.0f;
	body.Velocity = {200.0f, 0.0f, 0.0f};
	body.HorizonSeconds = 1.0f;
	InterestSource guess = Near({2400.0f, 32.0f, 32.0f});
	guess.Class = engine::world::CellPriority::Speculative;
	const std::vector<InterestSource> sources{body, guess};
	uint64_t tick = 0;
	const auto run = [&](int ticks, bool behind) {
		size_t most = 0;
		for (int step = 0; step < ticks; step++) {
			street.Interest.Observe(client, sources, behind);
			street.Interest.Freeze(++tick);
			most = std::max(most, street.Interest.Counters().Left);
		}
		return most;
	};

	run(1, false);
	const size_t whole = street.Interest.Counters().HeldCells;
	CHECK(street.Interest.Holds(client, {37, 0, 0}));
	// One bad tick, or bad ticks with a good one between, change nothing.
	for (int round = 0; round < 10; round++) {
		run(15, true);
		run(1, false);
	}
	CHECK(street.Interest.ScaleOf(client) == 1.0f);

	// The guess goes first, then the far cells, and never the near ones.
	run(20, true);
	CHECK(street.Interest.ScaleOf(client) == 0.8f);
	CHECK_FALSE(street.Interest.Holds(client, {37, 0, 0}));
	CHECK(street.Interest.Holds(client, {24, 0, 0}));
	CHECK(street.Interest.Counters().Shortened == 1);
	run(400, true);
	CHECK(street.Interest.ScaleOf(client) == 0.25f);
	CHECK(street.Interest.Holds(client, {20, 0, 0}));
	CHECK(street.Interest.Counters().HeldCells < whole / 2);

	// One step at a time on the way back, however good the link is.
	run(119, false);
	CHECK(street.Interest.ScaleOf(client) == 0.25f);
	run(1, false);
	CHECK(street.Interest.ScaleOf(client) == 0.3125f);
	run(2'000, false);
	CHECK(street.Interest.ScaleOf(client) == 1.0f);
	CHECK(street.Interest.Counters().HeldCells == whole);
}

TEST_CASE("a hundred clients spread out cost what each is near", "[replication][spatial]") {
	// One run's every byte, with a world of `cells` and a pool of `workers`.
	struct Outcome {
		std::vector<std::vector<std::byte>> Bytes;
		size_t Steady = 0;
		size_t Right = 0;
	};
	constexpr size_t CLIENTS = 100;
	const auto run = [&](int cells, unsigned workers) {
		const Pool pool(workers);
		Street street(cells, 4);
		AuthoritySettings settings;
		settings.ChunksPerTick = 65'536;
		settings.JoinsPerTick = 0;
		settings.ParallelClientThreshold = workers == 0 ? SIZE_MAX : 1;
		Authority authority(settings);
		street.Attach(authority);
		std::vector<std::unique_ptr<Viewer>> viewers;
		for (size_t index = 0; index < CLIENTS; index++)
			viewers.push_back(std::make_unique<Viewer>(authority));
		Outcome out;
		for (uint64_t tick = 1; tick <= 12; tick++) {
			for (size_t thing = 0; thing < street.Things.size(); thing++)
				street.Server.Set<Thing>(
					street.Things[thing], Thing{static_cast<uint32_t>(thing + tick * 100'000), 0, {}}
				);
			for (size_t index = 0; index < CLIENTS; index++) {
				const InterestSource source =
					Near({static_cast<float>(index) * 64.0f + static_cast<float>(tick) * 8.0f, 32.0f, 32.0f});
				street.Interest.Observe(viewers[index]->Handle, {&source, 1}, false);
			}
			street.Interest.Freeze(tick);
			authority.Publish(street.Server, tick);
			out.Steady = authority.Stats().Bytes;
			for (const std::unique_ptr<Viewer> &viewer : viewers) {
				for (const std::vector<std::byte> &message : authority.Outgoing(viewer->Handle))
					out.Bytes.push_back(message);
				viewer->Receive(authority);
			}
			street.Server.ClearChanges();
		}
		for (size_t index = 0; index < CLIENTS; index++) {
			const std::vector<uint32_t> held = viewers[index]->Holds(street);
			bool right = !held.empty();
			for (const uint32_t value : held) {
				const auto cell = static_cast<int32_t>((value - 12 * 100'000) / 4);
				right = right && street.Interest.Holds(viewers[index]->Handle, {cell, 0, 0});
			}
			right = right && held.size() % 4 == 0 && held.size() <= 6 * 4;
			out.Right += right ? 1 : 0;
		}
		return out;
	};

	const Outcome serial = run(110, 0);
	CHECK(serial.Right == CLIENTS);
	CHECK(run(110, 3).Bytes == serial.Bytes);
	// Four times the world, the same players: the same traffic.
	const Outcome large = run(440, 0);
	CHECK(large.Right == CLIENTS);
	CHECK(large.Steady <= serial.Steady + serial.Steady / 20);
}

TEST_CASE("cells coming and going survive a bad link", "[replication][spatial]") {
	engine::net::LossSettings bad;
	bad.Inbound.LossChance = 0.2f;
	bad.Inbound.DuplicateChance = 0.1f;
	bad.Inbound.ReorderChance = 0.2f;
	engine::net::LossSettings back = bad;
	back.Seed = bad.Seed + 1;
	replication_wire::Wire wire({}, {}, bad, back);
	RegisterThing();
	Street street(16, 3);
	// The wire owns its stores, so the street's things are made in its world.
	for (size_t index = 0; index < street.Things.size(); index++) {
		street.Things[index] = wire.Server.Create();
		wire.Server.Set<Thing>(street.Things[index], Thing{static_cast<uint32_t>(index), 0, {}});
	}
	wire.Server.Observe<Thing>();
	street.Regroup();
	street.Attach(wire.Authority_);
	const auto at = [&](float x) {
		const InterestSource source = Near({x, 32.0f, 32.0f});
		street.Interest.Observe(wire.Handle, {&source, 1}, wire.Authority_.StatusOf(wire.Handle).Behind != 0);
		street.Interest.Freeze(wire.Tick_ + 1);
		wire.Tick();
		Drop(wire.Replica_, wire.Client);
	};
	for (int step = 0; step < 300 && !wire.Replica_.Joined(); step++)
		at(32.0f);
	REQUIRE(wire.Replica_.Joined());

	// Up the street and back twice, changing things in and out of sight.
	uint32_t value = 1'000;
	for (int step = 0; step < 480; step++) {
		const float along = std::abs(static_cast<float>(step % 240) - 120.0f) * 8.0f;
		wire.Server.Set<Thing>(
			street.Things[static_cast<size_t>(step) % street.Things.size()], Thing{value++, 0, {}}
		);
		at(along);
	}
	for (int step = 0; step < 240; step++)
		at(480.0f);

	size_t held = 0;
	for (size_t index = 0; index < street.Things.size(); index++) {
		const Entity thing = street.Things[index];
		const bool near = street.Interest.Holds(wire.Handle, {static_cast<int32_t>(index / 3), 0, 0});
		CHECK(wire.Client.Alive(thing) == near);
		if (!near || !wire.Client.Alive(thing)) continue;
		held++;
		REQUIRE(wire.Client.Get<Thing>(thing) != nullptr);
		CHECK(wire.Client.Get<Thing>(thing)->Value == wire.Server.Get<Thing>(thing)->Value);
	}
	CHECK(held == 15);
}

TEST_CASE("a group region is sent to whom it is asked for, whatever is in range", "[replication][spatial]") {
	using engine::core::CFrame;
	using engine::world::CellHold;
	using engine::world::CellSpace;
	using engine::world::GroupCell;
	// Three things in one grid cell: two in a region, and the player's own body.
	Street street(1, 3);
	const CellSpace space(GRID, {{5, {CFrame(Vector3{32.0f, 8.0f, 32.0f}), {8.0f, 8.0f, 8.0f}}}});
	const CellCoordinate region = GroupCell(5);
	const auto regroup = [&] {
		std::vector<SpatialRow> rows{
			{street.Things[0].Id, 0}, {street.Things[1].Id, 0}, {street.Things[2].Id, 1}
		};
		std::sort(rows.begin(), rows.end(), [](const SpatialRow &left, const SpatialRow &right) {
			return left.Entity < right.Entity;
		});
		street.Interest.Regroup(
			space, {{region, {region, region}, false}, {{0, 0, 0}, {{0, 0, 0}, {0, 0, 0}}, false}}, rows
		);
	};
	regroup();
	Authority authority{AuthoritySettings{}};
	street.Attach(authority);
	Viewer above(authority);
	const std::vector<InterestSource> sources{Near({32.0f, 32.0f, 32.0f})};
	const std::vector<Entity> inside{street.Things[0], street.Things[1]};
	const std::vector<Name> values{Name("spatial_interest_test.Thing")};
	uint64_t tick = 0;
	std::vector<CellHold> holds;
	Entity own;
	const auto publish = [&](bool received) {
		street.Interest.Observe(above.Handle, sources, false, holds, own);
		street.Interest.Freeze(++tick);
		authority.Publish(street.Server, tick);
		street.Server.ClearChanges();
		if (received) above.Receive(authority);
	};
	const auto settle = [&] {
		for (int step = 0; step < 8; step++)
			publish(true);
	};
	// Standing right over it is not asking for it.
	settle();
	CHECK(above.Holds(street) == std::vector<uint32_t>{2});
	CHECK_FALSE(authority.Delivered(above.Handle, inside, values));
	CHECK(authority.Delivered(above.Handle, std::vector{street.Things[2]}, values));

	CellHold hold;
	hold.Number = 5;
	hold.Group = true;
	holds.push_back(hold);
	// Sent is not yet there.
	publish(false);
	CHECK_FALSE(authority.Delivered(above.Handle, inside, values));
	above.Receive(authority);
	settle();
	CHECK(above.Holds(street) == std::vector<uint32_t>{0, 1, 2});
	CHECK(authority.Delivered(above.Handle, inside, values));
	// What changes later does not take it back.
	street.Server.Set<Thing>(street.Things[0], Thing{7, 0, {}});
	publish(false);
	CHECK(authority.Delivered(above.Handle, inside, values));
	above.Receive(authority);
	CHECK_FALSE(authority.Delivered(ClientId{9, 1}, inside, values));

	// The body that walks in and stays there when the region is let go is still
	// its player's, and nobody else's.
	own = street.Things[2];
	street.Interest.Move(1, {32.0f, 8.0f, 32.0f});
	holds.clear();
	settle();
	CHECK(above.Holds(street) == std::vector<uint32_t>{2});
	own = {};
	settle();
	CHECK(above.Holds(street).empty());
	// It leaves the region a little past the edge of it.
	street.Interest.Move(1, {40.2f, 8.0f, 32.0f});
	settle();
	CHECK(above.Holds(street).empty());
	street.Interest.Move(1, {41.0f, 8.0f, 32.0f});
	settle();
	CHECK(above.Holds(street) == std::vector<uint32_t>{2});
}

TEST_CASE("which group an entity is in is the same however it was told", "[replication][streaming]") {
	using engine::replication::SpatialRow;
	using engine::replication::SpatialRows;
	std::mt19937 random(3);
	std::map<uint64_t, uint32_t> expected;
	std::vector<SpatialRow> first;
	for (uint64_t entity = 2; entity < 4'000; entity += 2)
		first.push_back({entity, static_cast<uint32_t>(entity % 7)});
	std::shuffle(first.begin(), first.end(), random);
	for (const SpatialRow &row : first)
		expected[row.Entity] = row.Group;
	SpatialRows rows;
	rows.Assign(first);

	// Enough new entities that the short list is merged in more than once.
	for (int round = 0; round < 6; round++) {
		for (int change = 0; change < 1'000; change++) {
			const uint64_t entity = 1 + random() % 8'000;
			if (random() % 3 == 0) {
				rows.Erase(entity);
				expected.erase(entity);
			} else {
				rows.Set(entity, static_cast<uint32_t>(change));
				expected[entity] = static_cast<uint32_t>(change);
			}
		}
		for (const uint64_t stride : {1, 37}) {
			std::vector<Entity> asked;
			std::vector<std::pair<size_t, uint32_t>> wanted;
			for (uint64_t entity = 1; entity < 8'100; entity += stride) {
				const auto found = expected.find(entity);
				CHECK(
					rows.Find(entity) ==
					(found == expected.end() ? std::nullopt : std::optional(found->second))
				);
				if (found != expected.end()) wanted.emplace_back(asked.size(), found->second);
				asked.push_back(Entity{entity});
			}
			std::vector<std::pair<size_t, uint32_t>> matched;
			rows.Match(asked, [&](size_t index, uint32_t group) { matched.emplace_back(index, group); });
			std::sort(matched.begin(), matched.end());
			CHECK(matched == wanted);
		}
	}
}
