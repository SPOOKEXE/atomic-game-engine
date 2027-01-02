// What the person at a machine chose: out of a script's reach, and out of every file.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/PlayerGraphics.hpp>
#include <engine/scene/environment/RenderingFallback.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.player-graphics")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::scene;

TEST_CASE("each choice of the player has a name that is read back", "[scene][player-graphics]") {
	for (const RayTracingChoice choice : RayTracingChoices())
		CHECK(RayTracingChoiceNamed(NameOf(choice)) == choice);
	for (const QualityLevel level : QualityLevels())
		CHECK(QualityLevelNamed(NameOf(level)) == level);
	CHECK(RayTracingChoiceNamed("pathtraced") == RayTracingChoice::PathTraced);
	CHECK(QualityLevelNamed("HIGH") == QualityLevel::High);
	CHECK_FALSE(RayTracingChoiceNamed("Path traced"));
	CHECK_FALSE(QualityLevelNamed(""));
	CHECK(NameOf(static_cast<QualityLevel>(99)) == "Game");
}

TEST_CASE(
	"a save holds the author's fallback and nothing of the player's choice", "[scene][player-graphics]"
) {
	RegisterSceneClasses();
	Store store("playergraphics.save"), loaded("playergraphics.load");
	InstallServices(store);
	const Entity lighting = ServiceOf(store, Classes::Find(Name("Lighting")));
	CHECK_FALSE(RenderingFallbackOf(store).IsValid());
	const auto read = [&](Entity service) {
		Name value;
		REQUIRE(store.GetProperty(service, Name("RenderingFallback"), &value, sizeof(value)));
		return value;
	};
	CHECK(read(lighting) == Name("WorldSetting"));
	const Name raster("DefaultPBR");
	REQUIRE(store.SetProperty(lighting, Name("RenderingFallback"), &raster, sizeof(raster)));
	CHECK(read(lighting) == raster);

	engine::core::ByteWriter plain, chosen;
	REQUIRE(store.Save(plain));
	store.SetResource(PlayerGraphics{RayTracingChoice::Off, QualityLevel::Low});
	REQUIRE(store.Save(chosen));
	engine::core::ByteReader reader(chosen.Bytes());
	REQUIRE(loaded.Load(reader));
	CHECK(RenderingFallbackOf(loaded) == raster);
	const auto *held = loaded.Resource<PlayerGraphics>();
	CHECK((held == nullptr || *held == PlayerGraphics{}));

	// No class has a property that reads or writes it, so no script has a way to it.
	const auto graphics = Components::Of<PlayerGraphics>();
	const auto touches = [&](const engine::ecs::ComponentSet *set) {
		return set != nullptr && set->Contains(graphics);
	};
	size_t seen = 0;
	for (size_t index = 0; index < Classes::Count(); index++)
		for (const auto &property :
			 Classes::Describe(engine::ecs::ClassId{static_cast<uint16_t>(index)}).Properties) {
			seen++;
			CHECK_FALSE((touches(property.Reads) || touches(property.Writes)));
		}
	CHECK(seen > 100);
}
