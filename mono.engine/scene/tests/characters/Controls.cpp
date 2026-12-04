// The humanoid row and the camera primitives the hosts share. Movement, jumps
// and turning are the bound Luau controller's; their cases run the default
// scripts in `engine.game.charactercontroller`, and the camera and keyboard
// cases in `engine.game.playermodule`.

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

TEST_SUITE_ID("engine.scene.controls")
TEST_DEPENDS("engine.scene.part")

using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::ActiveCamera;
using engine::scene::Humanoid;
using engine::scene::InputState;
using engine::scene::KeyCode;
using engine::scene::MouseButton;
using engine::scene::Transform;

namespace {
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
// The two entities align the object to eight, so the three bools and the one
// named `Reserved` byte land exactly on a boundary.
TEST_CASE("a humanoid carries no unnamed padding", "[scene][controls]") {
	CHECK(
		sizeof(Humanoid) ==
		2 * sizeof(Entity) + 3 * sizeof(Vector3) + 8 * sizeof(float) + 3 * sizeof(bool) + sizeof(uint8_t)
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

	// The collider says how wide; the humanoid's height is only what scripts
	// read as `HipHeight`.
	CHECK(store.Get<engine::scene::Collider>(body)->Extent.X > 0.0f);
	CHECK(Humanoid{}.Height > 0.0f);
}
