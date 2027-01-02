// The boxes of reflection probes as the scene keeps them: their limits, what a file brings, and which
// boxes a view is told of first.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/environment/ReflectionProbe.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <limits>

TEST_SUITE_ID("engine.scene.environment.reflectionprobe")
TEST_DEPENDS("engine.scene.registration")

using namespace engine;
using Catch::Approx;

TEST_CASE("a reflection probe keeps to its limits", "[scene][probes]") {
	scene::RegisterSceneClasses();
	ecs::Store store("reflection-probe");
	const ecs::Entity probe = store.CreateInstance(scene::ReflectionProbeClass(), "Hall");
	const auto held = [&] { return *store.Get<scene::ReflectionProbe>(probe); };
	const auto set = [&](const char *name, const auto &value) {
		return store.SetProperty(probe, core::Name(name), &value, sizeof(value));
	};
	CHECK(set("Size", core::Vector3{4, 3, 8}));
	CHECK(set("Offset", core::Vector3{1, -9, 0}));
	CHECK(held().Offset.X == Approx(1.0f));
	CHECK(held().Offset.Y == Approx(-1.47f));
	// A smaller box takes its place to look from along.
	CHECK(set("Size", core::Vector3{1, 0, 8}));
	CHECK(held().Size.Y == Approx(0.25f));
	CHECK(held().Offset.X == Approx(0.49f));
	const float nowhere = std::numeric_limits<float>::quiet_NaN();
	CHECK_FALSE(set("Size", core::Vector3{nowhere, 1, 1}));
	CHECK_FALSE(set("Offset", core::Vector3{0, nowhere, 0}));
	CHECK(held().Size.X == Approx(1.0f));

	for (const auto &[asked, given] : std::array<std::array<int32_t, 2>, 6>{
			 {{0, 64}, {-7, 64}, {64, 64}, {100, 128}, {256, 256}, {1 << 30, 512}}
		 }) {
		CHECK(set("Resolution", asked));
		CHECK(held().Resolution == uint32_t(given));
	}
}

TEST_CASE("a reflection probe comes back from a file, and junk does not", "[scene][probes]") {
	scene::RegisterSceneClasses();
	scene::ReflectionProbe saved;
	saved.Size = {4, 3, 8};
	saved.Offset = {1, 0.5f, -2};
	saved.Fade = 0.5f;
	saved.Resolution = 128;
	saved.Baked = core::Name("light/hall.atex");
	saved.Enabled = false;
	const auto &kind = ecs::Components::Describe(ecs::Components::Of<scene::ReflectionProbe>());
	const auto through = [&](const scene::ReflectionProbe &row, scene::ReflectionProbe &back) {
		core::ByteWriter writer;
		kind.Write(writer, &row, 1);
		core::ByteReader reader(writer.Bytes());
		kind.Read(reader, &back, 1);
		return !reader.Failed();
	};
	scene::ReflectionProbe back;
	REQUIRE(through(saved, back));
	CHECK(back.Size == saved.Size);
	CHECK(back.Offset == saved.Offset);
	CHECK(back.Fade == saved.Fade);
	CHECK(back.Resolution == 128);
	CHECK(back.Baked == saved.Baked);
	CHECK_FALSE(back.Enabled);
	saved.Fade = std::numeric_limits<float>::infinity();
	CHECK_FALSE(through(saved, back));
	saved.Fade = -4.0f;
	saved.Resolution = 77;
	REQUIRE(through(saved, back));
	CHECK(back.Fade == 0.0f);
	CHECK(back.Resolution == 128);
}

TEST_CASE("a view hears of baked reflection probes, the smallest first", "[scene][probes]") {
	scene::RegisterSceneClasses();
	ecs::Store store("reflection-probes");
	const auto box = [&](const char *name, float side, const char *baked, bool enabled) {
		const ecs::Entity entity = store.CreateInstance(scene::ReflectionProbeClass(), name);
		scene::ReflectionProbe probe;
		probe.Size = {side, 3, side};
		if (*baked != 0) probe.Baked = core::Name(baked);
		probe.Enabled = enabled;
		store.Set(entity, probe);
	};
	box("House", 20, "light/house.atex", true);
	box("Room", 4, "light/room.atex", true);
	box("Not baked", 2, "", true);
	box("Off", 2, "light/off.atex", false);
	std::array<scene::ReflectionProbeState, 4> found;
	REQUIRE(scene::ResolveReflectionProbes(store, found) == 2);
	CHECK(found[0].Baked == core::Name("light/room.atex"));
	CHECK(found[1].Baked == core::Name("light/house.atex"));
	CHECK(scene::ResolveReflectionProbes(store, std::span(found).first(1)) == 1);
}
