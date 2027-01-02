// The boxes of light probes as the scene keeps them: where the probes stand, and which boxes a view
// is told of first.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/environment/BouncedLight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <limits>

TEST_SUITE_ID("engine.scene.environment.bouncedlight")
TEST_DEPENDS("engine.scene.registration")

using namespace engine;
using Catch::Approx;

TEST_CASE("the probes of a box stand in the middle of their cells", "[scene][probes]") {
	const scene::ProbeGrid grid = scene::ProbeGridOf({4, 3, 8}, 1.0f);
	CHECK(grid.Counts == std::array<uint32_t, 3>{4, 3, 8});
	const core::Vector3 first = grid.PlaceOf(0), last = grid.PlaceOf(grid.Total() - 1);
	CHECK(first.X == Approx(-1.5f));
	CHECK(first.Y == Approx(-1.0f));
	CHECK(first.Z == Approx(-3.5f));
	CHECK(last.X == Approx(1.5f));
	CHECK(last.Y == Approx(1.0f));
	CHECK(last.Z == Approx(3.5f));

	// Never further apart than asked for, and one in a box smaller than that.
	const scene::ProbeGrid closer = scene::ProbeGridOf({4.5f, 0.3f, 1}, 2.0f);
	CHECK(closer.Counts == std::array<uint32_t, 3>{3, 1, 1});
	CHECK(closer.Spacing.X == Approx(1.5f));
	CHECK(closer.PlaceOf(1).X == Approx(0.0f).margin(1e-5));

	// A box too big for its spacing spreads them out.
	const float nowhere = std::numeric_limits<float>::quiet_NaN();
	for (const float spacing : {0.25f, 0.0f, nowhere})
		CHECK(scene::ProbeGridOf({5000, 100, 5000}, spacing).Total() <= scene::MAXIMUM_PROBES);
}

TEST_CASE("a view hears of baked boxes, the finest first", "[scene][probes]") {
	scene::RegisterSceneClasses();
	ecs::Store store("light-probes");
	const auto box = [&](const char *name, float spacing, const char *baked, bool enabled) {
		const ecs::Entity entity = store.CreateInstance(scene::LightProbeVolumeClass(), name);
		scene::LightProbes probes;
		probes.Spacing = spacing;
		if (*baked != 0) probes.Baked = core::Name(baked);
		probes.Enabled = enabled;
		store.Set(entity, probes);
	};
	box("Street", 4.0f, "light/street.atex", true);
	box("Room", 1.0f, "light/room.atex", true);
	box("Not baked", 0.5f, "", true);
	box("Off", 0.5f, "light/off.atex", false);
	std::array<scene::LightProbeState, 4> found;
	REQUIRE(scene::ResolveLightProbes(store, found) == 2);
	CHECK(found[0].Baked == core::Name("light/room.atex"));
	CHECK(found[1].Baked == core::Name("light/street.atex"));
	CHECK(found[0].Counts == scene::ProbeGridOf(found[0].Size, 1.0f).Counts);
	CHECK(scene::ResolveLightProbes(store, std::span(found).first(1)) == 1);
}
