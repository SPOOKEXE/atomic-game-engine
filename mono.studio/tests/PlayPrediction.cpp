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
#include <studio/PlayLink.hpp>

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
	// `Humanoid.GroundSnapDistance`'s default: how far one tick may carry a
	// walking capsule down onto the ground, as it rolls off a ledge's edge.
	constexpr float GROUND_SNAP = 0.5f;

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
			Link.Step(Worlds);
			Worlds.Tick(FRAME_SECONDS);
			Worlds.Present(Link.ReplicaWorld(), FRAME_SECONDS, 1.0f);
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
		std::optional<Vector3> DrawnLimb() {
			std::optional<Vector3> at;
			Worlds.Enter(Link.ReplicaWorld(), [&](Store &store) {
				const auto *list = store.Resource<engine::render::DrawList>();
				if (list == nullptr) return;
				for (const auto &instance : list->Instances) {
					const auto *limb = store.Get<engine::scene::CharacterLimb>(Entity(instance.Source));
					if (limb != nullptr && limb->Root == Root) {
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
	"a play client draws its own walk on the frame the key goes down", "[studio][playlink][prediction]"
) {
	Session session;
	for (int frame = 0; frame < 45; frame++) {
		session.Frame();
	}
	const Vector3 authorityStart = session.AuthorityRoot();
	const std::optional<Vector3> drawnStart = session.DrawnLimb();
	REQUIRE(drawnStart.has_value());

	// Frames until each side has moved a few centimetres, counted from the
	// frame the key was first read.
	session.Hold(true);
	std::optional<int> authorityMoved;
	std::optional<int> drawnMoved;
	for (int frame = 1; frame <= 30; frame++) {
		session.Frame();
		const Vector3 authority = session.AuthorityRoot();
		const std::optional<Vector3> drawn = session.DrawnLimb();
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
	const Vector3 drawn = *session.DrawnLimb() - *drawnStart;
	INFO("authority walked " << authority.Magnitude() << ", client drew " << drawn.Magnitude());
	CHECK(std::abs(drawn.Magnitude() - authority.Magnitude()) < 16.0f * FRAME_SECONDS * 1.5f);

	// And it stops on the frame the key comes up.
	session.Hold(false);
	session.Frame();
	const Vector3 released = *session.DrawnLimb();
	for (int frame = 0; frame < 10; frame++) {
		session.Frame();
	}
	const Vector3 rest = *session.DrawnLimb();
	INFO("drawn moved " << (rest - released).Magnitude() << " after the key came up");
	CHECK((rest - released).Magnitude() < 16.0f * FRAME_SECONDS * 1.5f);
}

TEST_CASE(
	"a play client walking into a wall is held at it by the authority", "[studio][playlink][prediction]"
) {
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
	const std::optional<Vector3> drawnStart = session.DrawnLimb();
	REQUIRE(drawnStart.has_value());

	// Two seconds pressed against the wall. The client clips its predicted
	// walk the way the authority clips the real one, so the two agree and no
	// correction builds up while the key is held.
	session.Hold(true);
	for (int frame = 0; frame < 120; frame++) {
		session.Frame();
	}
	const Vector3 authority = session.AuthorityRoot();
	const Vector3 drawn = *session.DrawnLimb();
	INFO("authority z " << authority.Z << ", drawn z " << drawn.Z << ", start z " << startZ);
	CHECK(authority.Z > startZ - 6.0f);
	CHECK(std::abs((drawn.Z - drawnStart->Z) - (authority.Z - startZ)) < 16.0f * FRAME_SECONDS);
}

TEST_CASE(
	"a play client falls off a ledge, lands and jumps with the authority", "[studio][playlink][prediction]"
) {
	// One tick of the fastest motion here: a walk plus a four stud fall, and
	// the ground snap that carries a rounded base down over the edge.
	const float tick = Vector3{16.0f, 9.0f, 0.0f}.Magnitude() * FRAME_SECONDS + GROUND_SNAP;

	Session session(4.0f);
	for (int frame = 0; frame < 45; frame++) {
		session.Frame();
	}
	const Vector3 authorityStart = session.AuthorityRoot();
	const std::optional<Vector3> drawnStart = session.DrawnLimb();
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
		const Vector3 drawn = *session.DrawnLimb() - *drawnStart;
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
	const Vector3 drawnLanded = *session.DrawnLimb() - *drawnStart;
	CHECK(std::abs(landed.Y + 4.0f) < 0.1f);
	CHECK((drawnLanded - landed).Magnitude() < 0.1f);

	// A jump rises on the frame it is pressed, and its whole arc stays with
	// the authority's.
	const Vector3 jumpStart = session.AuthorityRoot();
	const Vector3 drawnJumpStart = *session.DrawnLimb();
	session.Jump();
	std::optional<int> authorityRose;
	std::optional<int> drawnRose;
	worst = 0.0f;
	for (int frame = 1; frame <= 90; frame++) {
		session.Frame();
		const Vector3 authority = session.AuthorityRoot() - jumpStart;
		const Vector3 drawn = *session.DrawnLimb() - drawnJumpStart;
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
	CHECK((*session.DrawnLimb() - drawnJumpStart - (session.AuthorityRoot() - jumpStart)).Magnitude() < 0.1f);
}

TEST_CASE(
	"workspace gravity reaches a play client before and after it joins, and its fall follows",
	"[studio][playlink][prediction]"
) {
	// Set before the join: the snapshot carries it.
	Session session(4.0f, 20.0f);
	for (int frame = 0; frame < 45; frame++) {
		session.Frame();
	}
	CHECK(session.GravityIn(session.Link.ReplicaWorld()) == 20.0f);

	// The fall off the ledge under it stays within a tick of the authority.
	const float tick =
		Vector3{16.0f, std::sqrt(2.0f * 20.0f * 4.0f), 0.0f}.Magnitude() * FRAME_SECONDS + GROUND_SNAP;
	const Vector3 authorityStart = session.AuthorityRoot();
	const Vector3 drawnStart = *session.DrawnLimb();
	session.Hold(true);
	float worst = 0.0f;
	for (int frame = 0; frame < 90; frame++) {
		session.Frame();
		const Vector3 authority = session.AuthorityRoot() - authorityStart;
		worst = std::max(worst, (*session.DrawnLimb() - drawnStart - authority).Magnitude());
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
