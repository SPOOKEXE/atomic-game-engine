// What a ragdoll's limbs are, and how a rig is drawn from them. Falling, coming
// to rest and getting up is `physics`'s suite.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>

TEST_SUITE_ID("engine.scene.ragdoll")
TEST_DEPENDS("engine.scene.seats")

using namespace engine;
using namespace engine::scene;
using Catch::Approx;
using core::CFrame;
using core::Name;
using core::Vector3;
using ecs::Entity;
using ecs::NULL_ENTITY;

namespace {
	struct Person {
		ecs::Store Store{"ragdoll"};
		Entity Model;
		Entity Humanoid;
		Entity Root;
		Entity Controller;

		Person() {
			RegisterSceneClasses();
			InstallServices(Store);
			CharacterDesc person;
			person.Frame = CFrame(Vector3{4, 0, 0});
			Model = MakeCharacter(Store, person);
			Humanoid = Store.Get<Character>(Model)->Humanoid;
			Root = RootOfHumanoid(Store, Humanoid);
			Controller = Make("RagdollController", Model);
		}

		Entity Make(const char *className, Entity parent) {
			const Entity made = Store.CreateInstance(ecs::Classes::Find(Name(className)), className);
			Store.SetParent(made, parent);
			return made;
		}

		Entity Limb(const char *bone, const char *parent) {
			const Entity made = Make("RagdollLimb", Controller);
			const Name named(bone);
			REQUIRE(Store.SetProperty(made, Name("Bone"), &named, sizeof(named)));
			if (*parent != 0) Store.GetMutable<RagdollLimb>(made)->ParentBone = Name(parent);
			return made;
		}

		Entity BoneNamed(const std::string &name) {
			Entity found;
			Store.EachDescendant(Root, [&](Entity entity) {
				if (Store.Has<Bone>(entity) && Store.InstanceNameOf(entity).Text() == name) found = entity;
			});
			return found;
		}

		std::vector<RagdollLimbUse> Limbs() {
			return RagdollLimbs(Store, Controller);
		}
	};
}

TEST_CASE("a ragdoll has the limbs it is given, or the rig's own", "[scene][ragdoll]") {
	Person person;
	REQUIRE(RagdollHumanoid(person.Store, person.Controller) == person.Humanoid);
	std::vector<RagdollLimbUse> limbs = person.Limbs();
	REQUIRE(limbs.size() == 6);
	CHECK(limbs[0].Limb.Bone == Name("Torso"));
	float share = 0.0f;
	for (const RagdollLimbUse &limb : limbs) {
		CHECK(limb.Parent == 0);
		CHECK(limb.Bone == person.BoneNamed(std::string(limb.Limb.Bone.Text())));
		share += limb.Limb.MassShare;
	}
	CHECK(share == Approx(1.0f));
	// A character scaled after it was made has scaled limbs.
	Skeleton skeleton = *person.Store.Get<Skeleton>(person.Root);
	skeleton.PoseScale = 2.0f;
	person.Store.Set(person.Root, skeleton);
	CHECK(person.Limbs()[0].Limb.Size == Vector3{4, 4, 2});
	skeleton.PoseScale = 1.0f;
	person.Store.Set(person.Root, skeleton);

	// Authored ones replace them. Order does not matter, nonsense is brought in
	// range, and what hangs from nothing is left out.
	const Entity head = person.Limb("Head", "Torso");
	const Entity torso = person.Limb("Torso", "");
	(void)person.Limb("Tail", "Torso");
	(void)person.Limb("LeftHip", "Tail");
	(void)person.Limb("Head", "Torso");
	(void)person.Limb("RightHip", "LeftShoulder");
	(void)person.Limb("LeftShoulder", "RightHip");
	const float nan = std::numeric_limits<float>::quiet_NaN();
	RagdollLimb *row = person.Store.GetMutable<RagdollLimb>(head);
	row->Size = {nan, 1e9f, -3.0f};
	row->LowerAngles = {50, nan, -1000};
	row->UpperAngles = {-50, 20, 1000};
	row->Offset.Position.X = nan;
	row->MassShare = -1.0f;
	limbs = person.Limbs();
	REQUIRE(limbs.size() == 2);
	CHECK(limbs[0].Limb.Bone == Name("Torso"));
	CHECK(limbs[1].Limb.Bone == Name("Head"));
	const RagdollLimb &checked = limbs[1].Limb;
	CHECK(checked.Size == Vector3{1.0f, 100.0f, 0.01f});
	CHECK(checked.LowerAngles == Vector3{-50, 0, -180});
	CHECK(checked.UpperAngles == Vector3{50, 20, 180});
	CHECK(checked.Offset.Position == Vector3{});
	CHECK(checked.MassShare > 0.0f);

	for (size_t extra = 0; extra < 2 * MAXIMUM_RAGDOLL_LIMBS; extra++)
		(void)person.Limb("LeftHip", "Torso");
	CHECK(person.Limbs().size() <= MAXIMUM_RAGDOLL_LIMBS);

	// No body for the root to go with is no ragdoll, and neither is one with no
	// character over it.
	person.Store.GetMutable<RagdollLimb>(torso)->ParentBone = Name("Head");
	CHECK(person.Limbs().empty());
	person.Store.SetParent(person.Controller, WorkspaceOf(person.Store));
	CHECK(RagdollHumanoid(person.Store, person.Controller) == NULL_ENTITY);
	CHECK(person.Limbs().empty());

	// Names cross a file as text.
	const auto &type = ecs::Components::Describe(ecs::Components::Of<RagdollLimb>());
	RagdollLimb written = *person.Store.Get<RagdollLimb>(head), read;
	written.Group = Name("ragdoll-test-group");
	written.Shape = ShapeKind::Capsule;
	core::ByteWriter writer;
	type.Write(writer, &written, 1);
	core::ByteReader reader(writer.Bytes());
	type.Read(reader, &read, 1);
	CHECK_FALSE(reader.Failed());
	CHECK(read.Bone == Name("Head"));
	CHECK(read.ParentBone == Name("Torso"));
	CHECK(read.Group == written.Group);
	CHECK(read.Shape == ShapeKind::Capsule);
	CHECK(read.UpperAngles == written.UpperAngles);
}

TEST_CASE("a limp rig is drawn from its bodies and goes back to its clip", "[scene][ragdoll]") {
	Person person;
	ecs::Store &store = person.Store;
	const Entity torso = person.BoneNamed("Torso"), arm = person.BoneNamed("LeftShoulder");
	const CFrame waving = CFrame::FromAxisAngle({0, 0, 1}, -1.0f);
	const CFrame limp = CFrame(Vector3{4, 1, 2}) * CFrame::FromAxisAngle({1, 0, 0}, 1.5f);
	const CFrame offset(Vector3{-0.5f, -0.5f, 0.0f});
	std::vector<Entity> bodies;
	for (const Entity bone : {torso, arm}) {
		const Entity body = person.Make("Part", person.Controller);
		const CFrame at = bone == torso ? limp : limp * CFrame(Vector3{-1.0f, 0.5f, 0.3f});
		store.Set(body, Transform{at * (bone == arm ? offset : CFrame())});
		store.Set(
			body,
			RagdollBody{person.Controller, bone, bone == arm ? offset : CFrame(), uint32_t(bodies.size())}
		);
		bodies.push_back(body);
	}
	const auto near = [](const CFrame &a, const CFrame &b) {
		return (a.Position - b.Position).Magnitude() < 1e-3f &&
			   (a.LookVector() - b.LookVector()).Magnitude() < 1e-3f &&
			   (a.UpVector() - b.UpVector()).Magnitude() < 1e-3f;
	};
	// The clip writes the arm each frame. Nothing animates the torso.
	const auto frame = [&] {
		store.SetFrame(RAGDOLL_BLEND_SECONDS / 4.0f, 0.0f);
		store.GetMutable<Bone>(arm)->Transform = waving;
		return PoseRagdolls(store);
	};
	const CFrame standing = ResolveBone(store, torso);
	CHECK(frame() == 2);
	// Part of the way, then there.
	const Vector3 falling = ResolveBone(store, torso).Position;
	CHECK((falling - standing.Position).Magnitude() > 0.01f);
	CHECK((falling - limp.Position).Magnitude() > 0.01f);
	for (int more = 0; more < 4; more++)
		(void)frame();
	CHECK(near(ResolveBone(store, torso), limp));
	CHECK(near(ResolveBone(store, arm), limp * CFrame(Vector3{-1.0f, 0.5f, 0.3f})));

	// Up again, somewhere else: from where it lay to the clip.
	for (const Entity body : bodies)
		store.DestroyInstance(body);
	store.Set(person.Root, Transform{CFrame(Vector3{5, 3, 0})});
	CHECK(frame() == 2);
	CHECK((ResolveBone(store, torso).Position - limp.Position).Magnitude() < 2.5f);
	for (int more = 0; more < 5; more++)
		(void)frame();
	CHECK(store.Get<Bone>(arm)->Transform.Rotation() == waving.Rotation());
	CHECK(near(store.Get<Bone>(torso)->Transform, CFrame()));
	CHECK_FALSE(store.Has<RagdollPose>(torso));
	CHECK(frame() == 0);
}
