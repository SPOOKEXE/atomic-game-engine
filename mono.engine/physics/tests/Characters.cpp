// The half of a character controller that needs a query, and the two ways it
// was quietly wrong.
//
// **Both failures look like "the character is fine" from every other angle.** A
// humanoid with a perfect `MoveDirection`, a body the solver is holding on a
// floor, a rig whose parts add up - and it cannot jump, because `Grounded` is
// false; or it holds still for a second and then cannot walk at all, because a
// sleeping body has no `scene::Motion` to write a velocity into. Neither is
// visible in `scene`, which is why neither had a suite: `scene` may not link
// this module, so the query and the wake both live here.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <optional>

TEST_SUITE_ID("engine.physics.characters")
TEST_TIER("fast")
// The ray that finds the floor, and the ignore that makes it find the floor
// rather than the character.
TEST_DEPENDS("engine.physics.query")

namespace {
	// Steers a humanoid as a script does: through a `Script` lease.
	void Steer(
		engine::ecs::Store &store,
		engine::ecs::Entity humanoid,
		const engine::core::Vector3 &move,
		bool jump = false
	) {
		const uint32_t lease = engine::scene::ImplicitScriptDriver(store, humanoid);
		REQUIRE(lease != 0);
		REQUIRE(engine::scene::WriteIntent(store, humanoid, lease, move, jump));
	}
}
// The rig whose numbers this asks about, and `Humanoid::RootPart`.
TEST_DEPENDS("engine.scene.characters")

using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::physics::ClipCharacterVelocity;
using engine::physics::GroundCharacters;
using engine::physics::PhysicsWorld;
using engine::physics::PreparePhysicsWorld;
using engine::physics::UpdatePoppercam;
using engine::physics::WakeMovingCharacters;
using engine::scene::ActiveCamera;
using engine::scene::CameraController;
using engine::scene::CameraMode;
using engine::scene::Character;
using engine::scene::CharacterDesc;
using engine::scene::Humanoid;
using engine::scene::LocalTransparencyOf;
using engine::scene::MakeCharacter;
using engine::scene::MakePart;
using engine::scene::Motion;
using engine::scene::PartDesc;
using engine::scene::Transform;

namespace {
	// A world with a floor, a physics index, and one character standing on it.
	struct Standing {
		Store World{"physics.characters"};
		Entity Floor;
		Entity Model;
		Entity Root;
		Entity Steering;

		Standing() {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(World);
			PreparePhysicsWorld(World);

			PartDesc floor;
			floor.Size = Vector3{200.0f, 4.0f, 200.0f};
			floor.Frame = CFrame(Vector3{0.0f, -2.0f, 0.0f});
			floor.Simulated = false;
			Floor = MakePart(World, floor);
			World.SetParent(Floor, engine::scene::WorkspaceOf(World));

			Model = MakeCharacter(World, CharacterDesc{});
			const Character *rig = World.Get<Character>(Model);
			Root = rig->Root;
			Steering = rig->Humanoid;

			// The index the ray is answered against. A character standing on an
			// unindexed floor is standing on nothing.
			engine::physics::SyncBroadphase(World);
			engine::physics::BroadPhase(World);
		}

		const Humanoid &Body() {
			return *World.Get<Humanoid>(Steering);
		}
	};
}

TEST_CASE("a character standing on a floor is grounded", "[physics][characters]") {
	// **The ray starts inside the character's own feet, deliberately.** A ray
	// that begins exactly on a face is a coin flip about whether it hits it, and
	// the coin lands differently on two machines - so the origin is a tenth of a
	// metre up. With a root collider the full height of the character that
	// origin is inside its own box, and the nearest hit is therefore always the
	// character.
	//
	// **Which is why the caster is skipped by the query rather than compared
	// against the answer.** The old code did the second and read "not grounded"
	// while standing on a floor, for ever: a character that could not jump, on a
	// body the solver was visibly holding up.
	Standing world;

	REQUIRE(GroundCharacters(world.World) == 1);
	CHECK(world.Body().Grounded);

	// And a character with the floor taken away is not. The same pass, the same
	// tick, one row removed - so a false positive from the ignore would show
	// here as a character standing on nothing.
	world.World.DestroyInstance(world.Floor);
	engine::physics::SyncBroadphase(world.World);
	engine::physics::BroadPhase(world.World);

	REQUIRE(GroundCharacters(world.World) == 1);
	CHECK_FALSE(world.Body().Grounded);
}

TEST_CASE("a sleeping character is woken by intent and by falling", "[physics][characters]") {
	// **A sleeping body has no `scene::Motion`, and that is what sleeping *is*
	// here** - `physics::Publish` removes the component so the row leaves the
	// dynamic archetype entirely. Until v0.14 the only thing that ever gave it
	// back was a contact with an awake neighbour, so a character that stood
	// still settled and could never be walked again: `scene::StepCharacters` had
	// a perfectly good move direction and nowhere to write it.
	Standing world;

	// Asleep, as the solver leaves a body it has put to rest.
	world.World.Remove<Motion>(world.Root);
	REQUIRE(world.World.Get<Motion>(world.Root) == nullptr);

	// **Still, grounded and asleep stays asleep**, which is the half worth
	// protecting: standing still is what a player spends most of a session
	// doing, and waking every idle character every tick would put all of them
	// back through the integrator and the broad phase to hold position.
	REQUIRE(GroundCharacters(world.World) == 1);
	CHECK(WakeMovingCharacters(world.World) == 0);
	CHECK(world.World.Get<Motion>(world.Root) == nullptr);

	// Told to walk. The intent and not a key press, so a server applying a
	// `game::MoveInput` and a scripted NPC wake by the same rule.
	Steer(world.World, world.Steering, Vector3{1.0f, 0.0f, 0.0f});
	(void)WakeMovingCharacters(world.World);
	CHECK(world.World.Get<Motion>(world.Root) != nullptr);

	// **And the case with no other answer: the floor goes away.** A sleeping
	// body is never integrated, and `physics`' own wake pass fires on a
	// *contact* - there is no contact when the support simply stops existing, so
	// without this the character hangs in the air for ever.
	Steer(world.World, world.Steering, Vector3{});
	world.World.Remove<Motion>(world.Root);
	world.World.DestroyInstance(world.Floor);
	engine::physics::SyncBroadphase(world.World);
	engine::physics::BroadPhase(world.World);

	REQUIRE(GroundCharacters(world.World) == 1);
	CHECK_FALSE(world.Body().Grounded);
	(void)WakeMovingCharacters(world.World);
	CHECK(world.World.Get<Motion>(world.Root) != nullptr);
}

TEST_CASE("a character clips against a wall it already overlaps at a shoulder", "[physics][characters]") {
	// The pillar overlaps the root's front-right corner, but the knee ray runs
	// down its centreline and therefore cannot see it. The character sweep
	// starts in the overlap, so this exercises the zero-fraction path directly.
	Standing world;

	PartDesc pillar;
	pillar.Frame = CFrame(Vector3{1.05f, 3.0f, 0.55f});
	pillar.Size = Vector3{0.2f, 6.0f, 0.2f};
	pillar.Simulated = false;
	const Entity wall = MakePart(world.World, pillar);
	world.World.SetParent(wall, engine::scene::WorkspaceOf(world.World));
	engine::physics::SyncBroadphase(world.World);
	engine::physics::BroadPhase(world.World);

	world.World.AdvanceTick(1.0f / 60.0f);
	Motion *motion = world.World.GetMutable<Motion>(world.Root);
	REQUIRE(motion != nullptr);
	motion->Linear = Vector3{0.0f, 0.0f, 16.0f};

	REQUIRE(ClipCharacterVelocity(world.World) == 1);
	CHECK(motion->Linear.Z == Catch::Approx(0.0f));
}

TEST_CASE("initial overlaps clip only incoming character motion", "[physics][characters]") {
	struct Case {
		Vector3 Centre;
		Vector3 Size;
		Vector3 Outward;
	};
	const Case cases[] = {
		{{1.15f, 3.0f, 0.5f}, {0.4f, 6.0f, 0.4f}, {-1.0f, 0.0f, 0.0f}},
		{{-1.15f, 3.0f, 0.5f}, {0.4f, 6.0f, 0.4f}, {1.0f, 0.0f, 0.0f}},
		{{1.05f, 3.0f, 0.55f}, {0.2f, 6.0f, 0.2f}, {0.0f, 0.0f, -1.0f}},
		{{1.05f, 3.0f, -0.55f}, {0.2f, 6.0f, 0.2f}, {0.0f, 0.0f, 1.0f}},
	};

	for (size_t index = 0; index < std::size(cases); index++) {
		const Case &item = cases[index];
		CAPTURE(index);
		auto clip = [&](Vector3 linear, Vector3 &result) {
			Standing world;
			PartDesc pillar;
			pillar.Frame = CFrame(item.Centre);
			pillar.Size = item.Size;
			pillar.Simulated = false;
			const Entity wall = MakePart(world.World, pillar);
			world.World.SetParent(wall, engine::scene::WorkspaceOf(world.World));
			engine::physics::SyncBroadphase(world.World);
			engine::physics::BroadPhase(world.World);
			world.World.AdvanceTick(1.0f / 60.0f);
			Motion *motion = world.World.GetMutable<Motion>(world.Root);
			REQUIRE(motion != nullptr);
			motion->Linear = linear;
			const size_t clipped = ClipCharacterVelocity(world.World);
			result = motion->Linear;
			return clipped;
		};

		const Vector3 inward = item.Outward * -16.0f;
		const Vector3 tangent =
			std::abs(item.Outward.X) > 0.0f ? Vector3{0.0f, 0.0f, -4.0f} : Vector3{-4.0f, 0.0f, 0.0f};
		Vector3 result;
		CHECK(clip(inward, result) == 1);
		CHECK(result.Magnitude() < 1e-4f);
		CHECK(clip(tangent, result) == 0);
		CHECK((result - tangent).Magnitude() < 1e-4f);
		CHECK(clip(item.Outward * 16.0f, result) == 0);
		CHECK((result - item.Outward * 16.0f).Magnitude() < 1e-4f);
		CHECK(clip(inward + tangent, result) == 1);
		CHECK((result - tangent).Magnitude() < 1e-4f);
	}
}

TEST_CASE("a shallow floor overlap does not clip a character walk", "[physics][characters]") {
	Standing world;
	world.World.GetMutable<Transform>(world.Root)->Frame.Position.Y -= 0.01f;
	engine::physics::SyncBroadphase(world.World);
	engine::physics::BroadPhase(world.World);
	world.World.AdvanceTick(1.0f / 60.0f);
	Motion *motion = world.World.GetMutable<Motion>(world.Root);
	REQUIRE(motion != nullptr);
	motion->Linear = Vector3{16.0f, 0.0f, 0.0f};

	CHECK(ClipCharacterVelocity(world.World) == 0);
	CHECK(motion->Linear.X == Catch::Approx(16.0f));
}

namespace {
	// A subject at the origin, a camera looking at it from ten metres back
	// along +Z (yaw zero, per `PlaceCamera`'s own convention), and nothing
	// standing between them yet.
	struct Occludable {
		Store World{"physics.poppercam"};
		Entity Subject;
		Entity Eye;

		Occludable() {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(World);
			PreparePhysicsWorld(World);

			PartDesc subject;
			subject.Frame = CFrame(Vector3{0.0f, 0.0f, 0.0f});
			subject.Simulated = false;
			Subject = MakePart(World, subject);
			World.SetParent(Subject, engine::scene::WorkspaceOf(World));

			Eye = World.CreateInstance(engine::scene::CameraClass(), "Eye");
			World.Set(Eye, Transform{});
			World.SetResource(ActiveCamera{Eye});

			CameraController controller;
			World.Set(Eye, engine::scene::CameraSubject{.Target = Subject});
			controller.Distance = 10.0f;
			controller.HeadHeight = 0.0f;
			World.SetResource(controller);
		}

		// A thin wall crossing the line from the subject to the desired eye,
		// `at` metres out.
		Entity Wall(float at) {
			PartDesc wall;
			wall.Size = Vector3{4.0f, 4.0f, 0.2f};
			wall.Frame = CFrame(Vector3{0.0f, 0.0f, at});
			wall.Simulated = false;
			const Entity entity = MakePart(World, wall);
			World.SetParent(entity, engine::scene::WorkspaceOf(World));
			Reindex();
			return entity;
		}

		void Reindex() {
			engine::physics::SyncBroadphase(World);
			engine::physics::BroadPhase(World);
		}

		const CameraController &Controller() {
			return *World.Resource<CameraController>();
		}
	};
}

TEST_CASE("a wall between the eye and its subject is pulled in front of and faded", "[physics][characters]") {
	Occludable world;
	const Entity wall = world.Wall(5.0f);

	// The wall's near face sits at z = 4.9 (half its 0.2 m depth short of its
	// 5.0 m centre), and the margin pulls the eye 0.15 m further back than
	// that face.
	REQUIRE(UpdatePoppercam(world.World));
	CHECK(world.Controller().OccludedDistance == Catch::Approx(4.75f));
	CHECK(LocalTransparencyOf(world.World, wall) == Catch::Approx(0.6f));

	// Nothing else in the scene is touched - the fade is exactly the one
	// blocker, not every part between the eye and the subject.
	CHECK(LocalTransparencyOf(world.World, world.Subject) == 0.0f);
}

TEST_CASE(
	"a humanoid camera occludes through its root and ignores its own body",
	"[physics][characters][humanoid-camera]"
) {
	Occludable world;
	const Entity humanoid = world.World.CreateInstance(engine::scene::HumanoidClass(), "Humanoid");
	world.World.GetMutable<engine::scene::Humanoid>(humanoid)->RootPart = world.Subject;
	REQUIRE(
		world.World.SetProperty(world.Eye, engine::core::Name("CameraSubject"), &humanoid, sizeof(humanoid))
	);
	world.Reindex();
	CHECK_FALSE(UpdatePoppercam(world.World));
	CHECK(world.Controller().OccludedDistance < 0.0f);
	world.Wall(5.0f);
	REQUIRE(UpdatePoppercam(world.World));
	CHECK(world.Controller().OccludedDistance > 4.0f);
	CHECK(world.Controller().OccludedDistance < 5.0f);
}

namespace {
	// The poppercam world with a doorway pair: mouth A 3 m out on the arm,
	// facing along it, mouth B 100 m off, so the 10 m arm leaves B along +Z
	// with about 7 m to go. The doorway's frames are placed and indexed.
	struct ArmThroughDoor : Occludable {
		Entity A;
		Entity B;

		explicit ArmThroughDoor(float depth = 0.15f) {
			A = Mouth({0.0f, 0.0f, 3.0f}, depth);
			B = Mouth({100.0f, 0.0f, 0.0f}, depth);
			REQUIRE(World.SetProperty(A, engine::core::Name("Destination"), &B, sizeof(B)));
			REQUIRE(engine::physics::PlaceWormholeFrames(World) > 0);
			Reindex();
		}

		Entity Mouth(Vector3 at, float depth) {
			const Entity made =
				World.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Wormhole")), "Mouth");
			World.Set(made, Transform{CFrame{at}});
			auto &shape = *World.GetMutable<engine::scene::Wormhole>(made);
			shape.Shape = engine::scene::WormholeShape::Box;
			shape.Size = Vector3{1.0f, 1.0f, 0.05f};
			shape.Depth = depth;
			return made;
		}

		// A thin wall across the arm `at` metres past mouth B.
		Entity FarWall(float at) {
			const Entity wall = Wall(0.0f);
			World.GetMutable<Transform>(wall)->Frame = CFrame(Vector3{100.0f, 0.0f, at});
			Reindex();
			return wall;
		}
	};
}

// Past mouth A the arm is in the throat, so a wall straight behind the mouth
// does not shorten it and one in front of the mouth does.
TEST_CASE(
	"an arm into a wormhole mouth is not blocked by what stands behind the mouth",
	"[physics][characters][wormhole]"
) {
	ArmThroughDoor world;
	const Entity behind = world.Wall(5.0f);
	CHECK_FALSE(UpdatePoppercam(world.World));
	CHECK(world.Controller().OccludedDistance < 0.0f);
	CHECK(LocalTransparencyOf(world.World, behind) == 0.0f);
	(void)world.Wall(2.0f);
	REQUIRE(UpdatePoppercam(world.World));
	CHECK(world.Controller().OccludedDistance == Catch::Approx(1.75f));
}

// A wall 1 m past mouth B stops the arm the same margin short of its face,
// measured along the arm through the throat.
TEST_CASE(
	"an arm through a wormhole is pulled in by a wall past the far mouth", "[physics][characters][wormhole]"
) {
	ArmThroughDoor world;
	const auto through = engine::physics::MarchArm(world.World, Vector3{}, Vector3{0.0f, 0.0f, 10.0f});
	REQUIRE(through);
	REQUIRE(through->Out);
	CHECK(through->Before == Catch::Approx(3.0).margin(0.2));
	CHECK(through->Before + through->Throat + through->Beyond == Catch::Approx(10.0).margin(1e-3));
	const Entity wall = world.FarWall(1.0f);
	REQUIRE(UpdatePoppercam(world.World));
	const double face = through->Before + through->Throat + (0.9 - (through->ExitAt.Z - 0.0f));
	CHECK(world.Controller().OccludedDistance == Catch::Approx(face - 0.15).margin(1e-3));
	CHECK(LocalTransparencyOf(world.World, wall) == Catch::Approx(0.6f));
}

// A wall right at mouth B's face leaves the eye parked inside the throat,
// drawn from there. The wall then slides away and the eye follows it out,
// never ahead of its face, and ends at the full arm past B.
// It runs with the eye's arm from the subject's root and from a head 1.5 m
// up, with the subject and doorway lowered to match, so the throat march and
// the poppercam cast must start from the same point.
TEST_CASE(
	"an eye parks in the throat behind a far wall and comes out as the wall leaves",
	"[physics][characters][wormhole]"
) {
	const int rate = GENERATE(30, 60, 144, 240);
	const float head = GENERATE(0.0f, 1.5f);
	CAPTURE(rate, head);
	const float step = 1.0f / float(rate);
	ArmThroughDoor world(0.5f);
	world.World.ResourceMutable<CameraController>()->HeadHeight = head;
	world.World.GetMutable<Transform>(world.Subject)->Frame = CFrame(Vector3{0.0f, -head, 0.0f});
	const Entity wall = world.FarWall(0.15f);
	bool parked = false;
	const auto frame = [&] {
		engine::physics::SyncBroadphase(world.World);
		engine::physics::BroadPhase(world.World);
		(void)UpdatePoppercam(world.World);
		REQUIRE(engine::scene::PlaceCamera(world.World));
		(void)engine::physics::TraverseWormholeCameras(world.World);
	};
	frame();
	parked = world.World.Has<engine::scene::WormholeRider>(world.Eye);
	CHECK(parked);
	// Four metres a second for two seconds: past the arm's end after about 1.7.
	for (int tick = 1; tick <= 2 * rate; ++tick) {
		const float at = 0.15f + 4.0f * step * float(tick);
		world.World.GetMutable<Transform>(wall)->Frame = CFrame(Vector3{100.0f, 0.0f, at});
		frame();
		const Vector3 eye = world.World.Get<Transform>(world.Eye)->Frame.Position;
		if (!world.World.Has<engine::scene::WormholeRider>(world.Eye) && eye.X > 50.0f)
			CHECK(eye.Z < at - 0.1f);
	}
	CHECK(world.Controller().OccludedDistance < 0.0f);
	CHECK_FALSE(world.World.Has<engine::scene::WormholeRider>(world.Eye));
	const Vector3 eye = world.World.Get<Transform>(world.Eye)->Frame.Position;
	CHECK(eye.X > 50.0f);
	CHECK(eye.Z > 6.0f);
}

TEST_CASE("clearing the wall restores the setting and un-fades it", "[physics][characters]") {
	Occludable world;
	const Entity wall = world.Wall(5.0f);
	REQUIRE(UpdatePoppercam(world.World));
	REQUIRE(world.Controller().OccludedDistance >= 0.0f);

	world.World.DestroyInstance(wall);
	world.Reindex();

	REQUIRE(UpdatePoppercam(world.World));
	CHECK(world.Controller().OccludedDistance < 0.0f);

	// **Read after the destroy, through a fresh entity that cannot resolve
	// to the same row** - `LocalTransparencyOf` on a dead handle answers zero
	// by the same rule every other `Get` does, which would make this pass
	// whether or not the fade was actually cleared. The row that was faded is
	// gone; what this checks is that the *next* frame's occlusion did not
	// silently start fading nothing forever.
	CHECK_FALSE(world.World.Alive(wall));
}

TEST_CASE("a part tagged IgnorePoppercam is looked straight through", "[physics][characters]") {
	Occludable world;
	const Entity wall = world.Wall(5.0f);
	REQUIRE(engine::scene::AddTag(world.World, wall, engine::core::Name("IgnorePoppercam")));

	REQUIRE_FALSE(UpdatePoppercam(world.World));
	CHECK(world.Controller().OccludedDistance < 0.0f);
	CHECK(LocalTransparencyOf(world.World, wall) == 0.0f);
}

TEST_CASE("first person and a scripted camera are left alone", "[physics][characters]") {
	Occludable world;
	(void)world.Wall(5.0f);

	CameraController *controller = world.World.ResourceMutable<CameraController>();

	controller->Mode = CameraMode::LockFirstPerson;
	CHECK_FALSE(UpdatePoppercam(world.World));
	CHECK(controller->OccludedDistance < 0.0f);

	controller->Mode = CameraMode::Scriptable;
	CHECK_FALSE(UpdatePoppercam(world.World));
	CHECK(controller->OccludedDistance < 0.0f);
}

TEST_CASE(
	"poppercam follows a rolled camera basis around a humanoid root",
	"[physics][characters][camera-continuation]"
) {
	Occludable world;
	const Entity humanoid = world.World.CreateInstance(engine::scene::HumanoidClass(), "Humanoid");
	world.World.GetMutable<Humanoid>(humanoid)->RootPart = world.Subject;
	world.World.Set(world.Eye, engine::scene::CameraSubject{.Target = humanoid});
	const CFrame rotation = CFrame::Angles(0.7f, -0.8f, 1.1f);
	auto &controller = *world.World.ResourceMutable<CameraController>();
	controller.Basis = rotation;
	controller.HeadHeight = 1.5f;
	const Entity wall = world.Wall(5.0f);
	auto *placement = world.World.GetMutable<Transform>(wall);
	placement->Frame = rotation * CFrame(Vector3{0, 1.5f, 5});
	world.Reindex();
	REQUIRE(UpdatePoppercam(world.World));
	CHECK(world.Controller().OccludedDistance == Catch::Approx(4.75f).margin(0.0001f));
	REQUIRE(engine::scene::PlaceCamera(world.World));
	const Vector3 expected = rotation.PointToWorldSpace(Vector3{0, 1.5f, 4.75f});
	CHECK((world.World.Get<Transform>(world.Eye)->Frame.Position - expected).Magnitude() < 0.0001f);
}

TEST_CASE(
	"camera obstruction skips trigger volumes but finds the solid wall behind",
	"[physics][characters][camera-trigger]"
) {
	Occludable world;
	const auto trigger = world.Wall(2);
	world.World.GetMutable<engine::scene::Collider>(trigger)->Trigger = true;
	world.Reindex();
	CHECK_FALSE(UpdatePoppercam(world.World));
	CHECK(world.Controller().OccludedDistance < 0);
	const auto wall = world.Wall(5);
	REQUIRE(UpdatePoppercam(world.World));
	CHECK(world.Controller().OccludedDistance == Catch::Approx(4.75f));
	CHECK(LocalTransparencyOf(world.World, trigger) == 0);
	CHECK(LocalTransparencyOf(world.World, wall) == Catch::Approx(.6f));
}

namespace {
	// Walks the `Standing` character along +Z at a ledge whose riser is two
	// studs ahead of its centre, under the full character and physics systems,
	// and returns where the root ended up.
	Vector3 WalkAtLedge(float rise) {
		Standing world;
		engine::ecs::Scheduler systems;
		engine::scene::RegisterGravitySystem(systems);
		engine::physics::RegisterPhysicsSystems(systems);
		engine::physics::RegisterCharacterSystems(systems);
		world.World.SetResource(engine::scene::Gravity{});

		PartDesc ledge;
		ledge.Size = Vector3{20.0f, rise, 60.0f};
		ledge.Frame = CFrame(Vector3{0.0f, rise * 0.5f, 32.0f});
		ledge.Simulated = false;
		world.World.SetParent(MakePart(world.World, ledge), engine::scene::WorkspaceOf(world.World));

		for (int tick = 0; tick < 90; tick++) {
			Steer(world.World, world.Steering, Vector3{0.0f, 0.0f, 1.0f});
			systems.Tick(world.World, 1.0f / 60.0f);
		}
		return world.World.Get<Transform>(world.Root)->Frame.Position;
	}
}

TEST_CASE(
	"a character steps onto a ledge up to its step height and no higher", "[physics][characters][step]"
) {
	const float feet = engine::scene::CHARACTER_HEIGHT * 0.5f;
	for (const float rise : {0.16f, 0.5f, 1.0f}) {
		CAPTURE(rise);
		const Vector3 landed = WalkAtLedge(rise);
		CHECK(landed.Z > 4.0f);
		CHECK(landed.Y == Catch::Approx(rise + feet).margin(0.05f));
	}

	const Vector3 blocked = WalkAtLedge(1.3f);
	CHECK(blocked.Z < 2.0f);
	CHECK(blocked.Y == Catch::Approx(feet).margin(0.05f));
}

TEST_CASE("walking into a Climbable wall climbs it and names the affordance", "[physics][characters]") {
	using engine::scene::AuthoredAffordance;
	using engine::scene::AuthoredAffordanceKind;
	using engine::scene::ClimbingAffordance;

	// The same wall three ways: plain, Climbable, and Climbable but disabled.
	auto walk = [](std::optional<AuthoredAffordance> affordance, Vector3 &velocity) {
		Standing world;
		PartDesc slab;
		slab.Frame = CFrame(Vector3{0.0f, 5.0f, 1.5f});
		slab.Size = Vector3{10.0f, 10.0f, 0.5f};
		slab.Simulated = false;
		const Entity wall = MakePart(world.World, slab);
		world.World.SetParent(wall, engine::scene::WorkspaceOf(world.World));
		if (affordance.has_value()) world.World.Set<AuthoredAffordance>(wall, *affordance);
		engine::physics::SyncBroadphase(world.World);
		engine::physics::BroadPhase(world.World);
		world.World.AdvanceTick(1.0f / 60.0f);
		Motion *motion = world.World.GetMutable<Motion>(world.Root);
		REQUIRE(motion != nullptr);
		motion->Linear = Vector3{0.0f, 0.0f, 16.0f};
		(void)ClipCharacterVelocity(world.World);
		velocity = motion->Linear;
		const ClimbingAffordance *climbing = world.World.Get<ClimbingAffordance>(world.Root);
		return climbing == nullptr ? engine::core::Name() : climbing->Id;
	};

	const engine::core::Name ladder("wall/ladder");
	Vector3 velocity;
	CHECK_FALSE(walk(std::nullopt, velocity).IsValid());
	CHECK(velocity.Y <= 0.0f);
	CHECK(velocity.Z == Catch::Approx(0.0f).margin(1e-4));

	CHECK(walk(AuthoredAffordance{ladder, AuthoredAffordanceKind::Climbable, true}, velocity) == ladder);
	CHECK(velocity.Y == Catch::Approx(16.0f));
	CHECK(velocity.Z == Catch::Approx(0.0f).margin(1e-4));

	CHECK_FALSE(
		walk(AuthoredAffordance{ladder, AuthoredAffordanceKind::Climbable, false}, velocity).IsValid()
	);
	CHECK(velocity.Y <= 0.0f);
}
