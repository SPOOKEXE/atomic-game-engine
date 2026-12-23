// What a shard shows of its neighbour: solid, in queries, never missing for a body
// that crosses, and dropped or made again when the neighbour says so.

#include <engine/core/types/Ray.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/WorldShard.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardCrossing.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Driver.hpp>
#include <engine/world/ShardTransfer.hpp>
#include <engine/world/TickExchange.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.game.shardghosts")
TEST_DEPENDS("engine.game.shardcrossing")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using namespace engine;
using namespace engine::world;

namespace {
	// Metres past the border that are shown, and how far apart the posts stand.
	constexpr float MARGIN = 40.0f;
	constexpr int POSTS = 24;
	constexpr float APART = 6.0f;

	template <class T> void Set(Store &store, Entity row, std::string_view property, const T &value) {
		REQUIRE(store.SetProperty(row, Name(property), &value, sizeof(T)));
	}

	Entity Make(Store &store, std::string_view kind, std::string_view name) {
		const Entity made = store.CreateInstance(Classes::Find(Name(kind)), name);
		REQUIRE(store.SetParent(made, scene::WorkspaceOf(store)));
		return made;
	}

	Entity Block(Store &store, std::string_view name, Vector3 at, Vector3 size, bool anchored) {
		const Entity part = Make(store, "Part", name);
		Set(store, part, "Size", size);
		Set(store, part, "Position", at);
		Set(store, part, "Anchored", anchored);
		return part;
	}

	std::string PostAt(int at) {
		return "post" + std::to_string(at);
	}
	float PostX(int at) {
		return (static_cast<float>(at - POSTS / 2) + 0.5f) * APART;
	}

	// The two halves of a town in one process, one after the other in each phase as
	// two hosts would run them.
	struct Halves {
		Driver Machine{[] {
			DriverSettings settings;
			settings.CoordinateHostTicks = true;
			return settings;
		}()};
		std::vector<WorldId> Ids;
		double Now = 1.0;

		explicit Halves(const std::function<void(Store &)> &fill) {
			const CellTable table = *CellTable::Create(Name("Town"), *ParseCellSplit("x:0"));
			game::RegisterGameClasses();
			physics::RegisterPhysicsComponents();
			uint32_t shard = 0;
			for (const char *name : {"Town", "Town~1"}) {
				WorldSettings settings;
				settings.Name = Name(name);
				settings.TickRate = 60.0;
				Ids.push_back(Machine.Worlds().Create(settings));
				REQUIRE(Ids.back().IsValid());
				(void)Machine.Worlds().Enter(Ids.back(), [&](Store &store, ecs::Scheduler &systems) {
					(void)scene::InstallServices(store);
					const Entity service = scene::WorldStreamingServiceOf(store);
					Set(store, service, "CellSize", Vector3{20.0f, 20.0f, 20.0f});
					Set(store, service, "StreamingRange", MARGIN);
					Set(store, service, "LeaveRange", MARGIN);
					Set(store, service, "Enabled", true);
					physics::PreparePhysicsWorld(store);
					scene::PrepareGravity(store);
					fill(store);
					(void)scene::AssignCells(store);
					scene::RegisterCellSimulationSystem(systems, {});
					scene::RegisterGravitySystem(systems);
					physics::RegisterPhysicsSystems(systems);
					std::string error;
					const auto opened = game::OpenWorldShard(store, table, shard, shard + 1, error);
					INFO(error);
					REQUIRE(opened.has_value());
				});
				shard++;
			}
			REQUIRE(Machine.Distribute(table, [](WorldId, const CellTable &, uint32_t, uint32_t) {
				return std::optional<uint64_t>(1);
			}));
			Machine.SetShardTransfers(scene::ShardTransfers());
		}

		void Tick(int ticks = 1) {
			for (int tick = 0; tick < ticks; tick++) {
				Now += 1.0 / 60.0;
				Machine.Tick(1.0f / 60.0f, Now);
				REQUIRE_FALSE(Machine.Statistics().TickExchangeFailed);
			}
		}
		template <class Body> auto In(size_t shard, const Body &body) {
			decltype(body(std::declval<Store &>())) out{};
			(void)Machine.Worlds().Enter(Ids[shard], [&](Store &store) { out = body(store); });
			return out;
		}
		Entity Find(size_t shard, std::string_view name) {
			return In(shard, [&](Store &store) {
				return store.FindFirstChild(scene::WorkspaceOf(store), name);
			});
		}
		// Where a shard has it, and whether that is the real one.
		struct Place {
			bool Here = false;
			bool Ghost = false;
			Vector3 At;
		};
		Place Of(size_t shard, std::string_view name) {
			return In(shard, [&](Store &store) {
				Place out;
				const Entity row = store.FindFirstChild(scene::WorkspaceOf(store), name);
				if (row == NULL_ENTITY) return out;
				out.Here = true;
				out.Ghost = scene::IsGhost(store, row);
				out.At = store.Get<scene::Transform>(row)->Frame.Position;
				return out;
			});
		}
	};
}

TEST_CASE("a border is seen through, stood on and crossed with nothing missing", "[game][shards]") {
	Halves town([](Store &store) {
		// The floor of the east is the ground of the first metres of the west.
		(void)Block(store, "floor", {10.0f, 0.0f, 10.0f}, {60.0f, 1.0f, 20.0f}, true);
		(void)Block(store, "crate", {-8.0f, 3.0f, 4.0f}, {2.0f, 2.0f, 2.0f}, false);
		// It falls past everything, sideways over the border.
		const Entity ball = Block(store, "ball", {-30.0f, 200.0f, 16.0f}, {1.0f, 1.0f, 1.0f}, false);
		Set(store, ball, "Anchored", false);
		for (int at = 0; at < POSTS; at++)
			(void)Block(store, PostAt(at), {PostX(at), 10.0f, 1.0f}, {1.0f, 4.0f, 1.0f}, true);
	});
	town.Tick(90);

	// The real floor is in the east, and the crate of the west rests on the copy.
	CHECK_FALSE(town.Of(1, "floor").Ghost);
	CHECK(town.Of(0, "floor").Ghost);
	const auto crate = town.Of(0, "crate");
	REQUIRE(crate.Here);
	CHECK_FALSE(crate.Ghost);
	CHECK(std::abs(crate.At.Y - 1.5f) < 0.1f);
	const auto other = town.Of(1, "crate");
	CHECK(other.Ghost);
	CHECK((other.At - crate.At).Magnitude() < 0.05f);
	CHECK(town.In(1, [](Store &store) {
		return scene::GhostOwnerOf(store, store.FindFirstChild(scene::WorkspaceOf(store), "crate"));
	}) == "Town");

	// Each half has the posts within the margin of its cells and no others, and a
	// ray finds them.
	for (int at = 0; at < POSTS; at++) {
		const float x = PostX(at);
		INFO(PostAt(at) << " at " << x);
		for (const size_t shard : {0u, 1u}) {
			const auto post = town.Of(shard, PostAt(at));
			const bool own = (x > 0.0f) == (shard == 1);
			CHECK(post.Here == (own || std::abs(x) <= MARGIN));
			CHECK(post.Ghost == (post.Here && !own));
			const bool hit = town.In(shard, [&](Store &store) {
				const auto found = physics::Raycast(store, {{x, 50.0f, 1.0f}, {0.0f, -1.0f, 0.0f}}, 40.0f);
				return found.has_value();
			});
			CHECK(hit == post.Here);
		}
	}

	// A ball goes from one end to the other. In every tick one shard moves it and
	// has all that is near it.
	const Entity ball = town.Find(0, "ball");
	const auto fly = [&](Store &store) {
		store.Set(ball, scene::Transform{CFrame(Vector3{-20.0f, 60.0f, 16.0f})});
		scene::Motion motion = *store.Get<scene::Motion>(ball);
		motion.Linear = {45.0f, 5.0f, 0.0f};
		motion.Angular = {};
		store.Set(ball, motion);
		return true;
	};
	(void)town.In(0, fly);
	town.Tick();
	size_t owner = 0;
	int changes = 0, twice = 0;
	float last = -1'000.0f;
	for (int tick = 0; tick < 55; tick++) {
		town.Tick();
		const Halves::Place seen[2] = {town.Of(0, "ball"), town.Of(1, "ball")};
		INFO("tick " << tick << " at " << seen[owner].At.X);
		REQUIRE(seen[0].Here);
		REQUIRE(seen[1].Here);
		// One of them has it, or it is sealed and on its way, and then both show it.
		size_t sealed = 0;
		for (const size_t shard : {0u, 1u})
			sealed += town.In(shard, [&](Store &store) { return scene::IsSealed(store, ball); }) ? 1 : 0;
		REQUIRE((seen[0].Ghost ? 0 : 1) + (seen[1].Ghost ? 0 : 1) + sealed == 1);
		const size_t now = sealed == 1 ? owner : seen[0].Ghost ? 1 : 0;
		changes += now != owner ? 1 : 0;
		owner = now;
		// It went on by a tick's way, whoever moved it.
		const float x = seen[owner].At.X;
		if (tick > 0) CHECK(std::abs(x - last - 0.75f) < 0.1f);
		last = x;
		twice += std::abs(seen[0].At.X - seen[1].At.X) > 0.8f ? 1 : 0;
		for (int at = 0; at < POSTS; at++)
			if (std::abs(PostX(at) - x) <= MARGIN) CHECK(town.Of(owner, PostAt(at)).Here);
	}
	CHECK(changes == 1);
	CHECK(owner == 1);
	CHECK(twice == 0);
	CHECK(town.Find(0, "ball") == ball);
	CHECK(town.Find(1, "ball") == ball);
}

TEST_CASE("a copy follows what its shard does to the real one", "[game][shards]") {
	Halves town([](Store &store) {
		(void)Block(store, "sign", {5.0f, 10.0f, 5.0f}, {1.0f, 1.0f, 1.0f}, true);
		(void)Block(store, "gone", {8.0f, 10.0f, 5.0f}, {1.0f, 1.0f, 1.0f}, true);
		(void)Block(store, "mine", {-5.0f, 10.0f, 5.0f}, {1.0f, 1.0f, 1.0f}, false);
	});
	town.Tick(4);
	const Entity sign = town.Find(0, "sign");
	REQUIRE(sign != NULL_ENTITY);
	REQUIRE(sign == town.Find(1, "sign"));
	(void)town.In(1, [&](Store &store) {
		Set(store, sign, "Size", Vector3{3.0f, 1.0f, 1.0f});
		ecs::AttributeValue note;
		note.Type = ecs::PropertyType::String;
		note.String = "open";
		REQUIRE(ecs::SetAttribute(store, sign, Name("note"), note));
		const Entity bulb = store.CreateInstance(Classes::Find(Name("Part")), "bulb");
		REQUIRE(store.SetParent(bulb, sign));
		store.DestroyInstance(store.FindFirstChild(scene::WorkspaceOf(store), "gone"));
		(void)Block(store, "new", {6.0f, 10.0f, 15.0f}, {1.0f, 1.0f, 1.0f}, true);
		return true;
	});
	town.Tick(24);
	CHECK_FALSE(town.Of(0, "gone").Here);
	CHECK(town.Of(0, "new").Ghost);
	CHECK(town.In(0, [&](Store &store) {
		ecs::AttributeValue note;
		const Entity bulb = store.FindFirstChild(sign, "bulb");
		return ecs::GetAttribute(store, sign, Name("note"), note) && note.String == "open" &&
			   bulb != NULL_ENTITY && scene::IsGhost(store, bulb) && store.Has<scene::Suspended>(bulb);
	}));

	// Nothing here can hold on to a copy.
	const Entity weld = town.In(0, [&](Store &store) {
		const Entity made = Make(store, "WeldConstraint", "grip");
		store.Set(
			made,
			scene::WeldConstraint{
				.Part0 = store.FindFirstChild(scene::WorkspaceOf(store), "mine"), .Part1 = sign
			}
		);
		return made;
	});
	town.Tick(2);
	CHECK(town.In(0, [&](Store &store) { return !store.Get<scene::WeldConstraint>(weld)->Enabled; }));

	// It is far away now, so it is shown no more.
	(void)town.In(1, [&](Store &store) {
		store.Set(sign, scene::Transform{CFrame(Vector3{90.0f, 10.0f, 5.0f})});
		return true;
	});
	town.Tick(8);
	CHECK_FALSE(town.Of(0, "sign").Here);
	CHECK(town.Of(1, "sign").Here);
}

TEST_CASE("copies that are damaged change nothing, and are asked for again", "[game][shards]") {
	Halves town([](Store &store) {
		for (int at = 0; at < 6; at++)
			(void)Block(
				store, PostAt(at), {3.0f + static_cast<float>(at), 10.0f, 5.0f}, {1.0f, 1.0f, 1.0f}, true
			);
		(void)Block(store, "mine", {-5.0f, 10.0f, 5.0f}, {1.0f, 1.0f, 1.0f}, true);
	});
	// Asked and answered by hand, before the first tick does it. No question is asked at
	// tick zero.
	ecs::Scheduler clock;
	for (const size_t shard : {0u, 1u})
		(void)town.In(shard, [&](Store &store) {
			clock.Tick(store, 1.0f / 60.0f);
			return true;
		});
	const auto ask = [&] {
		return town.In(0, [](Store &store) {
			std::vector<TickExchangeRequest> out;
			REQUIRE(CollectTickExchanges(store, "Town", out));
			REQUIRE(out.size() == 1);
			return out.front();
		});
	};
	const auto answer = [&](const TickExchangeRequest &request) {
		return town.In(1, [&](Store &store) { return ServeTickExchange(store, request); });
	};
	const auto apply = [&](const TickExchangeReply &reply) {
		return town.In(0, [&](Store &store) {
			(void)ApplyTickExchanges(store, {&reply, 1});
			size_t ghosts = 0;
			store.Each<const scene::ShardGhost>([&](Entity, const scene::ShardGhost &) { ghosts++; });
			return ghosts;
		});
	};
	const TickExchangeRequest request = ask();
	for (size_t size = 0; size < request.Payload.size(); size++) {
		TickExchangeRequest half = request;
		half.Payload.resize(size);
		CHECK(answer(half).Status != TickExchangeStatus::Complete);
	}
	TickExchangeRequest longer = request;
	longer.Payload.push_back(std::byte{1});
	CHECK(answer(longer).Status != TickExchangeStatus::Complete);

	const TickExchangeReply whole = answer(request);
	REQUIRE(whole.Status == TickExchangeStatus::Complete);
	for (size_t size = 0; size < whole.Payload.size(); size += 3) {
		TickExchangeReply half = whole;
		half.Payload.resize(size);
		CHECK(apply(half) == 0);
	}
	// Any one byte may be wrong. It may still read as another value, and is never
	// written over what is this shard's own.
	const Entity mine = town.Find(0, "mine");
	for (size_t at = 0; at < whole.Payload.size(); at += 5) {
		TickExchangeReply bad = whole;
		bad.Payload[at] ^= std::byte{0xFF};
		CHECK(apply(bad) <= 6);
		REQUIRE(town.Of(0, "mine").Here);
		REQUIRE_FALSE(town.Of(0, "mine").Ghost);
	}
	CHECK(town.Find(0, "mine") == mine);

	// The ticks after ask from the start and end with what is there.
	town.Tick(4);
	size_t ghosts = town.In(0, [](Store &store) {
		size_t count = 0;
		store.Each<const scene::ShardGhost>([&](Entity, const scene::ShardGhost &) { count++; });
		return count;
	});
	CHECK(ghosts == 6);
	for (int at = 0; at < 6; at++)
		CHECK(town.Of(0, PostAt(at)).Ghost);
}
