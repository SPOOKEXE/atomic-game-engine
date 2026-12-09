// Wormhole riders over a real connection: an authority world steps a ball
// through a mouth pair, and a replica receives it through a `Listener` and a
// `Connector` on a loopback transport. An observer draws the rider once from
// its published `scene::WormholeRiding`; a replica that simulates the body its
// player owns adopts that riding as its own rider, though the same delta takes
// the body's `Simulated` away, and carries it out of mouth B; a replica's
// own scripted camera flies through the pair; and a replica built by
// `BuildReplicatedWorld` alone predicts its own character walking through a
// doorway pair, and up to the handoff of a cross-world doorway.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Play.hpp>
#include <engine/net/LossyTransport.hpp>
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
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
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

namespace {
	// The test clock a delayed link measures its waits on.
	double walkClock = 0.0;

	double WalkClock() {
		return walkClock;
	}

	// An authority world with a floor, a doorway pair and Ada's character, and
	// a replica made by `BuildReplicatedWorld` alone that predicts Ada's walk,
	// over a loopback link delayed by `rtt` seconds both ways together. Each
	// tick runs the way a server and a client do: the authority applies the
	// moves that arrived, steps and publishes; the client applies what
	// arrived, reconciles its prediction, submits and predicts its next move,
	// and presents.
	struct Walk {
		int Rate;
		float FrameSeconds;
		std::vector<std::unique_ptr<engine::net::Transport>> Transports;
		Store World{"wormhole.walk.authority"};
		Scheduler WorldSystems;
		std::shared_ptr<engine::script::Runtime> WorldScripts;
		Store Replica{"wormhole.walk.replica"};
		Scheduler ReplicaSystems;
		std::unique_ptr<engine::replication::Listener> Server;
		std::unique_ptr<engine::replication::Connector> Client;
		uint64_t Beat = 0;
		uint64_t InputTick = 0;
		Entity Ada = NULL_ENTITY;
		Entity Root = NULL_ENTITY;
		Entity MouthA = NULL_ENTITY;

		// `farWorld` makes mouth B a stand-in for a mouth in that world, so
		// mouth A is a cross-world doorway whose rider the authority holds
		// at the stand-in's edge for a handoff nothing here makes.
		//
		// `turn` yaws mouth B, in radians, so a crossing turns the body.
		Walk(int rate, double rtt, const char *farWorld = nullptr, float turn = 0.0f)
			: Rate(rate), FrameSeconds(1.0f / float(rate)) {
			engine::parallel::Jobs::Start(1);
			walkClock = 0.0;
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

			engine::scene::PartDesc floor;
			floor.Frame = CFrame{Vector3{0.0f, -1.0f, 0.0f}};
			floor.Size = {200.0f, 2.0f, 200.0f};
			floor.Simulated = false;
			REQUIRE(World.SetParent(engine::scene::MakePart(World, floor), workspace));
			// A 6 by 8 doorway on the floor with a throat a stud deep, so a
			// walk rides it for several ticks; mouth B is 20 studs along X.
			const auto mouth = [&](CFrame frame, const char *name) {
				const Entity made = World.CreateInstance(engine::ecs::Classes::Find(Name("Wormhole")), name);
				World.Set(made, engine::scene::Transform{frame});
				REQUIRE(World.SetParent(made, workspace));
				return made;
			};
			MouthA = mouth(CFrame{Vector3{0.0f, 4.0f, -6.0f}}, "MouthA");
			const Entity b =
				mouth(CFrame{Vector3{20.0f, 4.0f, -6.0f}} * CFrame::Angles(0.0f, turn, 0.0f), "MouthB");
			REQUIRE(World.SetProperty(MouthA, Name("Destination"), &b, sizeof(b)));
			auto &shape = *World.GetMutable<engine::scene::Wormhole>(MouthA);
			shape.Shape = engine::scene::WormholeShape::Box;
			shape.Size = {3.0f, 4.0f, 0.05f};
			shape.Depth = 1.0f;
			shape.Softness = 0.05f;
			if (farWorld != nullptr) shape.DestinationWorld = Name(farWorld);

			World.SetResource(engine::script::SourceCache{});
			REQUIRE(engine::script::InstallDefaultPlayerScripts(World) != NULL_ENTITY);
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfServer();
			std::string error;
			WorldScripts = engine::game::StartWorldScripts(World, WorldSystems, limits, error);
			INFO(error);
			REQUIRE(WorldScripts != nullptr);
			Ada = engine::scene::AddPlayer(World, "Ada", false, 1);
			REQUIRE(Ada != NULL_ENTITY);
			const Entity model = engine::scene::LoadCharacter(World, Ada, CFrame{Vector3{0.0f, 0.0f, 0.0f}});
			REQUIRE(model != NULL_ENTITY);
			Root = World.Get<engine::scene::Character>(model)->Root;

			// Arrivals at each end wait half the round trip, on the test clock.
			engine::net::LossSettings delayed;
			delayed.DelaySeconds = rtt * 0.5;
			delayed.Now = WalkClock;
			for (auto &transport : engine::net::MakeLoopbackTransport(2))
				Transports.push_back(
					std::make_unique<engine::net::LossyTransport>(std::move(transport), delayed)
				);
			Server = std::make_unique<engine::replication::Listener>(
				*Transports[0], engine::replication::ListenerSettings{}
			);
			for (const auto &component : engine::replication::DefaultReplicatedComponents()) {
				Server->Authority().Replicate(Name(component.Name), component.Detection, component.Resource);
				if (!component.Suppressor.empty())
					Server->Authority().SuppressWhenTagged(Name(component.Name), Name(component.Suppressor));
			}
			REQUIRE(client::BuildReplicatedWorld(Replica, ReplicaSystems, {}) != nullptr);
			Replica.SetAdoptOnly(true);
			Client = std::make_unique<engine::replication::Connector>(
				*Transports[1], Transports[0]->Local(), walkClock
			);
		}

		~Walk() {
			engine::parallel::Jobs::Stop();
		}

		Walk(const Walk &) = delete;
		Walk &operator=(const Walk &) = delete;

		int FramesIn(double seconds) const {
			return int(std::lround(seconds * Rate));
		}

		// The authority's half of a tick: the moves that arrived, a step, a
		// publication.
		void Serve() {
			Server->Poll(walkClock);
			for (const auto &submission : Server->Inputs())
				for (const engine::replication::Input &input : submission.Inputs) {
					engine::game::MoveInput move;
					if (engine::game::DecodeMoveInput(input.Bytes, move))
						(void)engine::game::ApplyMoveInput(World, Ada, move, input.Tick);
				}
			Server->ClearInputs();
			World.ClearChanges();
			World.SetFrame(FrameSeconds, 0.0f);
			WorldSystems.Tick(World, FrameSeconds);
			Server->Publish(World, ++Beat, walkClock);
			Server->Advance(walkClock);
		}

		// The client's arrivals and reconcile, as `Client::PollServer` runs them.
		void Receive() {
			Client->Poll(Replica, walkClock);
			client::ForgetReplicatedRows(Replica, Client->Forgotten());
			Client->ClearForgotten();
			client::RecordReplicatedTick(Replica, Client->Applied());
			if (Replica.Resource<engine::scene::LocalPlayer>() != nullptr)
				client::ReconcileLocalPlayerPrediction(Replica, Client->Applied(), Client->Unconfirmed());
		}

		// The client's move for this tick, submitted and predicted as
		// `Client::SubmitMove` does, then the frame presented. `direction` is
		// read in the drawn body's crossings, as a camera that turned with it
		// reads a held key, and the move is stamped with them.
		void Submit(const Vector3 &direction) {
			if (const auto *local = Replica.Resource<engine::scene::LocalPlayer>()) {
				Vector3 world = direction;
				engine::scene::PortalTransit went;
				const Entity root = Prediction() != nullptr ? Prediction()->Root : NULL_ENTITY;
				if (engine::scene::DrawnTransitOf(Replica, root, went))
					world = went.Frame.VectorToWorldSpace(direction);
				REQUIRE(engine::scene::SetLocalMove(Replica, world, false));
				engine::game::MoveInput move = engine::game::ReadLocalMove(Replica, local->Instance);
				move.StepSeconds = FrameSeconds;
				if (Client->Submit(++InputTick, engine::game::EncodeMoveInput(move), walkClock))
					client::PredictLocalPlayerMove(Replica, move, FrameSeconds);
			}
			Replica.SetFrame(FrameSeconds, 0.0f);
			ReplicaSystems.Tick(Replica, FrameSeconds);
			Replica.FlushSignals();
			Client->Advance(walkClock);
		}

		// One tick of both, with no move until the client is playing.
		void Tick(const Vector3 &direction = {}) {
			walkClock += FrameSeconds;
			Serve();
			Receive();
			Submit(direction);
		}

		// Joins, names the viewer, and lets the character settle on the floor.
		void Join() {
			for (int tick = 0; tick < FramesIn(5.0) && !Client->Joined(); ++tick)
				Tick();
			REQUIRE(Client->Joined());
			for (int tick = 0; tick < FramesIn(0.5); ++tick)
				Tick();
			const Entity players =
				engine::scene::ServiceOf(Replica, engine::ecs::Classes::Find(Name("Players")));
			REQUIRE(players != NULL_ENTITY);
			const Entity mine = Replica.FindFirstChild(players, "Ada");
			REQUIRE(mine != NULL_ENTITY);
			Replica.SetResource(engine::scene::LocalPlayer{mine});
			for (int tick = 0; tick < FramesIn(1.0); ++tick)
				Tick();
			REQUIRE(Prediction() != nullptr);
			REQUIRE(Prediction()->Active);
		}

		const client::LocalPlayerPrediction *Prediction() const {
			return Replica.Resource<client::LocalPlayerPrediction>();
		}

		// Where the replica draws its own character's root this frame.
		Vector3 Drawn() const {
			const auto *drawn = Replica.Resource<engine::scene::RenderPose>();
			REQUIRE(drawn != nullptr);
			REQUIRE(drawn->Root != NULL_ENTITY);
			return drawn->Frame.Position;
		}

		// How many riders the replica's presentation draws for its own root.
		size_t DrawnRiders() const {
			std::array<engine::scene::WormholeState, engine::scene::MAX_SCENE_WORMHOLES> pairs;
			const size_t count = engine::scene::ResolveWormholes(Replica, pairs);
			std::array<engine::scene::WormholeRiderState, engine::scene::MAX_SCENE_WORMHOLE_RIDERS> riders;
			engine::scene::WormholeEyeState eye;
			const size_t drawn =
				engine::scene::ResolveWormholeRiders(Replica, std::span(pairs.data(), count), riders, eye);
			const Entity root = Prediction()->Root;
			size_t own = 0;
			for (size_t index = 0; index < drawn; ++index)
				if (riders[index].Entity == root.Id) ++own;
			return own;
		}
	};

	// What a walk through the doorway looked like from the client.
	struct WalkRecord {
		// The largest move a reconcile made to the prediction of the newest move.
		float WorstCorrection = 0.0f;
		// The largest move a reconcile made to the drawn pose.
		float WorstPop = 0.0f;
		// The largest step the drawn root took toward +Z, against the walk.
		float WorstBackward = 0.0f;
		// Frames on which the drawn root moved more than a stud: the crossing.
		int Jumps = 0;
		// Frames on which the replica drew its own root as more than one rider.
		int Doubled = 0;
		bool PredictedRide = false;
		bool AuthorityRode = false;
		// Frames on which the drawn root reported a crossing its row did not
		// hold yet (`scene::DrawnTransitOf`), so the camera turned with it.
		int TransitLead = 0;
	};

	// Walks Ada along -Z for `seconds`, recording every frame.
	WalkRecord WalkThrough(Walk &walk, double seconds) {
		WalkRecord record;
		const Vector3 forward{0.0f, 0.0f, -1.0f};
		Vector3 last = walk.Drawn();
		for (int tick = 0; tick < walk.FramesIn(seconds); ++tick) {
			walkClock += walk.FrameSeconds;
			walk.Serve();
			record.AuthorityRode = record.AuthorityRode || walk.World.Has<WormholeRider>(walk.Root);
			const CFrame predicted = walk.Prediction()->Frame;
			const Vector3 shown = predicted.Position + walk.Prediction()->PositionCorrection;
			walk.Receive();
			// No new move between the two, so any change is the reconcile's:
			// what it moved the prediction by, and what it moved the drawn pose
			// by once its correction is added back.
			const float correction = (walk.Prediction()->Frame.Position - predicted.Position).Magnitude();
			record.WorstCorrection = std::max(record.WorstCorrection, correction);
			const float pop =
				(walk.Prediction()->Frame.Position + walk.Prediction()->PositionCorrection - shown)
					.Magnitude();
			record.WorstPop = std::max(record.WorstPop, pop);
			walk.Submit(forward);
			record.PredictedRide = record.PredictedRide || walk.Prediction()->Throat.Riding;
			const Vector3 drawn = walk.Drawn();
			const Vector3 step = drawn - last;
			last = drawn;
			if (step.Magnitude() > 1.0f)
				++record.Jumps;
			else
				record.WorstBackward = std::max(record.WorstBackward, step.Z);
			if (walk.DrawnRiders() > 1) ++record.Doubled;
			engine::scene::PortalTransit drawnTransit;
			const auto *row = walk.Replica.Get<engine::scene::PortalTransit>(walk.Prediction()->Root);
			if (engine::scene::DrawnTransitOf(walk.Replica, walk.Prediction()->Root, drawnTransit) &&
				drawnTransit.Serial > (row == nullptr ? 0u : row->Serial))
				++record.TransitLead;
		}
		return record;
	}
}

TEST_CASE(
	"a replica predicts its own character through a doorway pair and is not corrected",
	"[client][replication][wormhole][prediction]"
) {
	const int rate = GENERATE(30, 60, 144, 240);
	const double rtt = GENERATE(0.0, 0.1);
	// Mouth B square with mouth A, or a quarter turn round, which turns the
	// body as it comes out.
	const float turn = GENERATE(0.0f, 1.5707964f);
	CAPTURE(rate, rtt, turn);
	Walk walk(rate, rtt, nullptr, turn);
	walk.Join();
	const WalkRecord record = WalkThrough(walk, 3.0);
	CAPTURE(
		record.WorstCorrection,
		record.WorstPop,
		record.WorstBackward,
		record.Jumps,
		record.Doubled,
		record.TransitLead
	);
	CHECK(record.AuthorityRode);
	// The replica's own prediction rode the throat, not the authority's pose.
	CHECK(record.PredictedRide);
	// Reconciles agree with what was predicted, through the throat as well,
	// and never move what is drawn.
	CHECK(record.WorstCorrection < 0.1f);
	CHECK(record.WorstPop < 0.1f);
	// Drawn once, and through the throat in one jump.
	CHECK(record.Doubled == 0);
	CHECK(record.Jumps == 1);
	// Walking -Z throughout, a square pair never draws a step back.
	if (turn == 0.0f) CHECK(record.WorstBackward < 0.01f);
	// With the link delayed, the drawn body reported its crossing before the
	// authority's row did.
	if (rtt > 0.0) CHECK(record.TransitLead > 0);
	// Out of mouth B and walking on from it; once it stops, drawn where the
	// authority put it.
	for (int tick = 0; tick < walk.FramesIn(1.0); ++tick)
		walk.Tick();
	const Vector3 drawn = walk.Drawn();
	const Vector3 authority = walk.World.Get<engine::scene::Transform>(walk.Root)->Frame.Position;
	CAPTURE(drawn.X, drawn.Z, authority.X, authority.Z);
	CHECK((drawn - Vector3{20.0f, drawn.Y, -6.0f}).Magnitude() > 10.0f);
	CHECK((drawn - authority).Magnitude() < 0.1f);
	CHECK_FALSE(walk.Prediction()->Throat.Riding);
	CHECK_FALSE(walk.Replica.Has<WormholeRider>(walk.Prediction()->Root));
	// The drawn crossing is the authority's once its row arrives.
	engine::scene::PortalTransit drawnTransit;
	REQUIRE(engine::scene::DrawnTransitOf(walk.Replica, walk.Prediction()->Root, drawnTransit));
	CHECK(drawnTransit.Serial == walk.World.Get<engine::scene::PortalTransit>(walk.Root)->Serial);
}

TEST_CASE(
	"a replica predicts its character up to a cross-world doorway's handoff and no further",
	"[client][replication][wormhole][prediction]"
) {
	const int rate = GENERATE(30, 60, 144, 240);
	const double rtt = GENERATE(0.0, 0.1);
	CAPTURE(rate, rtt);
	// Mouth B is a stand-in for a mouth in "far": the authority holds the
	// rider at its edge for the transfer, which `script` makes and which
	// `server/tests/WormholeWalk.cpp` completes between two servers.
	Walk walk(rate, rtt, "far");
	walk.Join();
	const WalkRecord record = WalkThrough(walk, 3.0);
	CAPTURE(record.WorstCorrection, record.WorstPop, record.Jumps, record.Doubled);
	CHECK(record.AuthorityRode);
	CHECK(record.PredictedRide);
	CHECK(record.WorstCorrection < 0.1f);
	CHECK(record.WorstPop < 0.1f);
	CHECK(record.Doubled == 0);
	// Held in the throat with the authority: never placed out of the stand-in
	// in this world.
	REQUIRE(walk.World.Has<WormholeRider>(walk.Root));
	CHECK(walk.Prediction()->Throat.Riding);
	CHECK(walk.Replica.Has<WormholeRider>(walk.Prediction()->Root));
	const Vector3 drawn = walk.Drawn();
	const Vector3 authority = walk.World.Get<engine::scene::Transform>(walk.Root)->Frame.Position;
	CAPTURE(drawn.X, drawn.Z, authority.X, authority.Z);
	CHECK((drawn - authority).Magnitude() < 0.1f);
	CHECK(drawn.Z > -8.0f);
}
