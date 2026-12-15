// A tween of a placement across a move of the world's origin.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/script/Tweens.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <vector>

TEST_SUITE_ID("engine.script.worldorigin")

using namespace engine;
using core::Vector3;
using ecs::Entity;

TEST_CASE("a tween ends at the place it was going to, wherever the origin is", "[script][world-origin]") {
	scene::RegisterSceneComponents();
	scene::RegisterSceneClasses();
	ecs::Store store("script.origin");
	world::WorldOrigin origin;
	origin.Step = 16.0f;
	store.SetResource(origin);
	const Entity part = store.CreateInstance(scene::PartClass(), "Platform");
	const auto position = [&] { return store.Get<scene::Transform>(part)->Frame.Position; };
	store.Set(part, scene::Transform{core::CFrame(Vector3{2.0f, 0.0f, 0.0f})});

	script::TweenTable tweens;
	std::vector<Entity> completed, dropped;
	core::TweenInfo info;
	info.Time = 1.0f;
	info.Style = core::EasingStyle::Linear;
	const auto toward = [&](const Vector3 &goal) {
		script::TweenGoal to;
		to.Property = core::Name("Position");
		to.Type = ecs::PropertyType::Vector3;
		to.Size = sizeof(Vector3);
		std::memcpy(to.Goal, &goal, sizeof(goal));
		const Entity tween = tweens.Create(store, part, info, {to}, dropped);
		REQUIRE(tween != ecs::NULL_ENTITY);
		REQUIRE(tweens.Play(store, tween));
		return tween;
	};
	(void)toward({10.0f, 0.0f, 0.0f});
	tweens.Advance(store, 0.5f, completed, dropped);
	CHECK((position() - Vector3{6.0f, 0.0f, 0.0f}).Magnitude() < 1e-4f);

	REQUIRE(world::ShiftWorldOrigin(store, {1, 0, -1}));
	tweens.Advance(store, 0.25f, completed, dropped);
	CHECK((position() - Vector3{-8.0f, 0.0f, 16.0f}).Magnitude() < 1e-4f);
	tweens.Advance(store, 0.5f, completed, dropped);
	CHECK(completed.size() == 1);
	CHECK((position() - Vector3{-6.0f, 0.0f, 16.0f}).Magnitude() < 1e-4f);

	// One made after a move takes its goal as the script gave it.
	REQUIRE(world::ShiftWorldOrigin(store, {-1, 0, 1}));
	(void)toward({0.0f, 5.0f, 0.0f});
	tweens.Advance(store, 2.0f, completed, dropped);
	CHECK((position() - Vector3{0.0f, 5.0f, 0.0f}).Magnitude() < 1e-4f);
}
