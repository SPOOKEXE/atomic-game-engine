// The humanoid row and the step that drives a body from its intent, and the
// camera primitives the hosts share.
//
// The cases a player would find first: the jump that must not fire twice, the
// turn that settles rather than jitters, a dead or disabled body left alone, and
// a facing request that turns the body instead of its stride. The camera and the
// keyboard are Luau policy now; their cases run the default scripts in
// `engine.game.playermodule`.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <numbers>

TEST_SUITE_ID("engine.scene.controls")
TEST_DEPENDS("engine.scene.part")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::ActiveCamera;
using engine::scene::Humanoid;
using engine::scene::InputState;
using engine::scene::KeyCode;
using engine::scene::Motion;
using engine::scene::MouseButton;
using engine::scene::StepCharacters;
using engine::scene::Transform;

namespace {
	// Writes intent the way a script does: through a `Script` lease.
	void Steer(Store &store, Entity humanoid, const Vector3 &move, bool jump = false) {
		const uint32_t lease = engine::scene::ImplicitScriptDriver(store, humanoid);
		REQUIRE(lease != 0);
		REQUIRE(engine::scene::WriteIntent(store, humanoid, lease, move, jump));
	}

	// A world with the scene classes registered.
	struct World {
		Store Store_{"controls-test"};

		World() {
			engine::scene::RegisterSceneClasses();
		}
	};
}

TEST_CASE(
	"an inactive camera can select a humanoid before becoming current", "[scene][controls][humanoid-camera]"
) {
	World world;
	const Entity root = world.Store_.CreateInstance(engine::scene::PartClass(), "Root");
	world.Store_.Set(root, Transform{CFrame(Vector3{3.0f, 2.0f, 1.0f})});
	const Entity humanoid = world.Store_.CreateInstance(engine::scene::HumanoidClass(), "Humanoid");
	REQUIRE(world.Store_.SetProperty(humanoid, engine::core::Name("RootPart"), &root, sizeof(root)));
	REQUIRE_FALSE(world.Store_.Has<Transform>(humanoid));
	const Entity eye = world.Store_.CreateInstance(engine::scene::CameraClass(), "Eye");
	REQUIRE(world.Store_.SetProperty(eye, engine::core::Name("CameraSubject"), &humanoid, sizeof(humanoid)));
	Entity selected;
	REQUIRE(world.Store_.GetProperty(eye, engine::core::Name("CameraSubject"), &selected, sizeof(selected)));
	CHECK(selected == humanoid);
	world.Store_.SetResource(ActiveCamera{eye});
	CHECK(engine::scene::CameraSubjectRoot(world.Store_, eye) == root);

	// Selecting another camera keeps both authored targets intact.
	const Entity alternate = world.Store_.CreateInstance(engine::scene::CameraClass(), "Alternate");
	REQUIRE(world.Store_.SetProperty(alternate, engine::core::Name("CameraSubject"), &root, sizeof(root)));
	world.Store_.SetResource(ActiveCamera{alternate});
	CHECK(engine::scene::CameraSubjectRoot(world.Store_, alternate) == root);
	REQUIRE(world.Store_.GetProperty(eye, engine::core::Name("CameraSubject"), &selected, sizeof(selected)));
	CHECK(selected == humanoid);
	engine::core::ByteWriter snapshot;
	REQUIRE(world.Store_.Save(snapshot));
	Store restored("restored-camera");
	engine::core::ByteReader reader(snapshot.Bytes());
	REQUIRE(restored.Load(reader));
	CHECK(engine::scene::CameraSubjectRoot(restored, eye) == root);
	CHECK_FALSE(restored.Get<engine::scene::CameraSubject>(eye)->Automatic);

	const Entity invalidTarget = world.Store_.CreateInstance(
		engine::ecs::Classes::Find(engine::core::Name("Instance")), "InvalidTarget"
	);
	CHECK_FALSE(world.Store_.SetProperty(
		eye, engine::core::Name("CameraSubject"), &invalidTarget, sizeof(invalidTarget)
	));
	CHECK_FALSE(world.Store_.RestoreReference(eye, engine::core::Name("CameraSubject"), invalidTarget));
	CHECK_FALSE(world.Store_.RestoreReference(humanoid, engine::core::Name("RootPart"), invalidTarget));
	CHECK(engine::scene::CameraSubjectRoot(world.Store_, eye) == root);
	CHECK_FALSE(world.Store_.Get<engine::scene::CameraSubject>(eye)->Automatic);

	// A Humanoid's own transform never substitutes for its explicit root.
	world.Store_.Set(humanoid, Transform{});
	const Entity noRoot;
	REQUIRE(world.Store_.SetProperty(humanoid, engine::core::Name("RootPart"), &noRoot, sizeof(noRoot)));
	CHECK(engine::scene::CameraSubjectRoot(world.Store_, eye) == engine::ecs::NULL_ENTITY);
	REQUIRE(world.Store_.SetProperty(humanoid, engine::core::Name("RootPart"), &root, sizeof(root)));

	world.Store_.Destroy(root);
	CHECK_FALSE(world.Store_.SetProperty(humanoid, engine::core::Name("RootPart"), &root, sizeof(root)));
	Entity missingRoot;
	REQUIRE(
		world.Store_.GetProperty(humanoid, engine::core::Name("RootPart"), &missingRoot, sizeof(missingRoot))
	);
	CHECK(missingRoot == engine::ecs::NULL_ENTITY);

	CHECK(engine::scene::CameraSubjectRoot(world.Store_, eye) == engine::ecs::NULL_ENTITY);
	const Entity cleared;
	REQUIRE(world.Store_.SetProperty(eye, engine::core::Name("CameraSubject"), &cleared, sizeof(cleared)));
	REQUIRE(world.Store_.GetProperty(eye, engine::core::Name("CameraSubject"), &selected, sizeof(selected)));
	CHECK(selected == engine::ecs::NULL_ENTITY);
}

TEST_CASE(
	"stored camera and humanoid references retain dead handles", "[scene][controls][stored-reference]"
) {
	World world;
	const Entity root = world.Store_.CreateInstance(engine::scene::PartClass(), "Root");
	const Entity humanoid = world.Store_.CreateInstance(engine::scene::HumanoidClass(), "Humanoid");
	const Entity camera = world.Store_.CreateInstance(engine::scene::CameraClass(), "Camera");
	REQUIRE(world.Store_.SetProperty(humanoid, engine::core::Name("RootPart"), &root, sizeof(root)));
	REQUIRE(world.Store_.SetProperty(camera, engine::core::Name("CameraSubject"), &root, sizeof(root)));
	world.Store_.Destroy(root);
	Entity value;
	REQUIRE(world.Store_.GetProperty(camera, engine::core::Name("CameraSubject"), &value, sizeof(value)));
	CHECK(value == engine::ecs::NULL_ENTITY);
	REQUIRE(world.Store_.GetStoredReference(camera, engine::core::Name("CameraSubject"), value));
	CHECK(value == root);
	REQUIRE(world.Store_.GetProperty(humanoid, engine::core::Name("RootPart"), &value, sizeof(value)));
	CHECK(value == engine::ecs::NULL_ENTITY);
	REQUIRE(world.Store_.GetStoredReference(humanoid, engine::core::Name("RootPart"), value));
	CHECK(value == root);
	CHECK_FALSE(world.Store_.GetStoredReference(camera, engine::core::Name("CameraType"), value));
	CHECK_FALSE(world.Store_.GetStoredReference(camera, engine::core::Name("missing"), value));
	const auto maskedClass =
		engine::ecs::Classes::Register("StoredReferenceMaskedFieldTest", engine::scene::CameraClass(), {});
	engine::ecs::PropertyDescriptor masked;
	masked.Name = engine::core::Name("MaskedTarget");
	masked.Type = engine::ecs::PropertyType::Reference;
	masked.Size = sizeof(Entity);
	masked.Kind = engine::ecs::PropertyKind::Field;
	masked.Get = [](const Store &store, Entity instance, void *out) {
		const auto *subject = store.Get<engine::scene::CameraSubject>(instance);
		if (subject == nullptr) return false;
		*static_cast<Entity *>(out) =
			store.Alive(subject->Target) ? subject->Target : engine::ecs::NULL_ENTITY;
		return true;
	};
	engine::ecs::Classes::Computed(maskedClass, masked);
	const Entity maskedCamera = world.Store_.CreateInstance(maskedClass, "Masked");
	world.Store_.GetMutable<engine::scene::CameraSubject>(maskedCamera)->Target = root;
	REQUIRE(world.Store_.GetProperty(maskedCamera, masked.Name, &value, sizeof(value)));
	CHECK(value == engine::ecs::NULL_ENTITY);
	CHECK_FALSE(world.Store_.GetStoredReference(maskedCamera, masked.Name, value));
	const Entity replacement = world.Store_.CreateInstance(engine::scene::PartClass(), "Replacement");
	std::array<engine::ecs::StoredReferenceUpdate, 2> updates{{
		{camera, engine::core::Name("CameraSubject"), root, replacement},
		{humanoid, engine::core::Name("RootPart"), root, root},
	}};
	CHECK_FALSE(world.Store_.RestoreStoredReferences(updates));
	REQUIRE(world.Store_.GetStoredReference(camera, engine::core::Name("CameraSubject"), value));
	CHECK(value == root);
	REQUIRE(world.Store_.GetStoredReference(humanoid, engine::core::Name("RootPart"), value));
	CHECK(value == root);
	updates[1].Replacement = replacement;
	REQUIRE(world.Store_.RestoreStoredReferences(updates));
	REQUIRE(world.Store_.GetStoredReference(camera, engine::core::Name("CameraSubject"), value));
	CHECK(value == replacement);
	REQUIRE(world.Store_.GetStoredReference(humanoid, engine::core::Name("RootPart"), value));
	CHECK(value == replacement);
}

TEST_CASE("a disabled humanoid is not driven", "[scene][controls]") {
	World world;
	const Entity character = world.Store_.CreateInstance(engine::scene::PartClass(), "Character");
	Humanoid off;
	off.Enabled = false;
	world.Store_.Set(character, off);

	world.Store_.Set(character, Motion{});
	Steer(world.Store_, character, Vector3{0.0f, 0.0f, -1.0f});
	CHECK(StepCharacters(world.Store_, 1.0f / 60.0f) == 0);
	CHECK(world.Store_.Get<Motion>(character)->Linear.Magnitude() == Approx(0.0f));
}

TEST_CASE("a dead humanoid keeps its momentum and is driven no further", "[scene][controls]") {
	// **What "the body stays where it fell" has to mean when nothing ragdolls.**
	// `StepCharacters` *replaces* horizontal velocity every tick, so a corpse it
	// still visited would walk on at `WalkSpeed` in whatever direction its owner
	// was last holding - for the whole of `Player.RespawnTime`, in front of
	// everybody. The gate is on this pass rather than on the intent because this
	// is the half that reaches a `Motion`.
	World world;
	const Entity character = world.Store_.CreateInstance(engine::scene::PartClass(), "Character");

	Humanoid humanoid;
	humanoid.WalkSpeed = 16.0f;
	world.Store_.Set(character, humanoid);
	Steer(world.Store_, character, Vector3{1.0f, 0.0f, 0.0f});
	world.Store_.Set(character, Motion{Vector3{3.0f, -25.0f, 0.0f}, Vector3{}});

	// Alive, so the step drives it - the control against which the next half
	// means something.
	REQUIRE(StepCharacters(world.Store_, 1.0f / 60.0f) == 1);
	CHECK(world.Store_.Get<Motion>(character)->Linear.X == Approx(16.0f));

	world.Store_.GetMutable<Humanoid>(character)->Health = 0.0f;
	REQUIRE(engine::scene::IsDead(*world.Store_.Get<Humanoid>(character)));

	world.Store_.Set(character, Motion{Vector3{3.0f, -25.0f, 0.0f}, Vector3{}});
	CHECK(StepCharacters(world.Store_, 1.0f / 60.0f) == 0);

	// Untouched in both axes: the momentum that killed it is kept and gravity
	// is left to do the rest.
	CHECK(world.Store_.Get<Motion>(character)->Linear.X == Approx(3.0f));
	CHECK(world.Store_.Get<Motion>(character)->Linear.Y == Approx(-25.0f));

	// **A negative and a NaN are dead too**, which is the reason `IsDead` is a
	// function rather than `Health <= 0` written out three times: a component
	// written straight through `Store::Set` has been through neither clamp, and
	// written the other way round a NaN compares false against everything and
	// the character is immortal.
	world.Store_.GetMutable<Humanoid>(character)->Health = -1.0f;
	CHECK(engine::scene::IsDead(*world.Store_.Get<Humanoid>(character)));
	world.Store_.GetMutable<Humanoid>(character)->Health = std::nanf("");
	CHECK(engine::scene::IsDead(*world.Store_.Get<Humanoid>(character)));
	CHECK(StepCharacters(world.Store_, 1.0f / 60.0f) == 0);
}

TEST_CASE("the step replaces horizontal velocity and keeps vertical", "[scene][controls]") {
	// What makes a character controller a controller rather than a body: adding
	// a force leaves momentum from the last frame and makes stopping take a
	// second, and replacing Y as well cancels gravity and the fall.
	World world;
	const Entity character = world.Store_.CreateInstance(engine::scene::PartClass(), "Character");
	Humanoid humanoid;
	humanoid.WalkSpeed = 16.0f;
	world.Store_.Set(character, humanoid);
	Steer(world.Store_, character, Vector3{1.0f, 0.0f, 0.0f});
	world.Store_.Set(character, Motion{Vector3{-99.0f, -25.0f, -99.0f}, Vector3{}});

	REQUIRE(StepCharacters(world.Store_, 1.0f / 60.0f) == 1);
	const Motion *motion = world.Store_.Get<Motion>(character);
	CHECK(motion->Linear.X == Approx(16.0f));
	CHECK(motion->Linear.Z == Approx(0.0f));
	CHECK(motion->Linear.Y == Approx(-25.0f));
}

TEST_CASE("auto-rotate turns a character to face its own movement", "[scene][controls]") {
	World world;
	const Entity character = world.Store_.CreateInstance(engine::scene::PartClass(), "Character");
	Humanoid humanoid;
	world.Store_.Set(character, humanoid);
	Steer(world.Store_, character, Vector3{1.0f, 0.0f, 0.0f});
	world.Store_.Set(character, Motion{});

	// Starts facing -Z, the identity `CFrame`'s own facing, and is asked to
	// walk east - a quarter turn away.
	constexpr float delta = 1.0f / 60.0f;
	float yaw = 0.0f;

	// **Integrated by hand rather than through `physics::Integrate`**, which
	// this module may not link. Enough ticks at the module's own turn speed
	// to resolve a quarter turn several times over, so the case is robust to
	// the exact constant rather than pinned to it.
	for (int tick = 0; tick < 30; tick++) {
		REQUIRE(StepCharacters(world.Store_, delta) == 1);
		const float rate = world.Store_.Get<Motion>(character)->Angular.Y;
		yaw += rate * delta;
		world.Store_.Set(character, Transform{CFrame::Angles(0.0f, yaw, 0.0f)});
	}

	const Vector3 facing = world.Store_.Get<Transform>(character)->Frame.LookVector();
	CHECK(facing.X == Approx(1.0f).margin(0.01f));
	CHECK(facing.Z == Approx(0.0f).margin(0.01f));
}

TEST_CASE("a character with AutoRotate off never turns", "[scene][controls]") {
	World world;
	const Entity character = world.Store_.CreateInstance(engine::scene::PartClass(), "Character");
	Humanoid humanoid;
	humanoid.AutoRotate = false;
	world.Store_.Set(character, humanoid);
	Steer(world.Store_, character, Vector3{1.0f, 0.0f, 0.0f});
	world.Store_.Set(character, Motion{});

	REQUIRE(StepCharacters(world.Store_, 1.0f / 60.0f) == 1);
	CHECK(world.Store_.Get<Motion>(character)->Angular.Y == Approx(0.0f));
}

TEST_CASE("an intent's facing turns the body, not its stride", "[scene][controls]") {
	World world;
	const Entity character = world.Store_.CreateInstance(engine::scene::PartClass(), "Character");

	// Strafing along +X while asked to face +Z, which is what shift lock and
	// first person send: turning to the velocity instead would spin the body to
	// face the direction it is sliding rather than where the player looks.
	world.Store_.Set(character, Humanoid{});
	world.Store_.Set(character, Motion{});
	const uint32_t lease = engine::scene::ImplicitScriptDriver(world.Store_, character);
	REQUIRE(
		engine::scene::WriteIntent(
			world.Store_, character, lease, Vector3{1.0f, 0.0f, 0.0f}, false, Vector3{0.0f, 0.0f, 1.0f}
		)
	);

	constexpr float delta = 1.0f / 60.0f;
	float yaw = 0.0f;
	for (int tick = 0; tick < 30; tick++) {
		REQUIRE(StepCharacters(world.Store_, delta) == 1);
		const float rate = world.Store_.Get<Motion>(character)->Angular.Y;
		yaw += rate * delta;
		world.Store_.Set(character, Transform{CFrame::Angles(0.0f, yaw, 0.0f)});
	}

	const Vector3 facing = world.Store_.Get<Transform>(character)->Frame.LookVector();
	CHECK(facing.Z == Approx(1.0f).margin(0.01f));
	CHECK(facing.X == Approx(0.0f).margin(0.01f));
}

TEST_CASE("a jump needs the ground and is spent once", "[scene][controls]") {
	World world;
	const Entity character = world.Store_.CreateInstance(engine::scene::PartClass(), "Character");
	Humanoid humanoid;
	humanoid.JumpSpeed = 50.0f;
	humanoid.Grounded = false;
	world.Store_.Set(character, humanoid);
	world.Store_.Set(character, Motion{});
	Steer(world.Store_, character, Vector3{}, true);

	// Airborne: the request is cleared rather than held, so it does not fire
	// the moment the character lands - which reads as input arriving late.
	REQUIRE(StepCharacters(world.Store_, 1.0f / 60.0f) == 1);
	CHECK(world.Store_.Get<Motion>(character)->Linear.Y == Approx(0.0f));
	CHECK_FALSE(engine::scene::CommandOf(world.Store_, character).Jump);

	// Grounded: it launches, and leaving the ground is part of the same step so
	// a second tick cannot jump again from the same contact.
	Humanoid *live = world.Store_.GetMutable<Humanoid>(character);
	live->Grounded = true;
	Steer(world.Store_, character, Vector3{}, true);
	REQUIRE(StepCharacters(world.Store_, 1.0f / 60.0f) == 1);
	CHECK(world.Store_.Get<Motion>(character)->Linear.Y == Approx(50.0f));
	CHECK_FALSE(world.Store_.Get<Humanoid>(character)->Grounded);
	CHECK_FALSE(engine::scene::CommandOf(world.Store_, character).Jump);
}

TEST_CASE("the button latch keeps InputState the size a save file expects", "[scene][controls][aim]") {
	// **The layout is pinned.** A field appended grows the object and rewrites
	// the layout `Column::Write` sends - `SIZE_IS_PINNED` in `Input.cpp` is the
	// check, and this is the statement of why it matters that a *reader* can
	// find. 96 since `MouseDeltaSensitivity` and `FrameMouseDelta`.
	CHECK(sizeof(InputState) == 96);

	// And `ConsumeTaps` is still the whole question, so the one caller that
	// asks it whole is not a caller that clears half.
	InputState input;
	input.Focused = true;
	input.Down.Set(KeyCode::Space, true);
	input.Buttons = static_cast<uint8_t>(1u << static_cast<uint8_t>(MouseButton::Left));
	input.LatchPresses();

	REQUIRE(input.WasKeyTapped(KeyCode::Space));
	REQUIRE(input.WasButtonTapped(MouseButton::Left));

	input.ConsumeTaps();
	CHECK_FALSE(input.WasKeyTapped(KeyCode::Space));
	CHECK_FALSE(input.WasButtonTapped(MouseButton::Left));
}

// **A humanoid's size against the sum of its members, so a hole shows here.**
//
// `scene.Humanoid` is registered in the generated form, which writes the object
// representation - so a byte no member occupies is a byte nobody initialises and
// two runs of one scene write different snapshots. `just determinism` reports
// that from `mono.server` with no clue which type is at fault; this reports it
// by name.
//
// `RootPart` aligns the object to eight, so the three bools and the one named
// `Reserved` byte land exactly on a boundary.
TEST_CASE("a humanoid carries no unnamed padding", "[scene][controls]") {
	CHECK(
		sizeof(Humanoid) ==
		sizeof(Entity) + sizeof(Vector3) + 6 * sizeof(float) + 3 * sizeof(bool) + sizeof(uint8_t)
	);
	CHECK(sizeof(Humanoid) % alignof(Humanoid) == 0);
}

// **The field that was written twice and read nowhere, and the row that
// answers instead.**
//
// `Humanoid::Radius` existed from v0.10 to v0.19. `LoadCharacter` set it to one
// and the portal-scaling pass multiplied it, and no pass in `physics`, `scene`,
// `client` or `studio` ever loaded it - the character sweep takes its width from
// `scene::Collider::Extent`, which the broad phase and the narrow phase already
// read. It was not exposed as a property either, in Luau or in TypeScript, so
// nothing outside the engine could see it.
//
// This case is what stops it coming back: a humanoid's width is a collider's
// business, and a second copy of it here would be root `AGENTS.md` rule 2.
TEST_CASE("a character's width is the collider's and not the humanoid's", "[scene][controls]") {
	engine::scene::RegisterSceneComponents();

	Store store("controls.width");
	const Entity body = store.Create();
	store.Set(body, engine::scene::Collider{});

	// The collider says how wide. The humanoid says how tall, because the
	// ground ray's origin is measured from the feet and no collider field says
	// where those are.
	CHECK(store.Get<engine::scene::Collider>(body)->Extent.X > 0.0f);
	CHECK(Humanoid{}.Height > 0.0f);
}
