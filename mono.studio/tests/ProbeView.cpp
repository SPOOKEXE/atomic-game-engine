// Which probes a viewport shows, with their boxes.

#include "ProbeView.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>

TEST_SUITE_ID("studio.probeview")
TEST_DEPENDS("engine.scene.environment.reflectionprobe")

using namespace engine;
using core::Vector3;
using ecs::Entity;
using ecs::Store;

TEST_CASE("A viewport shows the probes that are selected, or all of them", "[studio][bounced]") {
	scene::RegisterSceneClasses();
	Store store("probe-view");
	const Entity light = store.CreateInstance(scene::LightProbeVolumeClass(), "Light"),
				 mirror = store.CreateInstance(scene::ReflectionProbeClass(), "Mirror"),
				 other = store.CreateInstance(scene::PartClass(), "Other");
	scene::LightProbes probes;
	probes.Size = {4, 2, 6};
	probes.Spacing = 2;
	store.Set(light, probes);
	store.Set(light, scene::Transform{core::CFrame(Vector3{10, 1, 0})});
	scene::ReflectionProbe ball;
	ball.Size = {2, 2, 2};
	ball.Offset = {0, 0.5f, 0};
	// One that is off is on show as well: it is there to be set up.
	ball.Enabled = false;
	store.Set(mirror, ball);
	store.Set(mirror, scene::Transform{});

	studio::ProbeView view;
	std::vector<render::AdornmentLine> lines;
	view.Build(store, false, std::array{other, mirror}, lines);
	CHECK(view.Lights.empty());
	REQUIRE(view.Reflections.size() == 1);
	CHECK(view.Reflections[0].Offset == ball.Offset);
	REQUIRE(lines.size() == 12);
	float sum = 0;
	for (const render::AdornmentLine &line : lines) {
		CHECK(line.Source == mirror);
		CHECK_FALSE(line.AlwaysOnTop);
		CHECK(std::fabs(line.From.X) == 1.0f);
		sum += (line.To - line.From).Magnitude();
	}
	CHECK(sum == 24.0f);

	lines.clear();
	view.Build(store, true, {}, lines);
	CHECK(lines.size() == 24);
	REQUIRE(view.Lights.size() == 1);
	CHECK(view.Reflections.size() == 1);
	CHECK(view.Lights[0].Counts == std::array<uint32_t, 3>{2, 1, 3});
	CHECK_FALSE(view.Lights[0].Baked.IsValid());

	// Nothing stays from before, and what is gone is passed over.
	store.Destroy(mirror);
	lines.clear();
	view.Build(store, false, std::array{mirror}, lines);
	CHECK(view.Lights.empty());
	CHECK(view.Reflections.empty());
	CHECK(lines.empty());
}
