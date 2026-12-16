#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/LocalWelds.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.local-welds")

using Catch::Approx;
using namespace engine;
using core::CFrame;
using core::Name;
using core::Vector3;

TEST_CASE("a part a client welds to an authority's part rides it", "[scene][welds]") {
	scene::RegisterSceneClasses();
	ecs::Store store("local-welds");
	const auto place = [&](ecs::Entity part, float x) {
		store.GetMutable<scene::Transform>(part)->Frame = CFrame(Vector3{x, 0, 0});
	};
	const auto at = [&](ecs::Entity part) { return store.Get<scene::Transform>(part)->Frame.Position.X; };

	const ecs::Entity hand = store.CreateInstance(ecs::Classes::Find(Name("Part")), "Hand");
	place(hand, 10);

	// From here on every instance is the client's own.
	store.SetAdoptOnly(true);
	const ecs::Entity grip = store.CreatePredicted();
	const ecs::Entity blade = store.CreatePredicted();
	const ecs::Entity loose = store.CreatePredicted();
	for (const ecs::Entity part : {grip, blade, loose}) {
		store.Set(part, scene::Transform{});
		store.Set(part, scene::Simulated{});
	}
	place(grip, 0);
	place(blade, 3);
	place(loose, 40);

	// The grip by a stated offset, and the blade by the one it has now.
	const ecs::Entity weld = store.CreatePredicted();
	store.Set(weld, scene::JointInstance{hand, grip, CFrame(Vector3{1, 0, 0}), {}, true, {}});
	const ecs::Entity constraint = store.CreatePredicted();
	store.Set(constraint, scene::WeldConstraint{blade, grip, true, {}});

	REQUIRE(scene::HoldLocalWelds(store) == 1);
	place(hand, 20);
	CHECK(scene::FollowLocalWelds(store) == 2);
	CHECK(at(grip) == Approx(21));
	CHECK(at(blade) == Approx(24));
	CHECK(at(hand) == Approx(20));
	CHECK(at(loose) == Approx(40));
	CHECK(scene::FollowLocalWelds(store) == 0);

	// Let go, the blade stays where it was left.
	store.GetMutable<scene::WeldConstraint>(constraint)->Enabled = false;
	place(hand, 30);
	CHECK(scene::FollowLocalWelds(store) == 1);
	CHECK(at(blade) == Approx(24));
}
