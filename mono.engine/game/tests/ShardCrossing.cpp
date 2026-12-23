// Bodies that go from shard to shard while links lose and repeat frames and hosts
// are killed at every stage of a tick.
//
// Each host is a thread with a universe of its own at the far end of a local link,
// and answers it as `mono.server` does. `mono.server` proves the same with processes.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/WorldShard.hpp>
#include <engine/parallel/Channel.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/portals/BodyIdentity.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardCrossing.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Driver.hpp>
#include <engine/world/HostLink.hpp>
#include <engine/world/TickExchangeHost.hpp>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.game.shardcrossing")
TEST_DEPENDS("engine.game.worldshard")
TEST_DEPENDS("engine.world.shardtransfer")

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
	constexpr int CRATES = 64;
	constexpr uint64_t AUTHORED = 7;
	constexpr float REACH = 9.0f;
	// Bodies a shard's spawner keeps.
	constexpr size_t MADE = 6;

	template <class T> void Set(Store &store, Entity row, std::string_view property, const T &value) {
		REQUIRE(store.SetProperty(row, Name(property), &value, sizeof(T)));
	}

	Entity Crate(Store &store, std::string_view name, Vector3 at, float speed) {
		const Entity crate = store.CreateInstance(Classes::Find(Name("Part")), name);
		(void)store.SetParent(crate, scene::WorkspaceOf(store));
		store.Set(crate, scene::Transform{CFrame(at)});
		scene::Motion motion;
		motion.Linear = {speed, 0.0f, 0.0f};
		store.Set(crate, motion);
		return crate;
	}

	// Cells of ten metres with crates on both sides of X zero. Every other crate
	// carries a second part, and every fourth a script.
	void BuildTown(Store &store) {
		scene::RegisterSceneComponents();
		scene::RegisterSceneClasses();
		(void)script::ScriptClass();
		(void)scene::InstallServices(store);
		const Entity service = scene::WorldStreamingServiceOf(store);
		Set(store, service, "CellSize", Vector3{10.0f, 10.0f, 10.0f});
		Set(store, service, "Enabled", true);
		for (int at = 0; at < CRATES; at++) {
			const float x = (at % 2 == 0 ? -1.0f : 1.0f) * (2.0f + static_cast<float>(at % 7));
			const float speed = (at % 3 == 0 ? -1.0f : 1.0f) * (30.0f + static_cast<float>(at) * 0.5f);
			const Entity crate = Crate(
				store, "crate" + std::to_string(at), {x, 5.0f, static_cast<float>(at % 9) + 0.5f}, speed
			);
			store.Set(crate, scene::BodyIdentity{{AUTHORED, static_cast<uint64_t>(at) + 1}, 1});
			if (at % 2 == 0) {
				const Entity lid = store.CreateInstance(Classes::Find(Name("Part")), "lid");
				(void)store.SetParent(lid, crate);
			}
			if (at % 4 == 0)
				(void)store.SetParent(store.CreateInstance(Classes::Find(Name("Script")), "brain"), crate);
		}
		(void)scene::AssignCells(store);
	}

	// One body as one shard ticked it.
	struct Seen {
		scene::BodyKey Key;
		Entity Body;
		bool Whole = false;
	};
	using Census = std::map<std::string, std::vector<Seen>>;

	// Moves every body that runs and turns it round at the ends, makes some and
	// destroys the oldest of those, and writes down who is here.
	void AddSystems(ecs::Scheduler &systems, std::function<void(Store &)> count) {
		scene::RegisterCellSimulationSystem(systems, {});
		systems.Add("test.move", ecs::Phase::Simulation, [](Store &store) {
			const float delta = store.Time().Delta;
			std::vector<std::pair<Entity, scene::Motion>> moving;
			store.Query<const scene::Motion>().Without<scene::Suspended>().Each(
				[&](Entity body, const scene::Motion &motion) { moving.emplace_back(body, motion); }
			);
			for (auto &[body, motion] : moving) {
				if (store.ParentOf(body) != scene::WorkspaceOf(store)) continue;
				scene::Transform placed = *store.Get<scene::Transform>(body);
				placed.Frame.Position = placed.Frame.Position + motion.Linear * delta;
				store.Set(body, placed);
				if (std::abs(placed.Frame.Position.X) < REACH ||
					(placed.Frame.Position.X > 0.0f) != (motion.Linear.X > 0.0f))
					continue;
				motion.Linear.X = -motion.Linear.X;
				store.Set(body, motion);
			}
			const auto *shard = store.Resource<scene::WorldShard>();
			if (shard == nullptr || store.Time().Tick % 8 != 0) return;
			std::vector<Entity> made;
			store.Each<const scene::BodyIdentity>([&](Entity body, const scene::BodyIdentity &identity) {
				if (identity.Key.High != AUTHORED && !scene::IsGhost(store, body)) made.push_back(body);
			});
			for (size_t at = 0; at + MADE < made.size(); at++)
				store.DestroyInstance(made[at]);
			const float side = shard->IsHome() ? -1.0f : 1.0f;
			const Entity body = Crate(store, "made", {side * 3.0f, 5.0f, 5.0f}, -side * 20.0f);
			scene::BodyIdentity identity;
			(void)scene::EnsureBodyIdentity(store, body, identity);
		});
		systems.Add("test.count", ecs::Phase::PostSimulation, std::move(count));
	}

	enum class Stage { Settle, Begin, Round, End };

	struct Shared {
		std::mutex Lock;
		std::map<uint64_t, Census> Frames;
	};

	// A host on a thread of its own.
	struct Host {
		// arch-waiver ecs-copy: the rig outlives every host.
		Shared &Seen_;
		std::atomic<bool> Stop = false;
		std::atomic<bool> Gone = false;
		// The stage of the next tick to die in, and whether that is after the command
		// was carried out and before it was answered.
		std::atomic<int> DieAt = -1;
		std::atomic<bool> DieAfter = false;
		// Lose or repeat one command in so many. Zero never does.
		std::atomic<uint32_t> LoseEvery = 0;
		std::atomic<uint32_t> RepeatEvery = 0;
		std::thread Thread;

		Host(Shared &shared, std::unique_ptr<parallel::Channel> channel, std::string name) : Seen_(shared) {
			Thread = std::thread([this, name, far = std::move(channel)]() mutable {
				Run(HostLink(std::move(far), Name(name)));
				Gone = true;
			});
		}
		~Host() {
			Stop = true;
			Thread.join();
		}

		static Stage StageOf(TickExchangeOperation operation) {
			switch (operation) {
			case TickExchangeOperation::Settle:
				return Stage::Settle;
			case TickExchangeOperation::Begin:
				return Stage::Begin;
			case TickExchangeOperation::End:
				return Stage::End;
			default:
				return Stage::Round;
			}
		}

		void Run(HostLink link) {
			Universe worlds;
			TickExchangeHost exchange(worlds);
			uint64_t frameNow = 0;
			Census census;
			exchange.SetShardOpener([&](WorldId world, const CellTable &table, uint32_t shard, uint32_t block) {
				std::optional<uint64_t> authored;
				(void)worlds.Enter(world, [&](Store &store) {
					std::string error;
					authored = game::OpenWorldShard(store, table, shard, block, error);
				});
				return authored;
			});
			exchange.SetShardTransfers(scene::ShardTransfers());
			const auto prepare = [&](WorldId world, bool build) {
				(void)worlds.Enter(world, [&](Store &store, ecs::Scheduler &systems) {
					if (build) BuildTown(store);
					AddSystems(systems, [&census](Store &live) {
						std::vector<Seen> &seen = census[std::string(live.Name())];
						seen.clear();
						live.Each<const scene::BodyIdentity>(
							[&](Entity body, const scene::BodyIdentity &identity) {
								if (scene::IsGhost(live, body)) return;
								const bool lid = identity.Key.High == AUTHORED && identity.Key.Low % 2 == 1;
								seen.push_back(
									{identity.Key,
									 body,
									 live.ParentOf(body) == scene::WorkspaceOf(live) &&
										 !lid == (live.FindFirstChild(body, "lid") == NULL_ENTITY)}
								);
							}
						);
					});
				});
			};
			CheckpointAssembly arriving;
			std::map<Name, uint64_t> savedAt;
			std::vector<HostFrame> frames;
			uint32_t commands = 0;
			while (!Stop && link.Connected()) {
				link.Wait(std::chrono::milliseconds(1));
				frames.clear();
				link.Receive(frames);
				for (HostFrame &frame : frames) {
					if (frame.Signal == HostSignal::Checkpoint) {
						(void)arriving.Add(std::move(frame.Piece));
						continue;
					}
					if (frame.Signal == HostSignal::Grant) {
						WorldId id;
						if (frame.Tick == 0) {
							WorldSettings settings;
							settings.Name = frame.World;
							settings.TickRate = 60.0;
							id = worlds.Create(settings);
						} else {
							const Checkpoint saved = arriving.Take();
							core::ByteReader reader(saved.State);
							id = worlds.LoadWorld(reader, frame.World);
						}
						if (id.IsValid()) prepare(id, frame.Tick == 0);
						link.AnswerGrant(frame.World, id.IsValid(), frame.Tick, 4000);
						continue;
					}
					if (frame.Signal != HostSignal::TickExchangeCommand) continue;
					const TickExchangeCommand &command = frame.ExchangeCommand;
					const bool dies = DieAt == static_cast<int>(StageOf(command.Operation));
					if (dies && !DieAfter) return;
					commands++;
					const bool loses = LoseEvery != 0 && commands % LoseEvery == 0;
					// Half of what is lost is the question, and half the answer.
					if (loses && commands / LoseEvery % 2 == 0) continue;
					if (command.Operation == TickExchangeOperation::Begin) census.clear();
					frameNow = command.Frame;
					HostFrame answer;
					answer.Signal = HostSignal::TickExchangeResult;
					answer.ExchangeResult = exchange.Handle(command);
					const bool repeats = RepeatEvery != 0 && commands % RepeatEvery == 0;
					if (repeats) {
						const TickExchangeResult again = exchange.Handle(command);
						if (again.Success != answer.ExchangeResult.Success) std::abort();
					}
					if (command.Operation == TickExchangeOperation::End && answer.ExchangeResult.Success) {
						const std::lock_guard lock(Seen_.Lock);
						Census &all = Seen_.Frames[frameNow];
						for (auto &[world, seen] : census)
							all[world] = seen;
					}
					if (dies) return;
					if (loses) continue;
					link.Send(answer);
					if (repeats) link.Send(answer);
					if (command.Operation != TickExchangeOperation::End) continue;
					for (const WorldId id : worlds.Worlds()) {
						const uint64_t tick = worlds.StatisticsOf(id).Ticks;
						uint64_t &last = savedAt[worlds.NameOf(id)];
						if (tick < last + 10) continue;
						last = tick;
						core::ByteWriter writer;
						if (!worlds.SaveWorld(id, writer)) std::abort();
						Checkpoint whole{worlds.NameOf(id), tick, writer.TakeBytes()};
						(void)worlds.Enter(id, [&](Store &store) {
							whole.Applied = store.Resource<scene::WorldShard>()->Applied;
						});
						for (uint64_t at = 0; at < whole.State.size(); at += CHECKPOINT_PIECE_BYTES)
							link.SendCheckpoint(CutCheckpoint(whole, at));
					}
				}
				link.Heartbeat(commands);
			}
		}
	};

	struct Rig {
		Shared Counted;
		std::map<std::string, std::unique_ptr<Host>> Hosts;
		double Now = 1.0;
		int Joined = 0;
		uint32_t LoseEvery = 0, RepeatEvery = 0;
		// Ticks in which every shard ran, and what was wrong in any.
		int Whole = 0;
		int Ticks = 0;
		int Failed = 0;
		std::string Wrong;
		Driver Machine{Settings()};

		static DriverSettings Settings() {
			DriverSettings settings;
			settings.Placement.OnJoin = true;
			settings.Placement.GatherHosts = 2;
			settings.Placement.LossLimit = 1'000;
			settings.Hosts.HeartbeatSeconds = 10'000.0;
			settings.Hosts.GrantSeconds = 10'000.0;
			settings.CoordinateHostTicks = true;
			settings.TickExchangeSeconds = 2.0;
			return settings;
		}

		Rig() {
			REQUIRE(Machine.Distribute(*CellTable::Create(Name("Town"), *ParseCellSplit("x:0")), {}));
			Machine.SetShardTransfers(scene::ShardTransfers());
			WorldSettings town, other;
			town.Name = Name("Town");
			other.Name = Name("Town~1");
			town.TickRate = other.TickRate = 60.0;
			REQUIRE(Machine.Start({town, other}) == 0);
		}

		void Join() {
			const std::string name = "host" + std::to_string(++Joined);
			auto [near, far] = parallel::MakeLocalChannel();
			REQUIRE(Machine.Hosts().Join(HostJoin{Name(name), 1, "10.0.0.1"}, std::move(near), Now));
			auto host = std::make_unique<Host>(Counted, std::move(far), name);
			host->LoseEvery = LoseEvery;
			host->RepeatEvery = RepeatEvery;
			Hosts[name] = std::move(host);
		}

		// The host that runs a shard, or null.
		Host *RunsOn(uint32_t shard) {
			const auto place = Machine.Shards().at(shard);
			const auto host = Hosts.find(std::string(place.Host.Text()));
			return host == Hosts.end() || host->second->Gone ? nullptr : host->second.get();
		}

		void Check(const Census &census, bool authored) {
			std::set<std::pair<uint64_t, uint64_t>> keys;
			std::set<uint64_t> handles;
			size_t found = 0;
			for (const auto &[world, bodies] : census) {
				for (const Seen &seen : bodies) {
					if (!keys.insert({seen.Key.High, seen.Key.Low}).second)
						Wrong = "a body is live twice: " + std::to_string(seen.Key.Low);
					if (!handles.insert(seen.Body.Id).second) Wrong = "a handle is live twice";
					if (!seen.Whole) Wrong = "a body came without what it carries";
					found += seen.Key.High == AUTHORED ? 1 : 0;
				}
			}
			if (authored && found != CRATES)
				Wrong = std::to_string(found) + " of " + std::to_string(CRATES) + " bodies are live";
		}

		// Ticks until every shard ran in `count` ticks, joining hosts as they go.
		void Tick(int count, bool authored = true) {
			const int goal = Whole + count;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
			while (Whole < goal && Wrong.empty()) {
				if (std::chrono::steady_clock::now() > deadline) {
					Wrong = "the shards do not tick: " + std::to_string(Ticks) + " driver ticks, " +
							std::to_string(Failed) + " failed, " + std::to_string(Whole) + " whole";
					break;
				}
				size_t alive = 0;
				for (const auto &[name, host] : Hosts)
					alive += host->Gone ? 0 : 1;
				for (; alive < 3; alive++)
					Join();
				// The settled time of a checkpoint passes in thirty ticks.
				Now += 2.0;
				Machine.Tick(1.0f / 60.0f, Now);
				Ticks++;
				Failed += Machine.Statistics().TickExchangeFailed ? 1 : 0;
				std::map<uint64_t, Census> frames;
				{
					const std::lock_guard lock(Counted.Lock);
					frames.swap(Counted.Frames);
				}
				if (Machine.Statistics().TickExchangeFailed || frames.empty()) continue;
				const Census &census = frames.rbegin()->second;
				Check(census, authored && census.size() == 2);
				if (census.size() == 2) Whole++;
			}
		}

		uint64_t Crossings() const {
			return Machine.TransfersOf(Name("Town"))->Sequence();
		}
	};
}

TEST_CASE("a thousand crossings with loss, repeats and killed hosts keep every body once", "[game][shards]") {
	Rig rig;
	rig.LoseEvery = 1'201;
	rig.RepeatEvery = 5;
	rig.Tick(60);
	INFO(rig.Wrong);
	REQUIRE(rig.Wrong == "");

	int killed = 0;
	for (const uint32_t shard : {0u, 1u}) {
		for (const Stage stage : {Stage::Settle, Stage::Begin, Stage::Round, Stage::End}) {
			for (const bool after : {false, true}) {
				Host *host = rig.RunsOn(shard);
				REQUIRE(host != nullptr);
				host->DieAfter = after;
				host->DieAt = static_cast<int>(stage);
				// Long enough for the shard that comes back to trust its checkpoint.
				rig.Tick(40);
				INFO("shard " << shard << " stage " << static_cast<int>(stage) << " after " << after);
				CHECK(rig.Wrong == "");
				REQUIRE(rig.Wrong == "");
				CHECK(host->Gone);
				killed++;
			}
		}
	}
	CHECK(killed == 16);
	CHECK(rig.Crossings() >= 1'000);
	// Both have newer checkpoints than nearly all of it.
	const ShardTransferLog &log = *rig.Machine.TransfersOf(Name("Town"));
	CHECK(log.Entries() < log.Sequence() / 2);
}

TEST_CASE("a set crosses whole, and what cannot is put back where it was", "[game][shards]") {
	const CellTable table = *CellTable::Create(Name("Town"), *ParseCellSplit("x:0"));
	Store home("Town"), other("Town~1");
	std::string error;
	ecs::Scheduler systems;
	scene::RegisterCellSimulationSystem(systems, {});
	Entity first, second, weld, anchored, stuck, rope;
	uint32_t shard = 0;
	for (Store *store : {&home, &other}) {
		BuildTown(*store);
		first = Crate(*store, "first", {-3.0f, 5.0f, 5.0f}, 0.0f);
		second = Crate(*store, "second", {-5.0f, 5.0f, 5.0f}, 0.0f);
		stuck = Crate(*store, "stuck", {-3.0f, 5.0f, 8.0f}, 0.0f);
		anchored = store->CreateInstance(Classes::Find(Name("Part")), "post");
		REQUIRE(store->SetParent(anchored, scene::WorkspaceOf(*store)));
		store->Set(anchored, scene::Transform{CFrame(Vector3{-7.0f, 5.0f, 8.0f})});
		weld = store->CreateInstance(Classes::Find(Name("WeldConstraint")), "weld");
		REQUIRE(store->SetParent(weld, scene::WorkspaceOf(*store)));
		store->Set(weld, scene::WeldConstraint{.Part0 = first, .Part1 = second});
		rope = store->CreateInstance(Classes::Find(Name("WeldConstraint")), "rope");
		REQUIRE(store->SetParent(rope, scene::WorkspaceOf(*store)));
		store->Set(rope, scene::WeldConstraint{.Part0 = stuck, .Part1 = anchored});
		(void)scene::AssignCells(*store);
		REQUIRE(game::OpenWorldShard(*store, table, shard, shard + 1, error).has_value());
		shard++;
	}
	const auto callbacks = scene::ShardTransfers();
	const auto offers = [&](int ticks) {
		std::vector<ShardOffer> out;
		for (int tick = 0; tick < ticks && out.empty(); tick++) {
			systems.Tick(home, 1.0f / 60.0f);
			callbacks.Offer(home, shard_transfer_limits::OFFER_BYTES, out);
		}
		return out;
	};
	CHECK(offers(8).empty());
	home.Set(first, scene::Transform{CFrame(Vector3{4.0f, 5.0f, 5.0f})});
	home.Set(second, scene::Transform{CFrame(Vector3{2.0f, 5.0f, 5.0f})});
	home.Set(stuck, scene::Transform{CFrame(Vector3{4.0f, 5.0f, 8.0f})});
	const std::string label = "still here";
	ecs::AttributeValue note;
	note.Type = ecs::PropertyType::String;
	note.String = label;
	REQUIRE(ecs::SetAttribute(home, first, Name("note"), note));
	std::vector<ShardOffer> out = offers(4);
	REQUIRE(out.size() == 1);
	CHECK(out[0].To == 1);
	CHECK(out[0].Handles == std::vector<uint64_t>{first.Id, second.Id, weld.Id});
	CHECK(scene::IsGhost(home, first));
	CHECK(home.ClassOf(stuck).IsValid());
	CHECK(callbacks.Check(out[0]));

	// Nobody took it, so it is back as it was, stops there and is offered later on.
	callbacks.Release(home);
	CHECK(home.ParentOf(first) == scene::WorkspaceOf(home));
	CHECK(offers(4).empty());
	CHECK(home.Has<scene::Suspended>(first));
	CHECK(home.Has<scene::Suspended>(stuck));
	out = offers(64);
	REQUIRE(out.size() == 1);

	// What the bytes do not hold, what they hold and nobody named, and half of them.
	ShardOffer wrong = out[0];
	wrong.Handles.push_back(anchored.Id);
	CHECK_FALSE(callbacks.Check(wrong));
	wrong.Handles = {first.Id, second.Id};
	CHECK_FALSE(callbacks.Check(wrong));
	for (size_t size = 0; size < out[0].Payload.size(); size += 7) {
		wrong = out[0];
		wrong.Payload.resize(size);
		CHECK_FALSE(callbacks.Check(wrong));
	}

	const ShardTransfer left{"Town", 1, false, out[0].Handles, {}};
	const ShardTransfer came{"Town~1", 1, true, out[0].Handles, out[0].Payload};
	REQUIRE(callbacks.Take(home, left));
	REQUIRE(callbacks.Take(other, came));
	CHECK(callbacks.Applied(home) == 1);
	CHECK(callbacks.Applied(other) == 1);
	CHECK(scene::IsGhost(home, first));
	REQUIRE(other.ClassOf(first).IsValid());
	CHECK(other.Get<scene::WeldConstraint>(weld)->Part1 == second);
	CHECK(other.ParentOf(second) == scene::WorkspaceOf(other));
	CHECK_FALSE(other.Has<scene::Suspended>(first));
	ecs::AttributeValue read;
	CHECK(ecs::GetAttribute(other, first, Name("note"), read));
	CHECK(read.String == label);
	CHECK(other.Get<scene::CellMember>(first)->Home == CellCoordinate{0, 0, 0});
	// The handles are the same instances on the way back.
	core::ByteWriter saved;
	REQUIRE(home.Save(saved));
	Store back("Town");
	core::ByteReader reader(saved.Bytes());
	REQUIRE(back.Load(reader));
	REQUIRE(callbacks.Take(back, ShardTransfer{"Town", 2, true, out[0].Handles, out[0].Payload}));
	CHECK(back.ClassOf(first).IsValid());
	CHECK(callbacks.Applied(back) == 2);

	// Regions made later in two shards never have one number.
	std::set<uint32_t> numbers;
	for (Store *store : {&home, &other}) {
		for (int at = 0; at < 3; at++) {
			const Entity region = store->CreateInstance(Classes::Find(Name("StreamingRegion")), "tent");
			REQUIRE(store->SetParent(region, scene::WorkspaceOf(*store)));
			REQUIRE(scene::NumberRegions(*store));
			const uint32_t number = store->Get<scene::StreamingRegion>(region)->Number;
			CHECK(number != 0);
			CHECK(numbers.insert(number).second);
		}
	}
}

TEST_CASE("a shard that starts from the file has nothing that is another shard's", "[game][shards]") {
	Rig rig;
	rig.Tick(40);
	REQUIRE(rig.Wrong == "");
	// Lost twice at once, so the checkpoint that did not hold is not tried again.
	for (int at = 0; at < 2; at++) {
		Host *host = rig.RunsOn(1);
		REQUIRE(host != nullptr);
		host->DieAt = static_cast<int>(Stage::End);
		rig.Tick(3, false);
	}
	// What had come to it is lost with it, and nothing is there twice.
	rig.Tick(60, false);
	CHECK(rig.Wrong == "");
}
