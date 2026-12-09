// Wormhole riders over a real connection: an authority world steps a ball
// through a mouth pair, and a replica receives it through a `Listener` and a
// `Connector` on a loopback transport. An observer draws the rider once from
// its published `scene::WormholeRiding`; a replica that simulates the body its
// player owns adopts that riding as its own rider, though the same delta takes
// the body's `Simulated` away, and carries it out of mouth B; and a replica's
// own scripted camera flies through the pair.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/net/Transport.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/Instances.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <client/Replicated.hpp>
#include <cmath>
#include <memory>
#include <span>
#include <vector>

TEST_SUITE_ID("client.replica.wormhole")
TEST_DEPENDS("client.replica.arrival")
TEST_DEPENDS("engine.physics.wormholes")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Phase;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::scene::WormholeRider;
using engine::scene::WormholeRiding;

namespace {
	// An authority world with a sphere mouth pair 100 studs apart and a ball
	// rolling into mouth A, and its replica over a loopback connection, both
	// ticked at `rate` frames a second.
	struct Link {
		int Rate;
		float FrameSeconds;
		std::vector<std::unique_ptr<engine::net::Transport>> Transports;
		Store World{"wormhole.authority"};
		Scheduler WorldSystems;
		Store Replica{"wormhole.replica"};
		Scheduler ReplicaSystems;
		std::unique_ptr<engine::replication::Listener> Server;
		std::unique_ptr<engine::replication::Connector> Client;
		double Now = 0.0;
		uint64_t Beat = 0;
		Entity Ball = NULL_ENTITY;
		Entity Ada = NULL_ENTITY;

		// The replica has what `BuildReplicatedWorld` installs and nothing
		// more, as in Studio's Play client and a `--connect` client. `simulates`
		// adds physics and the character systems, for a host that steps the
		// bodies it owns; no shipped replica does.
		explicit Link(int rate, bool simulates = false) : Rate(rate), FrameSeconds(1.0f / float(rate)) {
			engine::parallel::Jobs::Start(1);
			engine::scene::EnsureClassTree();
			engine::scene::RegisterSceneComponents();
			engine::scene::RegisterSceneClasses();
			engine::physics::RegisterPhysicsComponents();
			(void)engine::script::ScriptClass();

			const Entity workspace = engine::scene::InstallServices(World);
			REQUIRE(workspace != NULL_ENTITY);
			engine::physics::PreparePhysicsWorld(World);
			WorldSystems.Add("previous", Phase::PreSimulation, engine::scene::CapturePreviousTransforms);
			engine::physics::RegisterPhysicsSystems(WorldSystems);
			engine::physics::RegisterCharacterSystems(WorldSystems);

			const auto mouth = [&](Vector3 position, const char *name) {
				const Entity made = World.CreateInstance(engine::ecs::Classes::Find(Name("Wormhole")), name);
				World.Set(made, engine::scene::Transform{CFrame{position}});
				REQUIRE(World.SetParent(made, workspace));
				return made;
			};
			const Entity a = mouth({0.0f, 0.0f, 0.0f}, "MouthA");
			const Entity b = mouth({100.0f, 0.0f, 0.0f}, "MouthB");
			REQUIRE(World.SetProperty(a, Name("Destination"), &b, sizeof(b)));
			auto &shape = *World.GetMutable<engine::scene::Wormhole>(a);
			shape.Size = {0.6f, 0.6f, 0.6f};
			shape.Depth = 0.15f;
			shape.Softness = 0.05f;

			engine::scene::PartDesc desc;
			desc.Frame = CFrame{Vector3{0.0f, 0.0f, -3.0f}};
			desc.Size = {0.2f, 0.2f, 0.2f};
			desc.Shape = engine::scene::ShapeKind::Sphere;
			desc.Simulated = true;
			Ada = engine::scene::AddPlayer(World, "Ada", false, 1);
			REQUIRE(Ada != NULL_ENTITY);
			Ball = engine::scene::MakePart(World, desc);
			REQUIRE(World.SetParent(Ball, workspace));
			REQUIRE(World.SetInstanceName(Ball, "Ball"));
			World.Set(Ball, engine::scene::Motion{{0.0f, 0.0f, 3.0f}, {}});

			Transports = engine::net::MakeLoopbackTransport(2);
			REQUIRE(Transports.size() == 2);
			Server = std::make_unique<engine::replication::Listener>(
				*Transports[0], engine::replication::ListenerSettings{}
			);
			for (const auto &component : engine::replication::DefaultReplicatedComponents()) {
				Server->Authority().Replicate(Name(component.Name), component.Detection, component.Resource);
				if (!component.Suppressor.empty())
					Server->Authority().SuppressWhenTagged(Name(component.Name), Name(component.Suppressor));
			}
			REQUIRE(client::BuildReplicatedWorld(Replica, ReplicaSystems, {}) != nullptr);
			if (simulates) {
				engine::physics::PreparePhysicsWorld(Replica);
				engine::physics::RegisterPhysicsSystems(ReplicaSystems);
				engine::physics::RegisterCharacterSystems(ReplicaSystems);
			}
			Replica.SetAdoptOnly(true);
			Client =
				std::make_unique<engine::replication::Connector>(*Transports[1], Transports[0]->Local(), Now);
		}

		~Link() {
			engine::parallel::Jobs::Stop();
		}

		// Frames covering `seconds`.
		int FramesIn(double seconds) const {
			return int(std::lround(seconds * Rate));
		}

		Link(const Link &) = delete;
		Link &operator=(const Link &) = delete;

		void Tick() {
			Now += FrameSeconds;
			++Beat;
			World.ClearChanges();
			World.SetFrame(FrameSeconds, 0.0f);
			WorldSystems.Tick(World, FrameSeconds);
			Server->Poll(Now);
			Server->Publish(World, Beat, Now);
			Server->Advance(Now);
			Client->Poll(Replica, Now);
			client::ForgetReplicatedRows(Replica, Client->Forgotten());
			Client->ClearForgotten();
			Replica.SetFrame(FrameSeconds, 0.0f);
			ReplicaSystems.Tick(Replica, FrameSeconds);
			Replica.FlushSignals();
			Client->Advance(Now);
		}

		// Joins, then names the viewer the way a client's join notice does.
		void Join() {
			for (int tick = 0; tick < FramesIn(5.0) && !Client->Joined(); ++tick)
				Tick();
			REQUIRE(Client->Joined());
			for (int tick = 0; tick < FramesIn(1.0 / 6.0); ++tick)
				Tick();
			const Entity players =
				engine::scene::ServiceOf(Replica, engine::ecs::Classes::Find(Name("Players")));
			REQUIRE(players != NULL_ENTITY);
			const Entity mine = Replica.FindFirstChild(players, "Ada");
			REQUIRE(mine != NULL_ENTITY);
			Replica.SetResource(engine::scene::LocalPlayer{mine});
		}

		// The replica's copy of the ball, by name.
		Entity ReplicaBall() const {
			return Replica.FindFirstChild(engine::scene::WorkspaceOf(Replica), "Ball");
		}

		// How many riders the replica's presentation draws, and the first one.
		size_t Drawn(engine::scene::WormholeRiderState &first) const {
			std::array<engine::scene::WormholeState, engine::scene::MAX_SCENE_WORMHOLES> pairs;
			const size_t count = engine::scene::ResolveWormholes(Replica, pairs);
			std::array<engine::scene::WormholeRiderState, engine::scene::MAX_SCENE_WORMHOLE_RIDERS> riders;
			engine::scene::WormholeEyeState eye;
			const size_t drawn =
				engine::scene::ResolveWormholeRiders(Replica, std::span(pairs.data(), count), riders, eye);
			if (drawn != 0) first = riders[0];
			return drawn;
		}
	};
}

TEST_CASE(
	"an observer draws a remote throat rider once, from its riding", "[client][replication][wormhole]"
) {
	const int rate = GENERATE(30, 60, 144, 240);
	CAPTURE(rate);
	Link link(rate);
	link.Join();
	// The authority's ball enters the throat; its riding crosses the wire.
	bool rode = false;
	bool drawnOnce = false;
	bool observed = false;
	for (int tick = 0; tick < link.FramesIn(4.0); ++tick) {
		link.Tick();
		rode = rode || link.World.Has<WormholeRider>(link.Ball);
		const Entity ball = link.ReplicaBall();
		if (ball == NULL_ENTITY || !link.Replica.Has<WormholeRiding>(ball)) continue;
		observed = true;
		// An observer never makes a rider of its own for a body it does not simulate.
		CHECK_FALSE(link.Replica.Has<WormholeRider>(ball));
		engine::scene::WormholeRiderState first;
		const size_t drawn = link.Drawn(first);
		CHECK(drawn == 1);
		drawnOnce = drawnOnce || (drawn == 1 && first.Entity == ball.Id);
	}
	CHECK(rode);
	CHECK(observed);
	CHECK(drawnOnce);
	// Once the authority releases it on side B, the replica holds no riding.
	const Entity ball = link.ReplicaBall();
	REQUIRE(ball != NULL_ENTITY);
	CHECK_FALSE(link.Replica.Has<WormholeRiding>(ball));
	CHECK(link.Replica.Get<engine::scene::Transform>(ball)->Frame.Position.X > 50.0f);
}

TEST_CASE(
	"a replica predicting a body adopts its riding and carries it out of mouth B",
	"[client][replication][wormhole]"
) {
	const int rate = GENERATE(30, 60, 144, 240);
	CAPTURE(rate);
	// Adopting and stepping a rider is `wormhole.ride`, which only a world
	// that simulates runs.
	Link link(rate, true);
	link.Join();
	// This client predicts the ball: the authority hands it to Ada.
	REQUIRE(engine::scene::SetNetworkOwner(link.World, link.Ball, link.Ada));
	bool adopted = false;
	for (int tick = 0; tick < link.FramesIn(4.0) && !adopted; ++tick) {
		link.Tick();
		const Entity ball = link.ReplicaBall();
		adopted = ball != NULL_ENTITY && link.Replica.Has<WormholeRider>(ball);
	}
	REQUIRE(adopted);
	const Entity ball = link.ReplicaBall();
	const WormholeRider rider = *link.Replica.Get<WormholeRider>(ball);
	// Adopted from the authority's state: the same pair, parked out of physics.
	CHECK(rider.MouthA.Id == link.World.Get<WormholeRider>(link.Ball)->MouthA.Id);
	CHECK_FALSE(link.Replica.Has<engine::scene::Simulated>(ball));
	// Drawn once even while the replica holds both a rider and a riding.
	engine::scene::WormholeRiderState first;
	CHECK(link.Drawn(first) == 1);
	for (int tick = 0; tick < link.FramesIn(4.0) && link.Replica.Has<WormholeRider>(ball); ++tick)
		link.Tick();
	CHECK_FALSE(link.Replica.Has<WormholeRider>(ball));
	CHECK(link.Replica.Get<engine::scene::Transform>(ball)->Frame.Position.X > 50.0f);
}

TEST_CASE(
	"a replica's scripted camera flies through a mouth pair without the character systems",
	"[client][replication][wormhole]"
) {
	// Studio's Play client and a `--connect` client present a replica built
	// by `BuildReplicatedWorld` alone. Their camera is their own, and a
	// scripted eye flown into mouth A has to come out of mouth B, not stop at
	// the mouth turning in place. The replica's camera is made at the origin,
	// which is mouth A's centre here, so this also covers an eye whose first
	// pose is inside a mouth.
	const int rate = GENERATE(30, 60, 144);
	CAPTURE(rate);
	Link link(rate);
	CHECK(link.ReplicaSystems.HasSystem("wormhole.camera", Phase::PreRender));
	link.Join();
	engine::scene::Camera lens;
	lens.Type = engine::scene::CameraType::Scriptable;
	const Entity eye = client::AimReplicaViewer(link.Replica, CFrame{Vector3{0.0f, 0.0f, 4.0f}}, lens);
	REQUIRE(eye != NULL_ENTITY);
	link.Replica.GetMutable<engine::scene::Camera>(eye)->Type = engine::scene::CameraType::Scriptable;
	// The script's own poses along -Z, never read back: the traversal takes
	// each write less the last as the step it carries through the throat.
	const float speed = 2.0f;
	float travelled = 0.0f;
	bool rode = false;
	for (int tick = 0; tick < link.FramesIn(5.0); ++tick) {
		travelled += speed / float(rate);
		link.Replica.Set(
			eye,
			engine::scene::Transform{
				CFrame::LookAt({0.0f, 0.0f, 4.0f - travelled}, {0.0f, 0.0f, 3.0f - travelled})
			}
		);
		link.Tick();
		rode = rode || link.Replica.Has<WormholeRider>(eye);
	}
	CHECK(rode);
	const Vector3 out = link.Replica.Get<engine::scene::Transform>(eye)->Frame.Position;
	CAPTURE(out.X, out.Y, out.Z);
	// Out of mouth B, 100 studs along X, still flying -Z past it.
	CHECK(out.X > 99.0f);
	CHECK(out.Z < -2.0f);
}
