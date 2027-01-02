// The owning client of a Play run predicts its own character.
//
// The authority applies a key press on the tick after it is read and the
// replica then draws other bodies a jitter budget behind the newest snapshot.
// Drawing the local character through that same buffer is a character that
// starts and stops several frames after the key, which is the delay this suite
// pins: the replica draws its own character from the local prediction, and the
// authority only corrects it.

#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <client/Replicated.hpp>
#include <client/Scene.hpp>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <studio/PlayLink.hpp>
#include <vector>

TEST_SUITE_ID("studio.playprediction")
TEST_DEPENDS("studio.playlink")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::Transform;
using engine::world::Universe;
using engine::world::WorldId;
using engine::world::WorldSettings;

namespace {
	// Removes the default `PlayerScriptsLoader` so the client runs no camera or
	// control script; `PlayerModule` stays for the character controller.
	void DropPlayerScriptsLoader(Store &store, Entity playerModule) {
		REQUIRE(playerModule != engine::ecs::NULL_ENTITY);
		const Entity loader =
			store.FindFirstChild(store.ParentOf(playerModule), "PlayerScriptsLoader", false);
		if (loader != engine::ecs::NULL_ENTITY) store.DestroyInstance(loader);
	}

	constexpr double TICK_RATE = 60.0;
	constexpr float FRAME_SECONDS = 1.0f / static_cast<float>(TICK_RATE);

	// An authority furnished the way `Editor::BuildWorld` furnishes one, with a
	// floor, and one play client admitted to it. With a `ledge` the client
	// spawns on a 20 stud square platform that high, over the floor. With a
	// `gravity` the authority's `Workspace.Gravity` is set before the join.
	struct Session {
		Universe Worlds;
		WorldId Authority;
		studio::PlayLink Link;
		Entity Root;
		// The authority's runtime, which binds the character controller as
		// `Editor::BeginRun`'s `StartWorldScripts` does.
		std::shared_ptr<engine::script::Runtime> Scripts;

		explicit Session(float ledge = 0.0f, std::optional<float> gravity = std::nullopt) {
			engine::parallel::Jobs::Start(1);
			engine::scene::RegisterSceneComponents();
			engine::scene::RegisterSceneClasses();

			WorldSettings settings;
			settings.Name = Name("Scene");
			settings.TickRate = TICK_RATE;
			Authority = Worlds.Create(settings);
			Worlds.Enter(Authority, [this, ledge](Store &store, engine::ecs::Scheduler &systems) {
				client::InstallPresentation(store, systems, 256);
				engine::scene::InstallServices(store);
				// The engine's default player scripts, as `Editor::PrepareWorld` installs
				// them, for the character controller the run binds. Without the loader:
				// this case aims the eye and holds the move itself.
				DropPlayerScriptsLoader(store, engine::script::InstallDefaultPlayerScripts(store));
				engine::physics::PreparePhysicsWorld(store);
				engine::physics::RegisterPhysicsSystems(systems);
				engine::scene::PrepareGravity(store);
				engine::scene::RegisterGravitySystem(systems);
				engine::scene::RegisterOwnershipSystem(systems);

				engine::scene::PartDesc floor;
				floor.Size = Vector3{400.0f, 4.0f, 400.0f};
				floor.Frame = CFrame(Vector3{0.0f, -2.0f, 0.0f});
				floor.Simulated = false;
				const Entity ground = engine::scene::MakePart(store, floor);
				store.SetParent(ground, engine::scene::WorkspaceOf(store));
				Entity spawn = ground;
				if (ledge > 0.0f) {
					engine::scene::PartDesc platform;
					platform.Size = Vector3{20.0f, ledge, 20.0f};
					platform.Frame = CFrame(Vector3{0.0f, ledge * 0.5f, 0.0f});
					platform.Simulated = false;
					spawn = engine::scene::MakePart(store, platform);
					store.SetParent(spawn, engine::scene::WorkspaceOf(store));
				}
				store.SetInstanceName(spawn, "SpawnLocation");

				engine::script::RuntimeLimits limits;
				limits.Role = engine::script::HostRole::OfServer();
				std::string failure;
				Scripts = engine::game::StartWorldScripts(store, systems, limits, failure);
				INFO(failure);
				REQUIRE(Scripts != nullptr);
			});

			if (gravity.has_value()) {
				SetGravity(Authority, *gravity);
			}

			std::string error;
			REQUIRE(Link.Start(Worlds, Authority, TICK_RATE, error));
			Worlds.Enter(Authority, [&](Store &store) {
				const auto *rig =
					store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, Link.Player()));
				REQUIRE(rig != nullptr);
				Root = rig->Root;
			});
		}

		~Session() {
			Link.Stop(Worlds);
			engine::parallel::Jobs::Stop();
		}

		Session(const Session &) = delete;
		Session &operator=(const Session &) = delete;

		// One editor frame: the link, the universe's tick, then the client's
		// presentation, in `Editor::Simulate` and `Editor::Present` order.
		void Frame() {
			Link.AdvanceNetwork(FRAME_SECONDS);
			Link.Step(Worlds);
			Worlds.Tick(FRAME_SECONDS);
			Worlds.Present(Link.ReplicaWorld(), FRAME_SECONDS, 1.0f);
		}

		// The same for a frame of any length, drawn at the time it shows.
		void FrameOf(float seconds) {
			Link.AdvanceNetwork(seconds);
			Link.Step(Worlds);
			Worlds.Tick(seconds);
			Worlds.Present(Link.ReplicaWorld(), seconds, Worlds.AlphaOf(Link.ReplicaWorld()));
		}

		// Hangs a big solid part on the character's front, as an accessory whose
		// author left `CanCollide` on.
		void Wear() {
			Worlds.Enter(Authority, [this](Store &store) {
				engine::scene::PartDesc desc;
				desc.Size = Vector3{3.0f, 3.0f, 1.0f};
				desc.Simulated = false;
				const CFrame offset(Vector3{0.0f, 0.5f, -1.25f});
				desc.Frame = store.Get<Transform>(Root)->Frame * offset;
				const Entity worn = engine::scene::MakePart(store, desc);
				store.SetInstanceName(worn, "Worn");
				store.Set(worn, engine::scene::CharacterLimb{.Root = Root, .Offset = offset});
				REQUIRE(store.SetParent(worn, store.ParentOf(Root)));
			});
		}

		// Holds a walk along a direction of the world.
		void Walk(const Vector3 &direction) {
			Worlds.Enter(Link.ReplicaWorld(), [&direction](Store &store) {
				REQUIRE(engine::scene::SetLocalMove(store, direction, false));
			});
		}

		// Where the client draws its root, which the camera follows as well.
		Vector3 DrawnRoot() {
			Vector3 at;
			Worlds.Enter(Link.ReplicaWorld(), [&](Store &store) {
				const auto *drawn = store.Resource<engine::scene::RenderPose>();
				REQUIRE(drawn != nullptr);
				REQUIRE(drawn->Root == Root);
				at = drawn->Frame.Position;
			});
			return at;
		}

		// Puts the link on a simulated network, from here on.
		void Network(std::string_view spec) {
			std::string error;
			const auto profile = engine::net::ParseProfileSpec(spec, {}, error);
			INFO(error);
			REQUIRE(profile);
			Link.SetNetwork({*profile, {}, 7, {}});
		}

		// Sets `Workspace.Gravity` in a world, as a script would.
		void SetGravity(WorldId world, float down) {
			Worlds.Enter(world, [down](Store &store) {
				REQUIRE(
					store.SetProperty(engine::scene::WorkspaceOf(store), Name("Gravity"), &down, sizeof(down))
				);
			});
		}

		// `Workspace.Gravity` as a world reads it.
		float GravityIn(WorldId world) {
			float down = 0.0f;
			Worlds.Enter(world, [&down](Store &store) {
				REQUIRE(
					store.GetProperty(engine::scene::WorkspaceOf(store), Name("Gravity"), &down, sizeof(down))
				);
			});
			return down;
		}

		// Taps jump, as the replica's `ControlModule` does for one frame of the
		// space bar: `Humanoid.Jump` set and released, which latches one jump.
		void Jump() {
			Worlds.Enter(Link.ReplicaWorld(), [](Store &store) {
				REQUIRE(engine::scene::SetLocalJump(store, true));
				REQUIRE(engine::scene::SetLocalJump(store, false));
			});
		}

		// Holds W or lets it go, as the `ControlModule` turns it into
		// `Player:Move(forward, true)`.
		void Hold(bool forward) {
			Worlds.Enter(Link.ReplicaWorld(), [forward](Store &store) {
				REQUIRE(
					engine::scene::SetLocalMove(
						store, engine::core::Vector3{0.0f, 0.0f, forward ? -1.0f : 0.0f}, true
					)
				);
			});
		}

		Vector3 AuthorityRoot() {
			Vector3 at;
			Worlds.Enter(Authority, [&](Store &store) { at = store.Get<Transform>(Root)->Frame.Position; });
			return at;
		}

		// Where the client draws its own character's torso this frame.
		std::optional<Vector3> DrawnTorso() {
			std::optional<Vector3> at;
			Worlds.Enter(Link.ReplicaWorld(), [&](Store &store) {
				const auto *list = store.Resource<engine::render::DrawList>();
				if (list == nullptr) return;
				for (const auto &instance : list->Instances) {
					const auto *limb = store.Get<engine::scene::CharacterLimb>(Entity(instance.Source));
					if (limb != nullptr && limb->Root == Root &&
						store.InstanceNameOf(Entity(instance.Source)).Text() == "Torso") {
						at = instance.Frame.Position;
						return;
					}
				}
			});
			return at;
		}
	};
}

TEST_CASE(
	"a play client predicts its walk, wall, ledge and fall with the authority",
	"[studio][playlink][prediction]"
) {
	SECTION("a play client draws its own walk on the frame the key goes down") {
		Session session;
		for (int frame = 0; frame < 45; frame++) {
			session.Frame();
		}
		const Vector3 authorityStart = session.AuthorityRoot();
		const std::optional<Vector3> drawnStart = session.DrawnTorso();
		REQUIRE(drawnStart.has_value());

		// Frames until each side has moved a few centimetres, counted from the
		// frame the key was first read.
		session.Hold(true);
		std::optional<int> authorityMoved;
		std::optional<int> drawnMoved;
		for (int frame = 1; frame <= 30; frame++) {
			session.Frame();
			const Vector3 authority = session.AuthorityRoot();
			const std::optional<Vector3> drawn = session.DrawnTorso();
			REQUIRE(drawn.has_value());
			if (!authorityMoved && (authority - authorityStart).Magnitude() > 0.05f) authorityMoved = frame;
			if (!drawnMoved && (*drawn - *drawnStart).Magnitude() > 0.05f) drawnMoved = frame;
		}
		REQUIRE(authorityMoved.has_value());
		REQUIRE(drawnMoved.has_value());
		INFO("authority moved on frame " << *authorityMoved << ", client drew it on frame " << *drawnMoved);
		CHECK(*drawnMoved <= *authorityMoved);

		// Walking steadily, the drawn character is where the authority is, not a
		// snapshot buffer behind it. Half a tick of walking either way, plus the
		// wire's own position error.
		const Vector3 authority = session.AuthorityRoot() - authorityStart;
		const Vector3 drawn = *session.DrawnTorso() - *drawnStart;
		INFO("authority walked " << authority.Magnitude() << ", client drew " << drawn.Magnitude());
		CHECK(std::abs(drawn.Magnitude() - authority.Magnitude()) < 16.0f * FRAME_SECONDS * 1.5f);

		// And it stops on the frame the key comes up.
		session.Hold(false);
		session.Frame();
		const Vector3 released = *session.DrawnTorso();
		for (int frame = 0; frame < 10; frame++) {
			session.Frame();
		}
		const Vector3 rest = *session.DrawnTorso();
		INFO("drawn moved " << (rest - released).Magnitude() << " after the key came up");
		CHECK((rest - released).Magnitude() < 16.0f * FRAME_SECONDS * 1.5f);
	}

	SECTION("a play client walking into a wall is held at it by the authority") {
		Session session;
		const float startZ = session.AuthorityRoot().Z;
		session.Worlds.Enter(session.Authority, [&](Store &store) {
			engine::scene::PartDesc wall;
			wall.Size = Vector3{40.0f, 10.0f, 1.0f};
			wall.Frame = CFrame(Vector3{0.0f, 5.0f, startZ - 6.0f});
			wall.Simulated = false;
			store.SetParent(engine::scene::MakePart(store, wall), engine::scene::WorkspaceOf(store));
		});
		for (int frame = 0; frame < 45; frame++) {
			session.Frame();
		}
		const std::optional<Vector3> drawnStart = session.DrawnTorso();
		REQUIRE(drawnStart.has_value());

		// Two seconds pressed against the wall. The client clips its predicted
		// walk the way the authority clips the real one, so the two agree and no
		// correction builds up while the key is held.
		session.Hold(true);
		for (int frame = 0; frame < 120; frame++) {
			session.Frame();
		}
		const Vector3 authority = session.AuthorityRoot();
		const Vector3 drawn = *session.DrawnTorso();
		INFO("authority z " << authority.Z << ", drawn z " << drawn.Z << ", start z " << startZ);
		CHECK(authority.Z > startZ - 6.0f);
		CHECK(std::abs((drawn.Z - drawnStart->Z) - (authority.Z - startZ)) < 16.0f * FRAME_SECONDS);
	}

	SECTION("a play client falls off a ledge, lands and jumps with the authority") {
		// One tick of the fastest motion here: a walk plus a four stud fall.
		const float tick = Vector3{16.0f, 9.0f, 0.0f}.Magnitude() * FRAME_SECONDS;

		Session session(4.0f);
		for (int frame = 0; frame < 45; frame++) {
			session.Frame();
		}
		const Vector3 authorityStart = session.AuthorityRoot();
		const std::optional<Vector3> drawnStart = session.DrawnTorso();
		REQUIRE(drawnStart.has_value());
		REQUIRE(authorityStart.Y > 4.0f);

		// Off the edge, ten studs away, and down four studs onto the floor.
		session.Hold(true);
		std::optional<int> authorityFell;
		std::optional<int> drawnFell;
		float worst = 0.0f;
		for (int frame = 1; frame <= 90; frame++) {
			session.Frame();
			const Vector3 authority = session.AuthorityRoot() - authorityStart;
			const Vector3 drawn = *session.DrawnTorso() - *drawnStart;
			if (!authorityFell && authority.Y < -0.05f) authorityFell = frame;
			if (!drawnFell && drawn.Y < -0.05f) drawnFell = frame;
			worst = std::max(worst, (drawn - authority).Magnitude());
		}
		REQUIRE(authorityFell.has_value());
		REQUIRE(drawnFell.has_value());
		INFO("authority fell on frame " << *authorityFell << ", client drew it on frame " << *drawnFell);
		CHECK(*drawnFell <= *authorityFell);
		INFO("drawn strayed " << worst << " from the authority, a tick is " << tick);
		CHECK(worst <= tick);

		// Landed on the floor four studs down, and drawn there.
		session.Hold(false);
		for (int frame = 0; frame < 20; frame++) {
			session.Frame();
		}
		const Vector3 landed = session.AuthorityRoot() - authorityStart;
		const Vector3 drawnLanded = *session.DrawnTorso() - *drawnStart;
		CHECK(std::abs(landed.Y + 4.0f) < 0.1f);
		CHECK((drawnLanded - landed).Magnitude() < 0.1f);

		// A jump rises on the frame it is pressed, and its whole arc stays with
		// the authority's.
		const Vector3 jumpStart = session.AuthorityRoot();
		const Vector3 drawnJumpStart = *session.DrawnTorso();
		session.Jump();
		std::optional<int> authorityRose;
		std::optional<int> drawnRose;
		worst = 0.0f;
		for (int frame = 1; frame <= 90; frame++) {
			session.Frame();
			const Vector3 authority = session.AuthorityRoot() - jumpStart;
			const Vector3 drawn = *session.DrawnTorso() - drawnJumpStart;
			if (!authorityRose && authority.Y > 0.05f) authorityRose = frame;
			if (!drawnRose && drawn.Y > 0.05f) drawnRose = frame;
			worst = std::max(worst, (drawn - authority).Magnitude());
		}
		REQUIRE(authorityRose.has_value());
		REQUIRE(drawnRose.has_value());
		INFO("authority rose on frame " << *authorityRose << ", client drew it on frame " << *drawnRose);
		CHECK(*drawnRose <= *authorityRose);
		INFO("drawn strayed " << worst << " from the authority during the jump");
		CHECK(worst <= tick);
		CHECK(
			(*session.DrawnTorso() - drawnJumpStart - (session.AuthorityRoot() - jumpStart)).Magnitude() <
			0.1f
		);
	}

	SECTION("workspace gravity reaches a play client before and after it joins, and its fall follows") {
		// Set before the join: the snapshot carries it.
		Session session(4.0f, 20.0f);
		for (int frame = 0; frame < 45; frame++) {
			session.Frame();
		}
		CHECK(session.GravityIn(session.Link.ReplicaWorld()) == 20.0f);

		// The fall off the ledge under it stays within a tick of the authority.
		const float tick = Vector3{16.0f, std::sqrt(2.0f * 20.0f * 4.0f), 0.0f}.Magnitude() * FRAME_SECONDS;
		const Vector3 authorityStart = session.AuthorityRoot();
		const Vector3 drawnStart = *session.DrawnTorso();
		session.Hold(true);
		float worst = 0.0f;
		for (int frame = 0; frame < 90; frame++) {
			session.Frame();
			const Vector3 authority = session.AuthorityRoot() - authorityStart;
			worst = std::max(worst, (*session.DrawnTorso() - drawnStart - authority).Magnitude());
		}
		session.Hold(false);
		REQUIRE(session.AuthorityRoot().Y < authorityStart.Y - 3.9f);
		INFO("drawn strayed " << worst << ", a tick is " << tick);
		CHECK(worst <= tick);

		// Turned mid-game: only the change crosses, and the client follows.
		for (int frame = 0; frame < 10; frame++) {
			session.Frame();
		}
		session.SetGravity(session.Authority, 5.0f);
		session.Frame();
		CHECK(session.GravityIn(session.Link.ReplicaWorld()) == 5.0f);
	}
}

TEST_CASE(
	"a play client walks evenly every way it turns, however long its frames are",
	"[studio][playlink][prediction]"
) {
	// Shorter than a tick, longer than one, and in no order.
	const std::vector<std::vector<float>> paces{
		{1.0f / 144.0f},
		{1.0f / 75.0f},
		{1.0f / 45.0f},
		{1.0f / 25.0f},
		{0.007f, 0.021f, 0.012f, 0.035f, 0.004f},
	};
	constexpr float SPEED = 16.0f;
	constexpr int WAYS = 12;
	for (const std::vector<float> &pace : paces) {
		INFO("frames of " << pace.front() << " s, " << pace.size() << " lengths");
		Session session;
		session.Wear();
		for (int frame = 0; frame < 45; frame++)
			session.Frame();

		size_t at = 0;
		float slowest = 1.0f, fastest = 1.0f, furthest = 0.0f;
		for (int way = 0; way < WAYS; way++) {
			const float turn = 6.2831853f * static_cast<float>(way) / static_cast<float>(WAYS);
			const Vector3 direction{std::cos(turn), 0.0f, std::sin(turn)};
			session.Walk(direction);
			std::optional<Vector3> before;
			for (float walked = 0.0f; walked < 0.6f;) {
				const float seconds = pace[at++ % pace.size()];
				session.FrameOf(seconds);
				walked += seconds;
				// The turn itself takes a tick to be heard.
				if (walked < 0.15f) continue;
				const Vector3 drawn = session.DrawnRoot();
				if (before) {
					const Vector3 step = drawn - *before;
					const float share = (step.X * direction.X + step.Z * direction.Z) / (SPEED * seconds);
					slowest = std::min(slowest, share);
					fastest = std::max(fastest, share);
				}
				before = drawn;
				// The authority is on its last tick and the picture is part of one past it.
				const float ahead =
					SPEED * FRAME_SECONDS * session.Worlds.AlphaOf(session.Link.ReplicaWorld());
				const Vector3 apart = drawn - (session.AuthorityRoot() + direction * ahead);
				furthest = std::max(furthest, std::hypot(apart.X, apart.Z));
			}
		}
		INFO("a frame's step was " << slowest << " to " << fastest << " of an even walk");
		CHECK(slowest > 0.5f);
		CHECK(fastest < 1.5f);
		INFO("drawn at most " << furthest << " from the authority");
		CHECK(furthest < 0.15f);
	}
}

TEST_CASE(
	"a play client on a simulated network walks at once and ends where the authority put it",
	"[studio][playlink][prediction][network]"
) {
	SECTION("the walk starts on the key's frame and the authority hears of it later") {
		Session session;
		session.Network("off,latency-ms=100");
		for (int frame = 0; frame < 90; frame++)
			session.Frame();
		const Vector3 authorityStart = session.AuthorityRoot();
		const std::optional<Vector3> drawnStart = session.DrawnTorso();
		REQUIRE(drawnStart.has_value());

		session.Hold(true);
		std::optional<int> authorityMoved;
		std::optional<int> drawnMoved;
		for (int frame = 1; frame <= 60; frame++) {
			session.Frame();
			if (!authorityMoved && (session.AuthorityRoot() - authorityStart).Magnitude() > 0.05f)
				authorityMoved = frame;
			if (!drawnMoved && (*session.DrawnTorso() - *drawnStart).Magnitude() > 0.05f) drawnMoved = frame;
		}
		REQUIRE(authorityMoved.has_value());
		REQUIRE(drawnMoved.has_value());
		INFO("authority moved on frame " << *authorityMoved << ", client drew it on frame " << *drawnMoved);
		// Six frames is 100 ms at 60 Hz, one way.
		CHECK(*authorityMoved >= *drawnMoved + 6);
		CHECK(*drawnMoved <= 4);

		session.Hold(false);
		for (int frame = 0; frame < 90; frame++)
			session.Frame();
		const Vector3 authority = session.AuthorityRoot() - authorityStart;
		const Vector3 drawn = *session.DrawnTorso() - *drawnStart;
		CHECK(authority.Magnitude() > 10.0f);
		CHECK((drawn - authority).Magnitude() < 0.1f);

		const auto &history = session.Link.History();
		REQUIRE(history.Size() > 10);
		const auto &now = history.Ago(0);
		CHECK(now.Link.RoundTripMilliseconds >= 199.0f);
		CHECK(now.Link.RoundTripMilliseconds < 300.0f);
		CHECK(now.Link.BytesReceived > 0);
		CHECK(now.Link.BytesSent > 0);
		CHECK(now.Received.Messages[static_cast<size_t>(engine::replication::MessageKind::Delta)] > 0);
		CHECK(now.Sent.Messages[static_cast<size_t>(engine::replication::MessageKind::Input)] > 0);
		CHECK(now.Prediction.Reconciles > 0);
	}

	SECTION(
		"losses, a change part way and an interruption leave the two halves agreeing, the same each run"
	) {
		const auto play = [] {
			Session session;
			session.Network("poor");
			std::vector<Vector3> path;
			const auto run = [&](int frames) {
				for (int frame = 0; frame < frames; frame++) {
					session.Frame();
					path.push_back(session.AuthorityRoot());
				}
			};
			run(120);
			session.Hold(true);
			run(60);
			session.Network("extreme");
			run(60);
			session.Link.InterruptNetwork(1.0);
			run(30);
			session.Hold(false);
			session.Network("off");
			run(600);
			const auto &lost = session.Link.History().Ago(0);
			CHECK(lost.Arriving.Dropped + lost.Leaving.Dropped > 0);
			CHECK(lost.Arriving.DroppedInterrupted + lost.Leaving.DroppedInterrupted > 0);
			path.push_back(*session.DrawnTorso());
			return path;
		};
		const std::vector<Vector3> first = play();
		const std::vector<Vector3> second = play();
		REQUIRE(first.size() == second.size());
		size_t agreed = 0;
		while (agreed < first.size() && first[agreed] == second[agreed])
			agreed++;
		INFO("two runs agree for " << agreed << " of " << first.size() << " frames");
		CHECK(agreed == first.size());

		// The torso is over the root, so what is left is the level distance.
		const Vector3 left = first.back() - first[first.size() - 2];
		CHECK(std::hypot(left.X, left.Z) < 0.1f);
	}
}

TEST_CASE("a play client walks a move once where the authority agrees", "[studio][playlink][prediction]") {
	Session session;
	for (int frame = 0; frame < 45; frame++)
		session.Frame();
	const auto confirmed = [&session] {
		uint64_t count = 0;
		session.Worlds.Enter(session.Link.ReplicaWorld(), [&count](Store &store) {
			if (const auto *prediction = store.Resource<client::LocalPlayerPrediction>())
				count = prediction->Confirmed;
		});
		return count;
	};
	const uint64_t before = confirmed();
	session.Hold(true);
	for (int frame = 0; frame < 120; frame++)
		session.Frame();
	INFO("confirmed " << confirmed() - before << " of 120 ticks");
	CHECK(confirmed() > before);
}
