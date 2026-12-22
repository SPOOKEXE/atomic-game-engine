#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/ImageLoads.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.gui.imageloads")
TEST_TIER("fast")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;

using namespace engine::gui;

TEST_CASE("IsLoaded answers from the textures the host holds", "[gui][image]") {
	RegisterGuiClasses();
	Store store("gui_imageloads.held");
	const Entity label = store.CreateInstance(GuiClass("ImageLabel"), "Icon");
	Picture picture;
	picture.Image = Name("icons/held");
	store.Set(label, picture);

	const auto loaded = [&]() {
		bool value = true;
		REQUIRE(store.GetProperty(label, Name("IsLoaded"), &value, sizeof(value)));
		return value;
	};
	Name held("icons/held");
	int asked = 0;
	const auto refresh = [&](uint64_t revision) {
		return RefreshLoadedImages(store, revision, [&](Name image) {
			asked++;
			return image == held;
		});
	};

	// A world nobody draws, such as a server's, holds nothing.
	CHECK_FALSE(loaded());
	CHECK(refresh(1));
	CHECK(loaded());

	// Still textures and still pictures ask nothing again.
	const int before = asked;
	CHECK_FALSE(refresh(1));
	CHECK(asked == before);

	// A picture pointed elsewhere, then its texture arriving, then being dropped.
	picture.Image = Name("icons/late");
	store.Set(label, picture);
	CHECK(refresh(1));
	CHECK_FALSE(loaded());
	held = Name("icons/late");
	CHECK(refresh(2));
	CHECK(loaded());
	held = Name();
	CHECK(refresh(3));
	CHECK_FALSE(loaded());
}
