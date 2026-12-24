// Cross-world wormholes: the network rows of the Traversal table in
// `docs/system-plans/wormholes.md`, on the portal transfer protocol.
//
// Two worlds, `near` and `far`, each own one real mouth and a stand-in for the
// other's, laid out in one shared frame: near's real mouth at the origin, far's
// 100 studs along X. A ball rolled through near's mouth rides the throat,
// hands off at the authority band, and leaves far's mouth. A test link carries
// the transfer channel with a round trip, jitter, loss, duplicates and reorder,
// all deterministic. Every tick counts the live copies of the body across both
// worlds, which is what a remote observer could ever be shown. The worlds tick
// inline or on worker lanes.

#include "WalkCharacters.hpp"

#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/parallel/ProcessChannel.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/portals/BodyIdentity.hpp>
#include <engine/scene/portals/PortalTransfer.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/PortalObservation.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/HostLink.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.script.wormholetransfer")
TEST_DEPENDS("engine.script.portaltransfer")
TEST_DEPENDS("engine.physics.wormholes")

using namespace engine;

namespace {
	constexpr std::string_view CHANNEL = "engine.portal.transfer";
	const core::Vector3 NEAR_MOUTH{0.0f, 0.0f, 0.0f};
	const core::Vector3 FAR_MOUTH{100.0f, 0.0f, 0.0f};

	// How the link between the two worlds misbehaves. Loss and duplicates are
	// chosen by message sequence, so a run is reproducible.
	struct Impairment {
		int RoundTripMilliseconds = 0;
		int JitterMilliseconds = 0;
		int LossPercent = 0;
		bool Duplicate = false;
		bool Reorder = false;
		// Moves which messages are lost.
		uint64_t Seed = 0;
		// When nothing gets through at all, in either direction. Set by `Worlds::Cut`.
		double CutFrom = 0.0;
		double CutUntil = 0.0;

		// Delay for one message, half the round trip plus jitter on alternate ones.
		double Delay(uint64_t sequence) const {
			const double oneWay = RoundTripMilliseconds / 2000.0;
			const double jitter = (sequence & 1) != 0 ? JitterMilliseconds / 1000.0 : 0.0;
			return oneWay + jitter;
		}

		bool Lost(uint64_t sequence) const {
			return LossPercent > 0 &&
				   ((sequence + Seed) * 37 + 11) % 100 < static_cast<uint64_t>(LossPercent);
		}
	};

	// One message held by the link until it is due.
	struct InFlight {
		double Due = 0.0;
		uint64_t Sequence = 0;
		core::Name Target;
		world::Delivery Message;
	};

	// The two worlds, their mouths, and the link between them.
	// Worker lanes for a threaded run; none for an inline one.
	struct Lanes {
		bool Started = false;
		explicit Lanes(bool threaded) : Started(threaded) {
			if (Started) parallel::Jobs::Start(2);
		}
		~Lanes() {
			if (Started) parallel::Jobs::Stop();
		}
	};

	world::UniverseSettings Threading(bool threaded) {
		world::UniverseSettings settings;
		if (!threaded) settings.Mode = world::ExecutionMode::WorldSerial;
		// Every batch goes to the lanes, however small the worlds.
		settings.WorldParallelFloorMilliseconds = 0;
		return settings;
	}

	struct Worlds {
		world::Universe Universe;
		world::WorldId Near;
		world::WorldId Far;
		Impairment Link;
		script::PortalTransferDurability Durability;
		// Character controllers step humanoids, for a walking player.
		bool Characters = false;
		double Seconds = 0.0;
		double Step = 1.0 / 60.0;
		uint64_t Sent = 0;
		uint64_t Dropped = 0;
		uint64_t Duplicated = 0;
		uint64_t Reordered = 0;
		std::vector<InFlight> Flight;
		// Taken from each world's outbox in its Replication phase, which may run
		// on a worker lane.
		std::mutex TakenLock;
		std::vector<world::Envelope> Taken;

		Worlds(
			int framesPerSecond,
			Impairment link,
			bool farStandInFirst,
			script::PortalTransferDurability durability = script::PortalTransferDurability::InMemoryOnly,
			const world::UniverseSettings &settings = Threading(false),
			bool characters = false
		)
			: Universe(settings), Link(link), Durability(durability), Characters(characters) {
			scene::RegisterSceneClasses();
			script::RegisterPortalTransferComponents();
			Step = 1.0 / framesPerSecond;
			Near = Create("near", framesPerSecond, 101);
			Far = Create("far", framesPerSecond, 202);
			AuthorNear();
			Universe.Enter(Far, [&](ecs::Store &store) { AuthorFar(store, farStandInFirst); });
			Tick(3);
		}

		// Everything a world here runs: physics without gravity, wormholes, and
		// transfers under `incarnation`.
		static void Install(
			ecs::Store &store,
			ecs::Scheduler &scheduler,
			uint64_t incarnation,
			script::PortalTransferDurability durability,
			bool characters
		) {
			store.AskHooks(core::HookConsumer::Host, core::HookFamily::Replication);
			scene::InstallServices(store);
			store.SetResource(scene::Gravity{core::Vector3{}});
			physics::PreparePhysicsWorld(store);
			REQUIRE(script::ConfigurePortalTransfers(store, incarnation, false, durability));
			script::RegisterTeleportAdmission(scheduler);
			scheduler.Add("test.previous", ecs::Phase::PreSimulation, scene::CapturePreviousTransforms);
			physics::RegisterPhysicsSystems(scheduler);
			// The character systems install the wormhole systems themselves.
			if (characters) {
				physics::RegisterCharacterSystems(scheduler);
				scheduler.Add(
					"test.walk",
					ecs::Phase::PreSimulation,
					script_test::WalkCharacters,
					ecs::SystemOrder{{}, {}, {}, {"character.link"}}
				);
			} else
				physics::RegisterWormholeSystems(scheduler);
		}

		// Far authors its half either way round, so both side orders are covered.
		static void AuthorFar(ecs::Store &store, bool farStandInFirst) {
			const ecs::Entity first = Mouth(store, farStandInFirst ? NEAR_MOUTH : FAR_MOUTH);
			const ecs::Entity second = Mouth(store, farStandInFirst ? FAR_MOUTH : NEAR_MOUTH);
			const ecs::Entity real = farStandInFirst ? second : first;
			const ecs::Entity standIn = farStandInFirst ? first : second;
			Pair(store, real, standIn, "near", farStandInFirst);
		}

		void AuthorNear() {
			Universe.Enter(Near, [&](ecs::Store &store) {
				const ecs::Entity real = Mouth(store, NEAR_MOUTH);
				const ecs::Entity standIn = Mouth(store, FAR_MOUTH);
				Pair(store, real, standIn, "far", false);
			});
		}

		// Near's process restarts: a fresh world from the authored scene, with a
		// new transfer incarnation.
		void RestartNear(uint64_t incarnation) {
			REQUIRE(Universe.Destroy(Near) == world::WorldStatus::Ok);
			Near = Create("near", static_cast<int>(std::lround(1.0 / Step)), incarnation);
			AuthorNear();
		}

		world::WorldId Create(const char *name, int framesPerSecond, uint64_t incarnation) {
			world::WorldSettings settings;
			settings.Name = core::Name(name);
			settings.TickRate = framesPerSecond;
			const world::WorldId id = Universe.Create(settings);
			Universe.Enter(id, [&](ecs::Store &store, ecs::Scheduler &scheduler) {
				Install(store, scheduler, incarnation, Durability, Characters);
				scheduler.Add(
					"test.link",
					ecs::Phase::Replication,
					[this](ecs::Store &world) {
						auto &pending = world.ResourceMutable<world::Outbox>()->Pending;
						std::erase_if(pending, [&](const world::Envelope &envelope) {
							if (envelope.Bus != world::BusKind::Channel || envelope.Key.Text() != CHANNEL ||
								!envelope.Target.IsValid())
								return false;
							const std::lock_guard lock(TakenLock);
							Taken.push_back(envelope);
							// The universe stamps the sender at its barrier, which this skips.
							Taken.back().From = core::Name(world.Name());
							return true;
						});
					},
					ecs::SystemOrder{{}, {}, {}, {"portal.transfer.motion"}}
				);
			});
			return id;
		}

		static ecs::Entity Mouth(ecs::Store &store, core::Vector3 position) {
			const ecs::Entity mouth =
				store.CreateInstance(ecs::Classes::Find(core::Name("Wormhole")), "Mouth");
			store.Set(mouth, scene::Transform{core::CFrame{position}});
			// A mouth outside Workspace is inactive, as in Roblox.
			store.SetParent(mouth, scene::WorkspaceOf(store));
			return mouth;
		}

		// The real mouth names the stand-in and the world; with `mutual` the
		// stand-in names the real mouth too, so the lower id becomes side A.
		static void
		Pair(ecs::Store &store, ecs::Entity real, ecs::Entity standIn, const char *world, bool mutual) {
			REQUIRE(store.SetProperty(real, core::Name("Destination"), &standIn, sizeof(standIn)));
			if (mutual) REQUIRE(store.SetProperty(standIn, core::Name("Destination"), &real, sizeof(real)));
			auto &mouth = *store.GetMutable<scene::Wormhole>(real);
			mouth.DestinationWorld = core::Name(world);
			mouth.Shape = scene::WormholeShape::Sphere;
			mouth.Size = {0.6f, 0.6f, 0.6f};
			mouth.Depth = 0.15f;
			mouth.Softness = 0.05f;
		}

		// Moves this tick's taken messages onto the link and delivers the due ones.
		void Carry() {
			// The worlds put them there as each ran, which on worker lanes is a race.
			// A message's number decides what the link does to it, so they are
			// numbered by world, and a run is the same however busy the machine is.
			std::ranges::stable_sort(Taken, {}, [](const world::Envelope &envelope) {
				return envelope.From.Text();
			});
			for (const world::Envelope &envelope : Taken) {
				const uint64_t sequence = Sent++;
				if (Link.Lost(sequence) || (Seconds >= Link.CutFrom && Seconds < Link.CutUntil)) {
					++Dropped;
					continue;
				}
				world::Delivery delivery;
				delivery.Bus = world::BusKind::Channel;
				delivery.Key = envelope.Key;
				delivery.From = envelope.From;
				delivery.Payload = envelope.Payload;
				Flight.push_back({Seconds + Link.Delay(sequence), sequence, envelope.Target, delivery});
				if (Link.Duplicate && sequence % 5 == 2) {
					Flight.push_back(Flight.back());
					Flight.back().Due += Step;
					++Duplicated;
				}
			}
			Taken.clear();
			std::vector<InFlight> due;
			std::erase_if(Flight, [&](const InFlight &message) {
				if (message.Due > Seconds + 1e-9) return false;
				due.push_back(message);
				return true;
			});
			if (Link.Reorder && due.size() > 1) {
				std::reverse(due.begin(), due.end());
				Reordered += due.size() - 1;
			}
			for (const InFlight &message : due)
				REQUIRE(Universe.Deliver(message.Target, message.Message));
		}

		// Cuts the link from now on. What is on its way is lost too.
		void Cut(double seconds) {
			Link.CutFrom = Seconds;
			Link.CutUntil = Seconds + seconds;
			Dropped += Flight.size();
			Flight.clear();
		}

		void Tick(int count = 1) {
			for (int index = 0; index < count; ++index) {
				Universe.Tick(static_cast<float>(Step));
				Seconds += Step;
				Carry();
			}
		}

		// A ball rolled at near's mouth from in front of it.
		ecs::Entity Ball(core::Vector3 position, core::Vector3 velocity) {
			ecs::Entity ball;
			Universe.Enter(Near, [&](ecs::Store &store) {
				scene::PartDesc desc;
				desc.Frame = core::CFrame{position};
				desc.Size = core::Vector3{0.2f, 0.2f, 0.2f};
				desc.Shape = scene::ShapeKind::Sphere;
				desc.Simulated = true;
				ball = scene::MakePart(store, desc);
				store.SetParent(ball, scene::WorkspaceOf(store));
				store.Set(ball, scene::Motion{velocity, {}});
				scene::BodyIdentity identity;
				REQUIRE(scene::EnsureBodyIdentity(store, ball, identity));
			});
			return ball;
		}

		// Every live copy of the body with this identity, in both worlds.
		struct Copy {
			world::WorldId World;
			ecs::Entity Entity;
		};
		std::vector<Copy> Copies(const scene::BodyIdentity &identity) {
			std::vector<Copy> copies;
			for (const world::WorldId world : {Near, Far})
				Universe.Enter(world, [&](ecs::Store &store) {
					store.Each<const scene::BodyIdentity>([&](ecs::Entity entity,
															  const scene::BodyIdentity &found) {
						if (found.Key == identity.Key) copies.push_back({world, entity});
					});
				});
			return copies;
		}

		scene::BodyIdentity IdentityOf(ecs::Entity ball) {
			scene::BodyIdentity identity;
			Universe.Enter(Near, [&](ecs::Store &store) {
				identity = *store.Get<scene::BodyIdentity>(ball);
			});
			return identity;
		}

		std::vector<script::PortalTransferReceipt> Receipts(world::WorldId world) {
			std::vector<script::PortalTransferReceipt> receipts;
			Universe.Enter(world, [&](ecs::Store &store) {
				receipts = script::PortalTransferReceipts(store);
			});
			return receipts;
		}

		size_t Crossings(world::WorldId world, scene::WormholeCrossingKind kind) {
			size_t count = 0;
			Universe.Enter(world, [&](ecs::Store &store) {
				if (const auto *log = store.Resource<scene::WormholeCrossingLog>())
					for (const auto &event : log->Events)
						count += event.Kind == kind ? 1 : 0;
			});
			return count;
		}
	};

	// What one copy looked like on one tick.
	struct Seen {
		bool Riding = false;
		bool Sealed = false;
		double W = 0.0;
		core::Vector3 Position;
		std::optional<core::Vector3> Velocity;
	};

	Seen Look(Worlds &worlds, const Worlds::Copy &copy) {
		Seen seen;
		worlds.Universe.Enter(copy.World, [&](ecs::Store &store) {
			seen.Position = store.Get<scene::Transform>(copy.Entity)->Frame.Position;
			if (const auto *rider = store.Get<scene::WormholeRider>(copy.Entity)) {
				seen.Riding = true;
				seen.Sealed = rider->Sealed;
				seen.W = rider->Position[3];
			}
			if (const auto *motion = store.Get<scene::Motion>(copy.Entity)) seen.Velocity = motion->Linear;
		});
		return seen;
	}

	size_t
	Count(const std::vector<script::PortalTransferReceipt> &receipts, script::PortalTransferStage stage) {
		return static_cast<size_t>(std::count_if(receipts.begin(), receipts.end(), [&](const auto &receipt) {
			return receipt.Stage == stage;
		}));
	}
}

TEST_CASE(
	"a body walks through a cross-world wormhole at every frame rate and link condition",
	"[script][wormhole][slow]"
) {
	const int framesPerSecond = GENERATE(30, 60, 144, 240);
	const int roundTrip = GENERATE(0, 50, 150, 300);
	const int jitter = GENERATE(0, 30);
	const int loss = GENERATE(0, 1, 5);
	const bool disorder = GENERATE(false, true);
	const bool threaded = GENERATE(false, true);
	// Far's half authored either way round; alternated, not crossed, with the link.
	const bool farStandInFirst = ((roundTrip / 50 + loss + jitter) & 1) != 0;
	const Impairment link{roundTrip, jitter, loss, disorder, disorder};
	INFO(
		"fps " << framesPerSecond << " rtt " << roundTrip << " jitter " << jitter << " loss " << loss
			   << " duplicate and reorder " << disorder << " threaded " << threaded << " far stand-in first "
			   << farStandInFirst
	);
	const Lanes lanes(threaded);
	Worlds worlds(
		framesPerSecond,
		link,
		farStandInFirst,
		script::PortalTransferDurability::InMemoryOnly,
		Threading(threaded)
	);
	const core::Vector3 velocity{0.0f, 0.0f, 4.0f};
	const ecs::Entity ball = worlds.Ball({0.0f, 0.0f, -2.0f}, velocity);
	const scene::BodyIdentity identity = worlds.IdentityOf(ball);

	std::optional<double> sealedW;
	std::optional<double> arrivedW;
	std::optional<double> offeredAt;
	std::optional<double> arrivedAt;
	size_t mostCopies = 0;
	bool leftFar = false;
	const int ticks = framesPerSecond * 4;
	for (int tick = 0; tick < ticks && !leftFar; ++tick) {
		worlds.Tick();
		const auto copies = worlds.Copies(identity);
		mostCopies = std::max(mostCopies, copies.size());
		REQUIRE(copies.size() <= 1);
		if (copies.empty()) continue;
		const Seen seen = Look(worlds, copies.front());
		if (copies.front().World == worlds.Near) {
			if (seen.Riding && seen.W > 0.0 && !offeredAt) offeredAt = worlds.Seconds;
			if (seen.Sealed) sealedW = seen.W;
			continue;
		}
		if (!arrivedAt) {
			arrivedAt = worlds.Seconds;
			// A rider sealed at the stand-in's edge leaves on its first far tick.
			if (seen.Riding) arrivedW = seen.W;
		}
		leftFar = !seen.Riding;
		if (leftFar) {
			REQUIRE(seen.Velocity);
			// Out of far's real mouth, straight on, at the speed it went in.
			CHECK(std::abs(seen.Position.X - FAR_MOUTH.X) < 0.5f);
			CHECK(seen.Velocity->Z > 0.99f * velocity.Z);
			CHECK((*seen.Velocity - velocity).Magnitude() < 0.01f * velocity.Magnitude());
		}
	}
	REQUIRE(leftFar);
	REQUIRE(sealedW);
	// The destination continues from the sealed state, through the side
	// swap when far's real mouth is side A of its own pair.
	// The destination continues from the sealed w: on its first tick it has
	// moved on by at most one tick of travel, never back and never skipped.
	if (arrivedW) {
		const double moved = std::abs(*arrivedW) - std::abs(*sealedW);
		CHECK(moved >= 0.0);
		CHECK(moved <= 1.01 * velocity.Z / framesPerSecond);
	}
	CHECK(worlds.Crossings(worlds.Near, scene::WormholeCrossingKind::Commit) == 1);
	CHECK(worlds.Crossings(worlds.Near, scene::WormholeCrossingKind::Cancel) == 0);
	const auto receipts = worlds.Receipts(worlds.Near);
	CHECK(
		Count(receipts, script::PortalTransferStage::Committing) +
			Count(receipts, script::PortalTransferStage::Committed) ==
		1
	);
	CHECK(Count(receipts, script::PortalTransferStage::Refused) == 0);
	for (const auto &receipt : receipts)
		if (receipt.Stage == script::PortalTransferStage::Refused)
			std::cout << "refused: " << receipt.Diagnostic << '\n';
	std::cout << "wormhole cross-world fps=" << framesPerSecond << " rtt_ms=" << roundTrip
			  << " jitter_ms=" << jitter << " loss=" << loss << " disorder=" << disorder
			  << " threaded=" << threaded << " far_stand_in_first=" << farStandInFirst
			  << " offer_to_arrival_ms=" << int(1000.0 * (*arrivedAt - *offeredAt))
			  << " sealed_w=" << *sealedW << " dropped=" << worlds.Dropped
			  << " duplicated=" << worlds.Duplicated << " reordered=" << worlds.Reordered
			  << " most_copies=" << mostCopies << '\n';
}

TEST_CASE(
	"turning back before the band cancels the handoff, after it is a new crossing back", "[script][wormhole]"
) {
	const int framesPerSecond = GENERATE(30, 60, 144, 240);
	const bool impaired = GENERATE(false, true);
	// How fast it goes back out: strolling, or thrown clear of the throat within
	// one tick, so that it is no rider by the time the handoff is looked at.
	const double away = GENERATE(1.0, 60.0);
	CAPTURE(framesPerSecond, impaired, away);
	// Frames covering `seconds` at this rate.
	const auto frames = [&](int seconds) { return seconds * framesPerSecond; };
	Worlds worlds(framesPerSecond, impaired ? Impairment{150, 30, 5, true, true} : Impairment{}, false);
	const ecs::Entity ball = worlds.Ball({0.0f, 0.0f, -2.0f}, {0.0f, 0.0f, 1.0f});
	const scene::BodyIdentity identity = worlds.IdentityOf(ball);
	const auto turn = [&](const Worlds::Copy &copy) {
		worlds.Universe.Enter(copy.World, [&](ecs::Store &store) {
			auto *rider = store.GetMutable<scene::WormholeRider>(copy.Entity);
			REQUIRE(rider != nullptr);
			// The step is reversible: a reversed direction retraces the path.
			for (double &component : rider->Direction)
				component = -component;
			rider->Speed = away;
		});
	};

	// Before the band: offered, then turned back across w = 0.
	bool turned = false;
	for (int tick = 0; tick < frames(4) && !turned; ++tick) {
		worlds.Tick();
		const auto copies = worlds.Copies(identity);
		REQUIRE(copies.size() == 1);
		const Seen seen = Look(worlds, copies.front());
		if (seen.Riding && seen.W > 0.0) {
			REQUIRE(seen.W < 0.25 * 0.15);
			turn(copies.front());
			turned = true;
		}
	}
	REQUIRE(turned);
	for (int tick = 0; tick < frames(4); ++tick) {
		worlds.Tick();
		REQUIRE(worlds.Copies(identity).size() == 1);
	}
	auto copies = worlds.Copies(identity);
	REQUIRE(copies.front().World == worlds.Near);
	Seen back = Look(worlds, copies.front());
	CHECK_FALSE(back.Riding);
	REQUIRE(back.Velocity);
	CHECK(back.Velocity->Z < 0.0f);
	CHECK(worlds.Crossings(worlds.Near, scene::WormholeCrossingKind::Offer) == 1);
	CHECK(worlds.Crossings(worlds.Near, scene::WormholeCrossingKind::Cancel) == 1);
	CHECK(worlds.Crossings(worlds.Near, scene::WormholeCrossingKind::Commit) == 0);
	auto receipts = worlds.Receipts(worlds.Near);
	REQUIRE(receipts.size() == 1);
	CHECK(receipts.front().Stage == script::PortalTransferStage::Refused);

	// Roll it in again, through to far, and turn it round once it rides there.
	worlds.Universe.Enter(worlds.Near, [&](ecs::Store &store) {
		store.Set(copies.front().Entity, scene::Transform{core::CFrame{{0.0f, 0.0f, -2.0f}}});
		store.Set(copies.front().Entity, scene::PreviousTransform{core::CFrame{{0.0f, 0.0f, -2.0f}}});
		store.Set(copies.front().Entity, scene::Motion{{0.0f, 0.0f, 1.0f}, {}});
	});
	// Out of far's mouth, sent straight back into it: a new crossing, far to near.
	bool turnedInFar = false;
	for (int tick = 0; tick < frames(10) && !turnedInFar; ++tick) {
		worlds.Tick();
		copies = worlds.Copies(identity);
		REQUIRE(copies.size() <= 1);
		if (copies.empty() || copies.front().World != worlds.Far) continue;
		const Seen seen = Look(worlds, copies.front());
		if (seen.Riding || seen.Position.Z < 1.0f) continue;
		worlds.Universe.Enter(worlds.Far, [&](ecs::Store &store) {
			store.Set(copies.front().Entity, scene::Motion{{0.0f, 0.0f, -1.0f}, {}});
		});
		turnedInFar = true;
	}
	REQUIRE(turnedInFar);
	bool home = false;
	for (int tick = 0; tick < frames(10) && !home; ++tick) {
		worlds.Tick();
		copies = worlds.Copies(identity);
		REQUIRE(copies.size() <= 1);
		if (copies.empty() || copies.front().World != worlds.Near) continue;
		back = Look(worlds, copies.front());
		home = !back.Riding;
	}
	REQUIRE(home);
	REQUIRE(back.Velocity);
	CHECK(back.Velocity->Z < 0.0f);
	CHECK(std::abs(back.Position.X - NEAR_MOUTH.X) < 0.5f);
	receipts = worlds.Receipts(worlds.Near);
	CHECK(Count(receipts, script::PortalTransferStage::Committed) == 1);
	const auto returned = worlds.Receipts(worlds.Far);
	CHECK(
		Count(returned, script::PortalTransferStage::Committing) +
			Count(returned, script::PortalTransferStage::Committed) ==
		1
	);
}

TEST_CASE("a far world without a pair back refuses the handoff and the rider is held", "[script][wormhole]") {
	Worlds worlds(60, {}, false);
	worlds.Universe.Enter(worlds.Far, [&](ecs::Store &store) {
		store.Each<scene::Wormhole>([](ecs::Entity, scene::Wormhole &mouth) { mouth.DestinationWorld = {}; });
	});
	const ecs::Entity ball = worlds.Ball({0.0f, 0.0f, -2.0f}, {0.0f, 0.0f, 4.0f});
	const scene::BodyIdentity identity = worlds.IdentityOf(ball);
	worlds.Tick(180);
	const auto copies = worlds.Copies(identity);
	REQUIRE(copies.size() == 1);
	CHECK(copies.front().World == worlds.Near);
	const Seen seen = Look(worlds, copies.front());
	// Never released through the stand-in into the wrong world.
	CHECK(seen.Riding);
	CHECK_FALSE(seen.Sealed);
	CHECK(Count(worlds.Receipts(worlds.Near), script::PortalTransferStage::Refused) >= 1);
}

TEST_CASE(
	"a sealed wormhole handoff is journalled with the rider's state before it commits", "[script][wormhole]"
) {
	Worlds worlds(60, {}, false, script::PortalTransferDurability::RequirePrepareCommit);
	const ecs::Entity ball = worlds.Ball({0.0f, 0.0f, -2.0f}, {0.0f, 0.0f, 4.0f});
	const scene::BodyIdentity identity = worlds.IdentityOf(ball);
	std::vector<script::PortalTransferDecision> pending;
	for (int tick = 0; tick < 240 && pending.empty(); ++tick) {
		worlds.Tick();
		worlds.Universe.Enter(worlds.Near, [&](ecs::Store &store) {
			pending = script::PortalTransferPendingDecisions(store);
		});
	}
	REQUIRE(pending.size() == 1);
	// The journalled baseline holds the sealed rider, so a restart replays it.
	scene::PortalBodyCopy baseline;
	core::ByteReader reader(pending.front().Baseline);
	REQUIRE(scene::ReadPortalBody(reader, baseline));
	REQUIRE(baseline.Wormhole);
	CHECK(baseline.Wormhole->Position[3] > 0.0);
	// Until the host acknowledges the write, nothing moves.
	worlds.Tick(30);
	auto copies = worlds.Copies(identity);
	REQUIRE(copies.size() == 1);
	CHECK(copies.front().World == worlds.Near);
	CHECK(Look(worlds, copies.front()).Sealed);
	worlds.Universe.Enter(worlds.Near, [&](ecs::Store &store) {
		REQUIRE(
			script::MarkPortalTransferDurable(
				store, pending.front().Receipt.Id, pending.front().Receipt.Fence.BaselineHash
			)
		);
	});
	worlds.Tick(30);
	copies = worlds.Copies(identity);
	REQUIRE(copies.size() == 1);
	CHECK(copies.front().World == worlds.Far);
}

namespace {
	// A player walked by a client that sends one stamped input per world step,
	// routed the way `game::ApplyMoveInput` routes it on a host.
	struct Walker {
		struct Input {
			double Due = 0.0;
			uint64_t Tick = 0;
		};
		Worlds &Pair;
		core::Vector3 Direction{0.0f, 0.0f, 1.0f};
		ecs::Entity Player;
		scene::BodyIdentity Identity;
		uint64_t NextTick = 1;
		std::vector<Input> Unsent;
		// Where the client sends input: near until it has joined far.
		bool OnFar = false;
		ecs::Entity FarPlayer;
		std::optional<double> JoinAt;
		// Ticks the near body applied while it was live, and every route far took.
		std::set<uint64_t> AppliedNear;
		std::map<uint64_t, std::vector<script::PortalInputRoute>> RoutesFar;
		uint64_t SeenFar = 0;
		uint64_t Lost = 0;

		explicit Walker(Worlds &pair) : Pair(pair) {
			pair.Universe.Enter(pair.Near, [&](ecs::Store &store) {
				Player = scene::AddPlayer(store, "walker", false, 71);
				const auto rig = *store.Get<scene::Character>(scene::LoadCharacter(store, Player));
				store.Set(rig.Root, scene::Transform{core::CFrame{{0.0f, 0.0f, -4.0f}}});
				store.Set(rig.Root, scene::PreviousTransform{core::CFrame{{0.0f, 0.0f, -4.0f}}});
				REQUIRE(scene::EnsureBodyIdentity(store, rig.Root, Identity));
			});
			for (const world::WorldId world : {pair.Near, pair.Far})
				pair.Universe.Enter(world, [](ecs::Store &store) {
					store.Each<scene::Wormhole>([](ecs::Entity, scene::Wormhole &mouth) {
						mouth.Size = {3.0f, 3.0f, 3.0f};
					});
				});
		}

		// Applies one input to the host holding `player`, as a server does.
		bool Apply(ecs::Store &store, ecs::Entity player, uint64_t tick) {
			const bool forwarded =
				script::ForwardPortalPlayerMove(store, player, Direction, false, tick, Pair.Step);
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
			if (rig == nullptr) return forwarded;
			const auto disposition =
				script::SchedulePortalPlayerMove(store, player, Direction, false, tick, Pair.Step);
			if (disposition != script::PortalInputDisposition::Immediate)
				return disposition == script::PortalInputDisposition::Queued;
			script::ClosePortalPlayerMoveForwarding(store, player, tick);
			const bool live = !script::FrozenPortalPlayerInput(store, player);
			(void)scene::WriteIntent(
				store, rig->Humanoid, scene::PlayerDriverOf(store, rig->Humanoid, player), Direction, false
			);
			if (forwarded) script::NotePortalPlayerInputApplied(store, player, tick);
			script::ObservePortalNativeInput(store, player, tick, Direction);
			if (live && !OnFar) AppliedNear.insert(tick);
			return true;
		}

		// One client step: stamp an input, deliver what is due, then tick.
		void Step(int roundTrip) {
			Unsent.push_back({Pair.Seconds + roundTrip / 2000.0, NextTick++});
			std::erase_if(Unsent, [&](const Input &input) {
				if (input.Due > Pair.Seconds + 1e-9) return false;
				bool accepted = false;
				Pair.Universe.Enter(OnFar ? Pair.Far : Pair.Near, [&](ecs::Store &store) {
					accepted = Apply(store, OnFar ? FarPlayer : Player, input.Tick);
				});
				Lost += accepted ? 0 : 1;
				return true;
			});
			Pair.Tick();
			// The client joins far a round trip after far admitted the body.
			if (!OnFar && FarPlayer == ecs::NULL_ENTITY)
				Pair.Universe.Enter(Pair.Far, [&](ecs::Store &store) {
					store.Each<const scene::Character>([&](ecs::Entity model, const scene::Character &) {
						if (const ecs::Entity keeper = scene::PlayerOf(store, model);
							keeper != ecs::NULL_ENTITY)
							FarPlayer = keeper;
					});
				});
			if (!OnFar && FarPlayer != ecs::NULL_ENTITY && !JoinAt)
				JoinAt = Pair.Seconds + roundTrip / 1000.0;
			if (JoinAt && Pair.Seconds >= *JoinAt) OnFar = true;
			Pair.Universe.Enter(Pair.Far, [&](ecs::Store &store) {
				for (const auto &record : script::CopyPortalObservations(store).Inputs) {
					if (record.Stamp.Sequence <= SeenFar) continue;
					SeenFar = record.Stamp.Sequence;
					RoutesFar[record.InputTick].push_back(record.Route);
				}
			});
		}
	};
}

namespace {
	// Where a walker's inputs were applied, and those far skipped as already done.
	struct Routed {
		size_t Near = 0;
		size_t Far = 0;
		size_t Included = 0;
	};

	// Every input through `lastSent` was applied by one world, once.
	Routed CheckEachInputOnce(Walker &walker, uint64_t lastSent) {
		CHECK(walker.Lost == 0);
		Routed routed;
		for (uint64_t tick = 1; tick <= lastSent; ++tick) {
			std::string routes;
			for (const auto route : walker.RoutesFar[tick])
				routes += std::string(script::Describe(route)) + " ";
			INFO("input tick " << tick << " near " << walker.AppliedNear.count(tick) << " far " << routes);
			size_t applied = walker.AppliedNear.count(tick);
			routed.Near += applied;
			for (const auto route : walker.RoutesFar[tick]) {
				if (route == script::PortalInputRoute::Included) {
					// Skipped by far because the sealed baseline already holds it.
					CHECK(walker.AppliedNear.count(tick) == 1);
					++routed.Included;
					continue;
				}
				++applied;
				++routed.Far;
			}
			CHECK(applied == 1);
		}
		CHECK(routed.Near > 0);
		CHECK(routed.Far > 0);
		return routed;
	}

	// Walks a player through the wormhole and on for two seconds, then counts what
	// each world made of every input tick.
	void WalkThrough(int framesPerSecond, const Impairment &link, bool threaded) {
		const Lanes lanes(threaded);
		Worlds worlds(
			framesPerSecond,
			link,
			false,
			script::PortalTransferDurability::InMemoryOnly,
			Threading(threaded),
			true
		);
		Walker walker(worlds);
		bool through = false;
		for (int tick = 0; tick < framesPerSecond * 8 && !through; ++tick) {
			walker.Step(link.RoundTripMilliseconds);
			const auto copies = worlds.Copies(walker.Identity);
			REQUIRE(copies.size() <= 1);
			// Through once the client walks on far and far's body has left its mouth.
			if (walker.OnFar && copies.size() == 1 && copies.front().World == worlds.Far)
				through = !Look(worlds, copies.front()).Riding;
		}
		REQUIRE(through);
		// The client walks on for two seconds, so every input sent until now lands.
		const uint64_t lastSent = walker.NextTick - 1;
		for (int tick = 0; tick < framesPerSecond * 2; ++tick)
			walker.Step(link.RoundTripMilliseconds);
		const Routed routed = CheckEachInputOnce(walker, lastSent);
		std::cout << "wormhole player fps=" << framesPerSecond << " rtt_ms=" << link.RoundTripMilliseconds
				  << " jitter_ms=" << link.JitterMilliseconds << " loss=" << link.LossPercent
				  << " disorder=" << link.Reorder << " seed=" << link.Seed << " threaded=" << threaded
				  << " inputs=" << lastSent << " near=" << routed.Near << " far=" << routed.Far
				  << " included=" << routed.Included << '\n';
	}
}

TEST_CASE(
	"a player walks through a cross-world wormhole and each input tick is applied once",
	"[script][wormhole][slow]"
) {
	const int framesPerSecond = GENERATE(30, 60, 144, 240);
	const int roundTrip = GENERATE(0, 50, 150, 300);
	const int jitter = GENERATE(0, 30);
	const int loss = GENERATE(0, 1, 5);
	const bool disorder = GENERATE(false, true);
	const bool threaded = GENERATE(false, true);
	INFO(
		"fps " << framesPerSecond << " rtt " << roundTrip << " jitter " << jitter << " loss " << loss
			   << " duplicate and reorder " << disorder << " threaded " << threaded
	);
	WalkThrough(framesPerSecond, {roundTrip, jitter, loss, disorder, disorder}, threaded);
}

TEST_CASE(
	"no input is lost at the wormhole whichever messages a slow link drops", "[script][wormhole][slow]"
) {
	// More inputs are on the way here than one message holds.
	const int framesPerSecond = GENERATE(144, 240);
	const uint64_t seed = GENERATE(range(uint64_t{0}, uint64_t{32}));
	INFO("fps " << framesPerSecond << " seed " << seed);
	WalkThrough(framesPerSecond, {300, 30, 5, false, false, seed}, false);
}

TEST_CASE(
	"input made while the link is cut during a handoff is applied once when it comes back",
	"[script][wormhole]"
) {
	// At this rate and distance the rows of several segments are on their way, and
	// the cut loses the first sending of them.
	constexpr int FRAMES = 240;
	constexpr int ROUND_TRIP = 300;
	const int cutMilliseconds = GENERATE(100, 300);
	const bool jitter = GENERATE(false, true);
	CAPTURE(cutMilliseconds, jitter);
	Worlds worlds(
		FRAMES,
		{.RoundTripMilliseconds = ROUND_TRIP, .JitterMilliseconds = jitter ? 30 : 0},
		false,
		script::PortalTransferDurability::InMemoryOnly,
		Threading(false),
		true
	);
	Walker walker(worlds);
	bool through = false;
	for (int tick = 0; tick < FRAMES * 8 && !through; ++tick) {
		walker.Step(ROUND_TRIP);
		if (worlds.Link.CutUntil == 0.0) {
			const auto receipts = worlds.Receipts(worlds.Near);
			if (Count(receipts, script::PortalTransferStage::Committing) != 0)
				worlds.Cut(cutMilliseconds / 1000.0);
		}
		const auto copies = worlds.Copies(walker.Identity);
		REQUIRE(copies.size() <= 1);
		if (walker.OnFar && copies.size() == 1 && copies.front().World == worlds.Far)
			through = !Look(worlds, copies.front()).Riding;
	}
	REQUIRE(through);
	REQUIRE(worlds.Dropped > 0);
	const uint64_t lastSent = walker.NextTick - 1;
	for (int tick = 0; tick < FRAMES * 2; ++tick)
		walker.Step(ROUND_TRIP);
	(void)CheckEachInputOnce(walker, lastSent);
}

TEST_CASE(
	"a player who walked against a slow doorway comes out of it and not far past it", "[script][wormhole]"
) {
	const int framesPerSecond = GENERATE(30, 60, 240);
	// How long the handoff hangs after the body is sealed.
	const double hung = GENERATE(0.0, 0.3, 6.0);
	const int roundTrip = GENERATE(0, 300);
	CAPTURE(framesPerSecond, hung, roundTrip);
	Worlds worlds(
		framesPerSecond,
		{.RoundTripMilliseconds = roundTrip},
		false,
		script::PortalTransferDurability::RequirePrepareCommit,
		Threading(false),
		true
	);
	Walker walker(worlds);
	std::optional<double> sealedAt, outAt;
	float last = 0.0f, longest = 0.0f, furthest = 0.0f, speed = 0.0f;
	uint64_t lastSent = 0;
	for (int tick = 0; tick < framesPerSecond * 16 && (!outAt || worlds.Seconds < *outAt + 3.0); ++tick) {
		walker.Step(roundTrip);
		worlds.Universe.Enter(worlds.Near, [&](ecs::Store &store) {
			for (const auto &decision : script::PortalTransferPendingDecisions(store)) {
				if (!sealedAt) sealedAt = worlds.Seconds;
				if (worlds.Seconds >= *sealedAt + hung)
					(void)script::MarkPortalTransferDurable(
						store, decision.Receipt.Id, decision.Receipt.Fence.BaselineHash
					);
			}
		});
		const auto copies = worlds.Copies(walker.Identity);
		if (copies.size() != 1 || copies.front().World != worlds.Far) continue;
		const Seen seen = Look(worlds, copies.front());
		if (seen.Riding && !outAt) continue;
		const float z = seen.Position.Z;
		if (!outAt) {
			outAt = worlds.Seconds;
			lastSent = walker.NextTick - 1;
			last = 0.0f;
			worlds.Universe.Enter(worlds.Far, [&](ecs::Store &store) {
				store.Each<const scene::Humanoid>([&](ecs::Entity, const scene::Humanoid &one) {
					speed = one.WalkSpeed;
				});
			});
		}
		longest = std::max(longest, z - last);
		last = z;
		// Never further than it can have walked since it came out, but for the half
		// second that hides an ordinary handoff.
		const float walked = speed * static_cast<float>(worlds.Seconds - *outAt + 0.5);
		furthest = std::max(furthest, z - walked);
	}
	REQUIRE(outAt);
	CAPTURE(last, longest, furthest, speed);
	CHECK(last > 2.0f * speed);
	// The doorway is 1.5 deep on this side and the body leaves its edge.
	CHECK(longest < 0.5f * speed + 4.0f);
	CHECK(furthest < 4.0f);
	// A handoff holds 1024 inputs (`MAXIMUM_FORWARDED_INPUTS`) and refuses the rest.
	if (framesPerSecond * hung < 1000.0) (void)CheckEachInputOnce(walker, lastSent);
}

TEST_CASE("a player hurt in a doorway is still hurt when it steps back out", "[script][wormhole]") {
	Worlds worlds(60, {}, false, script::PortalTransferDurability::InMemoryOnly, Threading(false), true);
	Walker walker(worlds);
	// Deep enough that a walk to the band takes several ticks.
	worlds.Universe.Enter(worlds.Near, [](ecs::Store &store) {
		store.Each<scene::Wormhole>([](ecs::Entity, scene::Wormhole &mouth) { mouth.Depth = 4.0f; });
	});
	bool hurt = false;
	for (int tick = 0; tick < 480 && !hurt; ++tick) {
		walker.Step(0);
		worlds.Universe.Enter(worlds.Near, [&](ecs::Store &store) {
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, walker.Player));
			const auto *rider = rig ? store.Get<scene::WormholeRider>(rig->Root) : nullptr;
			if (rider == nullptr || !rider->Offered) return;
			store.GetMutable<scene::Humanoid>(rig->Humanoid)->Health = 40.0f;
			walker.Direction = {0.0f, 0.0f, -1.0f};
			hurt = true;
		});
	}
	REQUIRE(hurt);
	for (int tick = 0; tick < 60; ++tick)
		walker.Step(0);
	const auto receipts = worlds.Receipts(worlds.Near);
	REQUIRE(receipts.size() == 1);
	CHECK(receipts.front().Stage == script::PortalTransferStage::Refused);
	worlds.Universe.Enter(worlds.Near, [&](ecs::Store &store) {
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, walker.Player));
		REQUIRE(rig != nullptr);
		CHECK_FALSE(store.Has<scene::WormholeRider>(rig->Root));
		CHECK(store.Get<scene::Humanoid>(rig->Humanoid)->Health == 40.0f);
		CHECK(store.Get<scene::Humanoid>(rig->Humanoid)->Enabled);
	});
}

TEST_CASE(
	"a restarted source learns the outcome of its journalled wormhole handoff and the body arrives once",
	"[script][wormhole]"
) {
	// Whether far committed the handoff before near's process went down, and
	// whether the restarted near reaches far with a new crossing before its replay.
	const bool committedBeforeRestart = GENERATE(false, true);
	const bool newerFirst = !committedBeforeRestart && GENERATE(false, true);
	CAPTURE(committedBeforeRestart, newerFirst);
	Worlds worlds(60, {}, false, script::PortalTransferDurability::RequirePrepareCommit);
	const core::CFrame start{{0.0f, 0.0f, -2.0f}};
	const ecs::Entity ball = worlds.Ball(start.Position, {0.0f, 0.0f, 4.0f});
	const scene::BodyIdentity identity = worlds.IdentityOf(ball);
	std::vector<script::PortalTransferDecision> pending;
	for (int tick = 0; tick < 240 && pending.empty(); ++tick) {
		worlds.Tick();
		worlds.Universe.Enter(worlds.Near, [&](ecs::Store &store) {
			pending = script::PortalTransferPendingDecisions(store);
		});
	}
	REQUIRE(pending.size() == 1);
	if (committedBeforeRestart) {
		worlds.Universe.Enter(worlds.Near, [&](ecs::Store &store) {
			REQUIRE(
				script::MarkPortalTransferDurable(
					store, pending.front().Receipt.Id, pending.front().Receipt.Fence.BaselineHash
				)
			);
		});
		const auto arrived = [&] {
			const auto copies = worlds.Copies(identity);
			return copies.size() == 1 && copies.front().World == worlds.Far;
		};
		for (int tick = 0; tick < 60 && !arrived(); ++tick)
			worlds.Tick();
		REQUIRE(arrived());
	}

	// Near comes back from its authored scene, the ball where it was placed,
	// and replays the journal.
	worlds.RestartNear(303);
	if (newerFirst) {
		// Another ball rolls through first, so far retires near's old incarnation.
		worlds.Universe.Enter(worlds.Near, [&](ecs::Store &store) {
			scene::PartDesc desc;
			desc.Frame = core::CFrame{{0.0f, 0.0f, -2.0f}};
			desc.Size = core::Vector3{0.2f, 0.2f, 0.2f};
			desc.Shape = scene::ShapeKind::Sphere;
			desc.Simulated = true;
			const ecs::Entity other = scene::MakePart(store, desc);
			store.SetParent(other, scene::WorkspaceOf(store));
			store.Set(other, scene::Motion{{0.0f, 0.0f, 4.0f}, {}});
			REQUIRE(scene::AssignBodyIdentity(store, other, {{303, 1}, 1}));
		});
		const auto answered = [&] {
			const auto receipts = worlds.Receipts(worlds.Near);
			return !receipts.empty() && receipts.front().Stage != script::PortalTransferStage::Preparing;
		};
		for (int tick = 0; tick < 120 && !answered(); ++tick)
			worlds.Tick();
		REQUIRE(answered());
	}
	worlds.Universe.Enter(worlds.Near, [&](ecs::Store &store) {
		scene::PartDesc desc;
		desc.Frame = start;
		desc.Size = core::Vector3{0.2f, 0.2f, 0.2f};
		desc.Shape = scene::ShapeKind::Sphere;
		desc.Simulated = true;
		const ecs::Entity again = scene::MakePart(store, desc);
		store.SetParent(again, scene::WorkspaceOf(store));
		store.Set(again, scene::Motion{{0.0f, 0.0f, 4.0f}, {}});
		REQUIRE(scene::AssignBodyIdentity(store, again, identity));
		REQUIRE(script::RestorePortalTransferDecision(store, pending.front()));
		REQUIRE(
			script::MarkPortalTransferDurable(
				store, pending.front().Receipt.Id, pending.front().Receipt.Fence.BaselineHash
			)
		);
	});
	for (int tick = 0; tick < 240; ++tick) {
		worlds.Tick();
		// The host journals every later decision at once, as a server does.
		worlds.Universe.Enter(worlds.Near, [&](ecs::Store &store) {
			for (const auto &decision : script::PortalTransferPendingDecisions(store))
				REQUIRE(
					script::MarkPortalTransferDurable(
						store, decision.Receipt.Id, decision.Receipt.Fence.BaselineHash
					)
				);
		});
		// Never two bodies that move: near's copy stays frozen until it is retired.
		size_t moving = 0;
		for (const auto &copy : worlds.Copies(identity))
			worlds.Universe.Enter(copy.World, [&](ecs::Store &store) {
				const auto *rider = store.Get<scene::WormholeRider>(copy.Entity);
				moving += store.Has<scene::Simulated>(copy.Entity) || (rider != nullptr && !rider->Sealed);
			});
		REQUIRE(moving <= 1);
	}
	const auto copies = worlds.Copies(identity);
	REQUIRE(copies.size() == 1);
	CHECK(copies.front().World == worlds.Far);
	worlds.Universe.Enter(worlds.Far, [&](ecs::Store &store) {
		// One admission of this body, and the arrival is a new incarnation of it.
		CHECK(script::CopyPortalObservations(store).Arrivals.size() == (newerFirst ? 2 : 1));
		CHECK(store.Get<scene::BodyIdentity>(copies.front().Entity)->Generation == identity.Generation + 1);
	});
	const auto receipts = worlds.Receipts(worlds.Near);
	if (newerFirst) {
		// The replay was refused, so the ball rolled on and crossed afresh.
		CHECK(Count(receipts, script::PortalTransferStage::Refused) == 1);
		CHECK(Count(receipts, script::PortalTransferStage::Committed) == 2);
	} else {
		REQUIRE(receipts.size() == 1);
		CHECK(receipts.front().Stage == script::PortalTransferStage::Committed);
	}
}

namespace {
	// The far world's frame rate, handed to the child process.
	constexpr const char *FAR_RATE = "WORMHOLE_FAR_FPS";

	void SetFarRate(int framesPerSecond) {
		const std::string value = std::to_string(framesPerSecond);
#if defined(_WIN32)
		_putenv_s(FAR_RATE, value.c_str());
#else
		setenv(FAR_RATE, value.c_str(), 1);
#endif
	}

	bool Await(world::HostLink &link, std::vector<world::HostFrame> &frames) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (std::chrono::steady_clock::now() < deadline) {
			if (link.Receive(frames) != 0) return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return false;
	}
}

// Far's process: it ticks on each heartbeat and, when stopped, checks that the
// body arrived once and left its real mouth.
TEST_CASE("wormhole far world process child", "[.wormhole-far-child]") {
	const char *rate = std::getenv(FAR_RATE);
	REQUIRE(rate != nullptr);
	const int framesPerSecond = std::atoi(rate);
	REQUIRE(framesPerSecond > 0);
	auto channel = parallel::AdoptInheritedChannel();
	REQUIRE(channel != nullptr);
	world::HostLink link(std::move(channel), core::Name("far-host"));
	world::UniverseSettings settings;
	settings.Federated = true;
	world::Universe worlds(settings);
	scene::RegisterSceneClasses();
	script::RegisterPortalTransferComponents();
	const world::WorldId far =
		worlds.Create({.Name = core::Name("far"), .TickRate = double(framesPerSecond)});
	worlds.Enter(far, [](ecs::Store &store, ecs::Scheduler &scheduler) {
		Worlds::Install(store, scheduler, 202, script::PortalTransferDurability::InMemoryOnly, false);
		Worlds::AuthorFar(store, false);
	});
	bool finished = false;
	while (!finished) {
		std::vector<world::HostFrame> frames;
		REQUIRE(Await(link, frames));
		for (const auto &frame : frames) {
			if (frame.Signal == world::HostSignal::Stop) {
				finished = true;
				break;
			}
			if (frame.Signal == world::HostSignal::Deliveries)
				for (const auto &delivery : frame.Deliveries)
					REQUIRE(worlds.Deliver(delivery.World, delivery.Message));
			if (frame.Signal != world::HostSignal::Heartbeat) continue;
			worlds.Tick(1.0f / static_cast<float>(framesPerSecond));
			world::HostFrame reply;
			reply.Signal = world::HostSignal::Traffic;
			reply.Tick = frame.Tick;
			reply.Traffic.assign(worlds.LastTraffic().begin(), worlds.LastTraffic().end());
			REQUIRE(link.Send(reply));
		}
	}
	worlds.Enter(far, [](ecs::Store &store) {
		std::vector<ecs::Entity> bodies;
		store.Each<const scene::BodyIdentity>([&](ecs::Entity entity, const scene::BodyIdentity &) {
			bodies.push_back(entity);
		});
		REQUIRE(bodies.size() == 1);
		CHECK(script::CopyPortalObservations(store).Arrivals.size() == 1);
		CHECK_FALSE(store.Has<scene::WormholeRider>(bodies.front()));
		const auto *motion = store.Get<scene::Motion>(bodies.front());
		REQUIRE(motion != nullptr);
		CHECK(motion->Linear.Z > 0.99f * 4.0f);
		CHECK(std::abs(store.Get<scene::Transform>(bodies.front())->Frame.Position.X - FAR_MOUTH.X) < 0.5f);
	});
}

TEST_CASE(
	"a body walks through a cross-world wormhole into another process at every frame rate and link condition",
	"[script][wormhole][process][slow]"
) {
	const int framesPerSecond = GENERATE(30, 60, 144, 240);
	const int roundTrip = GENERATE(0, 50, 150, 300);
	const int jitter = GENERATE(0, 30);
	const int loss = GENERATE(0, 1, 5);
	const bool disorder = GENERATE(false, true);
	const Impairment link{roundTrip, jitter, loss, disorder, disorder};
	INFO(
		"fps " << framesPerSecond << " rtt " << roundTrip << " jitter " << jitter << " loss " << loss
			   << " duplicate and reorder " << disorder
	);
	scene::RegisterSceneClasses();
	script::RegisterPortalTransferComponents();
	SetFarRate(framesPerSecond);
	auto channels = parallel::MakeProcessChannel();
	REQUIRE(channels.Valid());
	parallel::Process child;
	REQUIRE(child.Start(
		core::Paths::Base() / core::Paths::Program("test_script"),
		{"wormhole far world process child"},
		std::move(channels.Remote)
	));
	world::HostLink host(std::move(channels.Local), core::Name("driver"));
	world::Universe worlds;
	const double step = 1.0 / framesPerSecond;
	const world::WorldId near =
		worlds.Create({.Name = core::Name("near"), .TickRate = double(framesPerSecond)});
	REQUIRE(worlds
				.CreateRemote(
					{.Name = core::Name("far"), .TickRate = double(framesPerSecond)}, core::Name("far-host")
				)
				.IsValid());
	ecs::Entity ball;
	scene::BodyIdentity identity;
	worlds.Enter(near, [&](ecs::Store &store, ecs::Scheduler &scheduler) {
		Worlds::Install(store, scheduler, 101, script::PortalTransferDurability::InMemoryOnly, false);
		Worlds::Pair(store, Worlds::Mouth(store, NEAR_MOUTH), Worlds::Mouth(store, FAR_MOUTH), "far", false);
	});

	// Both directions of the link, impaired alike and counted separately.
	struct Out {
		double Due;
		world::HostDelivery Value;
	};
	struct In {
		double Due;
		world::Envelope Value;
	};
	std::vector<Out> outbound;
	std::vector<In> inbound;
	uint64_t sent = 0;
	uint64_t dropped = 0;
	double seconds = 0.0;
	uint64_t serial = 0;
	const auto tick = [&] {
		worlds.Tick(static_cast<float>(step));
		seconds += step;
		for (auto &delivery : worlds.TakeOutbound()) {
			const uint64_t sequence = sent++;
			if (link.Lost(sequence)) {
				++dropped;
				continue;
			}
			outbound.push_back({seconds + link.Delay(sequence), {delivery.World, delivery.Message}});
			if (link.Duplicate && sequence % 5 == 2)
				outbound.push_back({outbound.back().Due + step, outbound.back().Value});
		}
		std::vector<world::HostDelivery> due;
		std::erase_if(outbound, [&](Out &message) {
			if (message.Due > seconds + 1e-9) return false;
			due.push_back(std::move(message.Value));
			return true;
		});
		if (link.Reorder) std::reverse(due.begin(), due.end());
		REQUIRE(host.SendDeliveries(due));
		REQUIRE(host.Heartbeat(serial));
		bool answered = false;
		while (!answered) {
			std::vector<world::HostFrame> frames;
			REQUIRE(Await(host, frames));
			for (const auto &frame : frames) {
				REQUIRE(frame.Signal == world::HostSignal::Traffic);
				REQUIRE(frame.Tick == serial);
				for (const auto &message : frame.Traffic) {
					const uint64_t sequence = sent++;
					if (link.Lost(sequence)) {
						++dropped;
						continue;
					}
					inbound.push_back({seconds + link.Delay(sequence), message});
					if (link.Duplicate && sequence % 5 == 2)
						inbound.push_back({inbound.back().Due + step, message});
				}
				answered = true;
			}
		}
		std::vector<world::Envelope> arrived;
		std::erase_if(inbound, [&](In &message) {
			if (message.Due > seconds + 1e-9) return false;
			arrived.push_back(std::move(message.Value));
			return true;
		});
		if (link.Reorder) std::reverse(arrived.begin(), arrived.end());
		REQUIRE(worlds.IngestTraffic(core::Name("far-host"), arrived) == arrived.size());
		++serial;
	};
	for (int index = 0; index < 3; ++index)
		tick();
	worlds.Enter(near, [&](ecs::Store &store) {
		scene::PartDesc desc;
		desc.Frame = core::CFrame{{0.0f, 0.0f, -2.0f}};
		desc.Size = core::Vector3{0.2f, 0.2f, 0.2f};
		desc.Shape = scene::ShapeKind::Sphere;
		desc.Simulated = true;
		ball = scene::MakePart(store, desc);
		store.SetParent(ball, scene::WorkspaceOf(store));
		store.Set(ball, scene::Motion{{0.0f, 0.0f, 4.0f}, {}});
		REQUIRE(scene::EnsureBodyIdentity(store, ball, identity));
	});
	// Run until near has handed the body over, then a second more for far to
	// carry it out of its mouth and for the link to drain.
	std::optional<uint64_t> committedAt;
	for (int index = 0; index < framesPerSecond * 6; ++index) {
		tick();
		worlds.Enter(near, [&](ecs::Store &store) {
			const auto receipts = script::PortalTransferReceipts(store);
			if (!committedAt && !receipts.empty() &&
				receipts.back().Stage == script::PortalTransferStage::Committed)
				committedAt = serial;
		});
		if (committedAt && serial >= *committedAt + framesPerSecond && outbound.empty() && inbound.empty())
			break;
	}
	REQUIRE(committedAt);
	worlds.Enter(near, [&](ecs::Store &store) {
		CHECK_FALSE(store.Alive(ball));
		const auto receipts = script::PortalTransferReceipts(store);
		CHECK(Count(receipts, script::PortalTransferStage::Committed) == 1);
		CHECK(Count(receipts, script::PortalTransferStage::Refused) == 0);
	});
	world::HostFrame stop;
	stop.Signal = world::HostSignal::Stop;
	REQUIRE(host.Send(stop));
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	auto ended = child.Poll();
	while (ended.Alive() && std::chrono::steady_clock::now() < deadline) {
		std::vector<world::HostFrame> ignored;
		host.Receive(ignored);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		ended = child.Poll();
	}
	REQUIRE_FALSE(ended.Alive());
	CHECK(ended.Reason == parallel::ExitReason::Exited);
	// The child's own checks: one arrival, out of far's real mouth.
	CHECK(ended.Code == 0);
	std::cout << "wormhole process fps=" << framesPerSecond << " rtt_ms=" << roundTrip
			  << " jitter_ms=" << jitter << " loss=" << loss << " disorder=" << disorder
			  << " dropped=" << dropped << " committed_at_tick=" << *committedAt << '\n';
}
