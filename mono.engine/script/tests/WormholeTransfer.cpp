// Cross-world wormholes: the network rows of the Traversal table in
// `docs/system-plans/wormholes.md`, on the portal transfer protocol.
//
// Two worlds, `near` and `far`, each own one real mouth and a stand-in for the
// other's, laid out in one shared frame: near's real mouth at the origin, far's
// 100 studs along X. A ball rolled through near's mouth rides the throat,
// hands off at the authority band, and leaves far's mouth. A test link carries
// the transfer channel with a round trip, jitter, loss, duplicates and reorder,
// all deterministic. Every tick counts the live copies of the body across both
// worlds, which is what a remote observer could ever be shown.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/portals/BodyIdentity.hpp>
#include <engine/scene/portals/PortalTransfer.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <optional>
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
	};

	// One message held by the link until it is due.
	struct InFlight {
		double Due = 0.0;
		uint64_t Sequence = 0;
		core::Name Target;
		world::Delivery Message;
	};

	// The two worlds, their mouths, and the link between them.
	struct Worlds {
		world::Universe Universe;
		world::WorldId Near;
		world::WorldId Far;
		Impairment Link;
		script::PortalTransferDurability Durability;
		double Seconds = 0.0;
		double Step = 1.0 / 60.0;
		uint64_t Sent = 0;
		uint64_t Dropped = 0;
		uint64_t Duplicated = 0;
		uint64_t Reordered = 0;
		std::vector<InFlight> Flight;
		// Taken from each world's outbox in its Replication phase.
		std::vector<world::Envelope> Taken;

		Worlds(
			int framesPerSecond,
			Impairment link,
			bool farStandInFirst,
			script::PortalTransferDurability durability = script::PortalTransferDurability::InMemoryOnly
		)
			: Link(link), Durability(durability) {
			scene::RegisterSceneClasses();
			script::RegisterPortalTransferComponents();
			Step = 1.0 / framesPerSecond;
			Near = Create("near", framesPerSecond, 101);
			Far = Create("far", framesPerSecond, 202);
			Universe.Enter(Near, [&](ecs::Store &store) {
				const ecs::Entity real = Mouth(store, NEAR_MOUTH);
				const ecs::Entity standIn = Mouth(store, FAR_MOUTH);
				Pair(store, real, standIn, "far", false);
			});
			// Far authors its half either way round, so both side orders are covered.
			Universe.Enter(Far, [&](ecs::Store &store) {
				const ecs::Entity first = Mouth(store, farStandInFirst ? NEAR_MOUTH : FAR_MOUTH);
				const ecs::Entity second = Mouth(store, farStandInFirst ? FAR_MOUTH : NEAR_MOUTH);
				const ecs::Entity real = farStandInFirst ? second : first;
				const ecs::Entity standIn = farStandInFirst ? first : second;
				Pair(store, real, standIn, "near", farStandInFirst);
			});
			Tick(3);
		}

		world::WorldId Create(const char *name, int framesPerSecond, uint64_t incarnation) {
			world::WorldSettings settings;
			settings.Name = core::Name(name);
			settings.TickRate = framesPerSecond;
			const world::WorldId id = Universe.Create(settings);
			Universe.Enter(id, [&](ecs::Store &store, ecs::Scheduler &scheduler) {
				scene::InstallServices(store);
				store.SetResource(scene::Gravity{core::Vector3{}});
				physics::PreparePhysicsWorld(store);
				REQUIRE(script::ConfigurePortalTransfers(store, incarnation, false, Durability));
				script::RegisterTeleportAdmission(scheduler);
				scheduler.Add("test.previous", ecs::Phase::PreSimulation, scene::CapturePreviousTransforms);
				physics::RegisterPhysicsSystems(scheduler);
				physics::RegisterWormholeSystems(scheduler);
				scheduler.Add(
					"test.link",
					ecs::Phase::Replication,
					[this](ecs::Store &world) {
						auto &pending = world.ResourceMutable<world::Outbox>()->Pending;
						std::erase_if(pending, [&](const world::Envelope &envelope) {
							if (envelope.Bus != world::BusKind::Channel || envelope.Key.Text() != CHANNEL ||
								!envelope.Target.IsValid())
								return false;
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

		// Delay for one message, half the round trip plus jitter on alternate ones.
		double Delay(uint64_t sequence) const {
			const double oneWay = Link.RoundTripMilliseconds / 2000.0;
			const double jitter = (sequence & 1) != 0 ? Link.JitterMilliseconds / 1000.0 : 0.0;
			return oneWay + jitter;
		}

		bool Lost(uint64_t sequence) const {
			return Link.LossPercent > 0 &&
				   (sequence * 37 + 11) % 100 < static_cast<uint64_t>(Link.LossPercent);
		}

		void Carry() {
			for (const world::Envelope &envelope : Taken) {
				const uint64_t sequence = Sent++;
				if (Lost(sequence)) {
					++Dropped;
					continue;
				}
				world::Delivery delivery;
				delivery.Bus = world::BusKind::Channel;
				delivery.Key = envelope.Key;
				delivery.From = envelope.From;
				delivery.Payload = envelope.Payload;
				Flight.push_back({Seconds + Delay(sequence), sequence, envelope.Target, delivery});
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
	"a body walks through a cross-world wormhole at every frame rate and link condition", "[script][wormhole]"
) {
	const int framesPerSecond = GENERATE(30, 60, 144, 240);
	const int roundTrip = GENERATE(0, 50, 150, 300);
	const bool impaired = GENERATE(false, true);
	const bool farStandInFirst = GENERATE(false, true);
	Impairment link{roundTrip, 0, 0, false, false};
	if (impaired) link = {roundTrip, 30, 5, true, true};
	INFO(
		"fps " << framesPerSecond << " rtt " << roundTrip << " impaired " << impaired
			   << " far stand-in first " << farStandInFirst
	);
	Worlds worlds(framesPerSecond, link, farStandInFirst);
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
			  << " impaired=" << impaired << " far_stand_in_first=" << farStandInFirst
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
	CAPTURE(framesPerSecond, impaired);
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
