// `Motor6D` joints becoming the skeleton an animated model is posed by.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/MotorRigs.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.motor-rigs")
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
	struct Dummy {
		ecs::Store Store{"motor-rig"};
		Entity Model, Root, Torso, Head, Waist, Neck;

		explicit Dummy(const char *driver) {
			RegisterSceneClasses();
			Model = Make("Model", "Dummy", NULL_ENTITY);
			Root = Part("HumanoidRootPart", CFrame(Vector3{10, 5, 0}));
			Torso = Part("Torso", CFrame(Vector3{10, 5, 0}));
			Head = Part("Head", CFrame(Vector3{10, 7, 0}));
			// Authored outward in, so the order of creation is not the order of the tree.
			Neck = Motor("Neck", Torso, Head, {0, 1, 0}, {0, -1, 0});
			Waist = Motor("Waist", Root, Torso, {}, {});
			if (driver != nullptr) (void)Make(driver, driver, Model);
		}

		Entity Make(const char *type, const char *name, Entity parent) {
			const Entity made = Store.CreateInstance(ecs::Classes::Find(Name(type)), name);
			Store.SetParent(made, parent);
			return made;
		}

		Entity Part(const char *name, const CFrame &frame) {
			const Entity made = Make("Part", name, Model);
			REQUIRE(Store.SetProperty(made, Name("CFrame"), &frame, sizeof(frame)));
			return made;
		}

		Entity Motor(const char *name, Entity first, Entity second, Vector3 at0, Vector3 at1) {
			const Entity made = Make("Motor6D", name, first);
			JointInstance *joint = Store.GetMutable<JointInstance>(made);
			joint->Part0 = first;
			joint->Part1 = second;
			joint->C0 = CFrame(at0);
			joint->C1 = CFrame(at1);
			return made;
		}
	};
}

TEST_CASE("a motor poses the part it joins", "[scene][motorrigs]") {
	Dummy rig("Humanoid");
	ecs::Store &store = rig.Store;
	REQUIRE(BindMotorRigs(store) == 2);
	CHECK(MovesBone(store, rig.Waist));
	CHECK(store.Get<Skeleton>(rig.Root)->JointCount == 2);
	const Entity humanoid = store.FindFirstChild(rig.Model, "Humanoid");
	CHECK(store.Get<engine::scene::Humanoid>(humanoid)->RootPart == rig.Root);
	CHECK(BindMotorRigs(store) == 0);

	const Name transform("Transform");
	const CFrame raised(Vector3{0, 3, 0});
	REQUIRE(store.SetProperty(rig.Neck, transform, &raised, sizeof(raised)));
	(void)PoseCharacters(store);
	CHECK(store.Get<Transform>(rig.Head)->Frame.Position.Y == Approx(10.0f));
	CHECK(store.Get<Transform>(rig.Torso)->Frame.Position.Y == Approx(5.0f));

	// Written joints are followed.
	store.GetMutable<JointInstance>(rig.Waist)->C0 = CFrame(Vector3{0, 1, 0});
	CHECK(BindMotorRigs(store) == 0);
	(void)PoseCharacters(store);
	CHECK(store.Get<Transform>(rig.Torso)->Frame.Position.Y == Approx(6.0f));
	store.GetMutable<JointInstance>(rig.Waist)->C0 = CFrame();

	// A copy is posed by its own motors.
	const Entity copy = store.CloneInstance(rig.Model);
	(void)BindMotorRigs(store);
	const Entity head = store.FindFirstChild(copy, "Head");
	const Entity neck = store.FindFirstChild(store.FindFirstChild(copy, "Torso"), "Neck");
	REQUIRE(MovesBone(store, neck));
	CHECK(store.Get<MotorJoint>(neck)->Bone != store.Get<MotorJoint>(rig.Neck)->Bone);
	const CFrame rest;
	REQUIRE(store.SetProperty(neck, transform, &rest, sizeof(rest)));
	(void)PoseCharacters(store);
	CHECK(store.Get<Transform>(head)->Frame.Position.Y == Approx(7.0f));
	CHECK(store.Get<Transform>(rig.Head)->Frame.Position.Y == Approx(10.0f));
}

TEST_CASE("a motor nothing animates stays a weld", "[scene][motorrigs]") {
	Dummy rig(nullptr);
	CHECK(BindMotorRigs(rig.Store) == 0);
	CHECK_FALSE(MovesBone(rig.Store, rig.Waist));
	CHECK(rig.Store.Get<Skeleton>(rig.Root) == nullptr);
	// Given something to animate it, it binds without its joints being touched.
	(void)rig.Make("Humanoid", "Humanoid", rig.Model);
	CHECK(BindMotorRigs(rig.Store) == 2);
}
