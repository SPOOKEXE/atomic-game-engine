// What a new place opens with when Studio is given no game.
//
// The editor's own `NewGame` needs a renderer; the floor it lays and the table
// that decides whether any demo opens beside it do not.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <studio/Editor.hpp>

TEST_SUITE_ID("studio.default-place")

TEST_CASE("a fresh install opens no demo world", "[studio][default-place]") {
	for (const studio::Editor::DefaultWorldEntry &entry : studio::DefaultWorldCatalogue()) {
		INFO(entry.Key);
		CHECK_FALSE(entry.OnByDefault);
	}
}

TEST_CASE("the default place is an anchored baseplate whose top is y = 0", "[studio][default-place]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	ecs::Store store("default_place");

	const ecs::Entity baseplate = studio::LayBaseplate(store);
	REQUIRE(baseplate != ecs::NULL_ENTITY);

	const ecs::Entity workspace = store.FindFirstRoot("Workspace");
	REQUIRE(workspace != ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(workspace, "Baseplate") == baseplate);
	CHECK(store.FindFirstRoot("Lighting") != ecs::NULL_ENTITY);

	const auto *bounds = store.Get<scene::Bounds>(baseplate);
	const auto *transform = store.Get<scene::Transform>(baseplate);
	REQUIRE(bounds != nullptr);
	REQUIRE(transform != nullptr);
	CHECK(bounds->HalfExtent.X == 256.0f);
	CHECK(bounds->HalfExtent.Y == 0.5f);
	CHECK(bounds->HalfExtent.Z == 256.0f);
	CHECK(transform->Frame.Position.Y + bounds->HalfExtent.Y == 0.0f);
	CHECK_FALSE(store.Has<scene::Simulated>(baseplate));

	const auto *visual = store.Get<scene::Visual>(baseplate);
	REQUIRE(visual != nullptr);
	CHECK(visual->Tint.R < 0.5f);
	CHECK(visual->Tint.R > 0.05f);
}
