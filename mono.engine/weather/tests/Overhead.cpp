#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/weather/Overhead.hpp>
#include <engine/weather/Runtime.hpp>
#include <engine/weather/StatefulRuntime.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

TEST_SUITE_ID("engine.weather.overhead")
TEST_DEPENDS("engine.weather.weather")
TEST_DEPENDS("engine.weather.statefulruntime")

using namespace engine;
using Catch::Approx;

namespace {
	// One procedural layer at one tick, asked for the sky light at a viewer.
	struct Sky {
		explicit Sky(const scene::WeatherCompute &controls, uint64_t tick = 100)
			: Controls(controls), Compiled(weather::Compile(controls, 18)) {
			REQUIRE(Compiled);
			At(tick);
		}
		void At(uint64_t tick) {
			Time = weather::ResolveTime(weather::InitialAnchor(Compiled->Definition), tick);
			REQUIRE(Time);
			Cloud.reset();
		}
		float Light(core::Vector3 viewer, float scale = 1, float dimming = 1) {
			if (!Cloud || !Cloud->Covers(viewer))
				Cloud = weather::SampleOverheadCloud(*Compiled, *Time, Controls, viewer);
			REQUIRE(Cloud);
			return weather::SkyLightBelow(*Cloud, viewer, scale, dimming);
		}

		scene::WeatherCompute Controls;
		std::optional<weather::CompiledWeather> Compiled;
		std::optional<weather::WeatherTime> Time;
		std::optional<weather::OverheadCloud> Cloud;
	};
}

TEST_CASE("cloud cover dims sky light by optical depth and never to black", "[weather]") {
	// The curve: whole when clear, halfway to the floor at 0.75 * (1 - g) * tau = 1.
	CHECK(weather::SkyLightThrough(0) == 1.0f);
	CHECK(weather::SkyLightThrough(-5) == 1.0f);
	CHECK(weather::SkyLightThrough(std::numeric_limits<float>::quiet_NaN()) == 1.0f);
	CHECK(weather::SkyLightThrough(1 / 0.1125f) == Approx((1 + weather::MINIMUM_SKY_LIGHT) / 2));
	CHECK(
		weather::SkyLightThrough(std::numeric_limits<float>::infinity()) == Approx(weather::MINIMUM_SKY_LIGHT)
	);
	float previous = 1;
	for (float depth = 1; depth < 10000; depth *= 2) {
		const float light = weather::SkyLightThrough(depth);
		CHECK(light < previous);
		CHECK(light > weather::MINIMUM_SKY_LIGHT);
		previous = light;
	}

	const core::Vector3 ground{37, 2, -51};
	scene::WeatherCompute controls;
	controls.Domain = scene::WeatherDomain::Horizon;
	// A sky averaged over places far enough apart to see different cloud.
	const auto lightAt = [&](float coverage, float condensate) {
		controls.Coverage = coverage;
		controls.CondensateScale = condensate;
		Sky sky(controls);
		float total = 0;
		for (int32_t place = 0; place < 16; ++place)
			total += sky.Light(ground + core::Vector3{place * 2048.0f, 0, 0});
		return total / 16;
	};
	const float clear = lightAt(0, 0.002f), partial = lightAt(0.5f, 0.002f);
	const float overcast = lightAt(1, 0.002f), thick = lightAt(1, 0.008f);
	CAPTURE(clear, partial, overcast, thick);
	CHECK(clear == 1.0f);
	CHECK(partial < 0.98f);
	CHECK(overcast < partial - 0.1f);
	CHECK(thick < overcast - 0.1f);
	CHECK(thick >= weather::MINIMUM_SKY_LIGHT);

	// `controls` is a thick overcast from here on.
	Sky sky(controls);
	const float covered = sky.Light(ground);
	const float top = controls.BaseHeightMetres + controls.ThicknessMetres;
	const float inside = sky.Light({37, top - 200, -51});
	CHECK(inside > covered);
	CHECK(inside < 1);
	CHECK(sky.Light({37, top + controls.CellSizeMetres, -51}) == 1.0f);

	// Strength and drawn opacity scale the loss; zero of either is the identity.
	CHECK(sky.Light(ground, 1, 0) == 1.0f);
	CHECK(sky.Light(ground, 0, 1) == 1.0f);
	CHECK(1 - sky.Light(ground, 1, 0.5f) == Approx((1 - covered) / 2));
	CHECK(sky.Light(ground, 0.1f) > covered);
	CHECK(Sky(controls).Light(ground) == sky.Light(ground));

	// A bounded layer covers only the sky over its own extent.
	controls.Domain = scene::WeatherDomain::Bounded;
	controls.ExtentMetres = {4096, 4096, 4096};
	Sky bounded(controls);
	CHECK(bounded.Light({0, 2, 0}) < 0.5f);
	CHECK(bounded.Light({2048, 2, 0}) > bounded.Light({0, 2, 0}) + 0.1f);
	CHECK(bounded.Light({8192, 2, 0}) == 1.0f);

	// Refusals leave the caller with no patch rather than a wrong one.
	auto later = *sky.Time;
	++later.Revision;
	CHECK_FALSE(weather::SampleOverheadCloud(*sky.Compiled, later, sky.Controls, ground));
	CHECK_FALSE(
		weather::SampleOverheadCloud(
			*sky.Compiled, *sky.Time, sky.Controls, {std::numeric_limits<float>::infinity(), 0, 0}
		)
	);
}

TEST_CASE("sky light below cloud changes smoothly as the viewer and the cells move", "[weather]") {
	scene::WeatherCompute controls;
	controls.Domain = scene::WeatherDomain::Horizon;
	controls.Coverage = 0.6f;
	controls.WindMetresPerSecond = {30, 0, 12};
	Sky sky(controls);
	const auto largestStep = [&](size_t count, const auto &light) {
		float previous = light(size_t{0}), step = 0, low = previous, high = previous;
		for (size_t index = 1; index < count; ++index) {
			const float now = light(index);
			step = std::max(step, std::abs(now - previous));
			low = std::min(low, now);
			high = std::max(high, now);
			previous = now;
		}
		CHECK(high > low + 0.02f);
		return step;
	};
	// Eight metres a step over several patches on the ground, then straight up through the deck.
	size_t patches = 0;
	std::array<int32_t, 2> centre{};
	CHECK(largestStep(1024, [&](size_t index) {
			  const float light = sky.Light({index * 8.0f - 900, 2, index * -5.0f});
			  if (centre != sky.Cloud->Centre) ++patches;
			  centre = sky.Cloud->Centre;
			  return light;
		  }) < 0.01f);
	CHECK(patches > 3);
	CHECK(largestStep(400, [&](size_t index) { return sky.Light({10, index * 8.0f, 10}); }) < 0.02f);
	// Consecutive ticks over two weather minutes.
	CHECK(largestStep(2400, [&](size_t index) {
			  sky.At(index);
			  return sky.Light({10, 2, 10});
		  }) < 0.02f);
}

TEST_CASE("stateful cloud dims sky light from its physical cells", "[weather][stateful]") {
	scene::RegisterSceneComponents();
	weather::RegisterWeatherRuntimeComponents();
	ecs::Store store("overhead");
	const auto provider = store.Create("weather");
	scene::WeatherCompute controls;
	controls.Mode = scene::WeatherMode::Stateful;
	controls.BaseHeightMetres = 256;
	controls.ThicknessMetres = 512;
	controls.ExtentMetres = {1024, 512, 1024};
	store.Set(provider, controls);
	CHECK_FALSE(weather::QueryOverheadCloud(store, provider, {}));
	store.AdvanceTick(0.05f);
	weather::UpdateWeatherClocks(store);
	weather::UpdateStatefulWeather(store);
	weather::UpdateWeatherRuntime(store);
	const auto light = [](ecs::Store &from, ecs::Entity layer, core::Vector3 viewer) {
		const auto cloud = weather::QueryOverheadCloud(from, layer, viewer);
		REQUIRE(cloud);
		return weather::SkyLightBelow(*cloud, viewer, 1, 1);
	};
	const auto fill = [&](float condensate) {
		auto state = *store.Get<weather::StatefulWeatherState>(provider);
		for (auto &cell : state.Simulation.Cells)
			cell.CondensateKilogramsPerCubicMetre = condensate;
		store.Set(provider, std::move(state));
	};
	REQUIRE(store.Get<weather::StatefulWeatherState>(provider));
	fill(0);
	CHECK(light(store, provider, {0, 2, 0}) == 1.0f);
	fill(0.002f);
	const float below = light(store, provider, {0, 2, 0});
	// Every column over the centre has the same depth: 150 m^2/kg through 512 m.
	CHECK(below == Approx(weather::SkyLightThrough(0.002f * 150 * 512)));
	CHECK(light(store, provider, {0, 700, 0}) > below);
	CHECK(light(store, provider, {0, 800, 0}) == 1.0f);
	CHECK(light(store, provider, {4096, 2, 0}) == 1.0f);
	CHECK(light(store, provider, {512, 2, 0}) > below);

	// A store without the solver reads the published checkpoint instead.
	REQUIRE(weather::PublishStatefulCheckpoint(store, provider));
	store.Remove<weather::StatefulWeatherState>(provider);
	CHECK(light(store, provider, {0, 2, 0}) == below);

	controls.Enabled = false;
	controls.DefinitionRevision = store.Get<scene::WeatherCompute>(provider)->DefinitionRevision + 1;
	store.Remove<scene::WeatherAcceptedDefinition>(provider);
	store.Set(provider, controls);
	CHECK_FALSE(weather::QueryOverheadCloud(store, provider, {}));
}
