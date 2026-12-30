#include <engine/core/DeltaProfile.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/weather/WeatherEffects.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/weather/Runtime.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.weather-effects")
TEST_DEPENDS("engine.weather.consumers")
TEST_DEPENDS("engine.weather.events")

using namespace engine;
using Catch::Approx;

namespace {
	ecs::Entity Provider(ecs::Store &store) {
		scene::RegisterSceneClasses();
		weather::RegisterWeatherRuntimeComponents();
		const auto provider =
			store.CreateInstance(ecs::Classes::Find(core::Name("WeatherCompute")), "Weather");
		REQUIRE(provider != ecs::NULL_ENTITY);
		auto controls = *store.Get<scene::WeatherCompute>(provider);
		controls.PrecipitationRate = 8;
		controls.TemperatureVariationCelsius = 0;
		controls.TemperatureLapseCelsiusPerKilometre = 0;
		controls.BaseTemperatureCelsius = 15;
		store.Set(provider, controls);
		store.Set(provider, scene::WeatherClock{});
		return provider;
	}
	render::View ViewOf(ecs::Store &store, ecs::Entity provider) {
		render::View view;
		view.World = store.Identity();
		view.WorldName = core::Name(store.Name());
		view.CameraFrame.Position = {0, 2, 0};
		auto &environment = view.Lighting.EnvironmentState;
		environment.HasWeatherCompute = true;
		environment.HasWeatherClock = true;
		environment.CloudProvider = provider;
		environment.Weather = *store.Get<scene::WeatherCompute>(provider);
		environment.Clock = *store.Get<scene::WeatherClock>(provider);
		return view;
	}
}

TEST_CASE("weather geometry clips trajectories at the nearest actual oriented bound", "[weather]") {
	std::array<scene::DrawInstance, 2> geometry;
	geometry[0].Frame.Position = {0, 5, 0};
	geometry[0].HalfExtent = {4, 1, 4};
	geometry[1].Frame.Position = {0, 1, 0};
	geometry[1].HalfExtent = {4, 1, 4};
	const auto hit = render::WeatherGeometryHit(geometry, {0, 10, 0}, {0, -2, 0}, 10);
	REQUIRE(hit);
	CHECK(*hit == Approx(2));
	CHECK_FALSE(render::WeatherGeometryHit(geometry, {8, 10, 0}, {0, -2, 0}, 10));
	geometry[0].Transparency = 0.75f;
	const auto lower = render::WeatherGeometryHit(geometry, {0, 10, 0}, {0, -2, 0}, 10);
	REQUIRE(lower);
	CHECK(*lower == Approx(4));
	CHECK_FALSE(render::WeatherGeometryHit(geometry, {}, {}, -1));
}

TEST_CASE("weather emits generic particles and preserves them across quiet maintenance", "[weather]") {
	ecs::Store store("weather.effects");
	const auto provider = Provider(store);
	auto view = ViewOf(store, provider);
	render::WeatherEffectsFrame frame;
	effects::RibbonBuffer ribbons;
	std::vector<render::SceneLight> lights;
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	REQUIRE(frame.Precipitation);
	CHECK(frame.Precipitation->Source == provider);
	CHECK(scene::ValidGpuParticleField(frame.Precipitation->Field));
	// The packet says what may fall; the device decides what does, so an authored rate is enough.
	const auto &falls = frame.Precipitation->Precipitation;
	CHECK(falls.BoundMillimetresPerHour == 8);
	CHECK(falls.Scale == 1);
	CHECK(falls.SizedStones);
	CHECK_FALSE(falls.AuthoredSamples);
	const auto &wind = view.Lighting.EnvironmentState.Weather.WindMetresPerSecond;
	CHECK(falls.PathWindMetresPerSecond == core::Vector3{wind.X, 0, wind.Z});
	const auto *samples = frame.Precipitation->Field.SpawnSamples.data();
	const auto revision = frame.Precipitation->DefinitionRevision;
	view.Lighting.EnvironmentState.Clock.Tick = 1;
	view.Lighting.Ambient = {0.2f, 0.3f, 0.4f};
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	REQUIRE(frame.Precipitation);
	CHECK(frame.Precipitation->Field.SpawnSamples.data() == samples);
	CHECK(frame.Precipitation->DefinitionRevision == revision);
	CHECK(frame.Lighting.Ambient == view.Lighting.Ambient);
	view.Lighting.EnvironmentState.Weather.Enabled = false;
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	CHECK_FALSE(frame.Precipitation);
	CHECK_FALSE(frame.HasLighting);
}

TEST_CASE("weather reads the rows of a world again only when they moved", "[weather]") {
	ecs::Store store("weather.effects.rows");
	auto view = ViewOf(store, Provider(store));
	std::vector<scene::DrawInstance> rows(64);
	for (size_t row = 0; row < rows.size(); ++row)
		rows[row].Frame.Position = {float(row) * 4, 40, 0};
	view.Instances = rows;
	view.InstanceRevision = 7;
	render::WeatherEffectsFrame frame;
	effects::RibbonBuffer ribbons;
	std::vector<render::SceneLight> lights;
	const auto counts = [&] {
		core::DeltaProfile::SetEnabled(true);
		render::CollectWeatherEffects(store, view, frame, ribbons, lights);
		core::DeltaProfile::EndFrame();
		core::DeltaSample sample;
		core::DeltaProfile::Read(sample);
		core::DeltaProfile::SetEnabled(false);
		const auto hits = [&](std::string_view name) {
			uint64_t found = 0;
			for (const core::DeltaSource &source : sample.Sources)
				if (source.Name == name) found += source.Total.Hits;
			return found;
		};
		return std::pair{hits("render.weather.geometry.read"), hits("render.weather.effects.rebuild")};
	};
	CHECK(counts() == std::pair<uint64_t, uint64_t>{1, 1});
	CHECK(counts() == std::pair<uint64_t, uint64_t>{0, 0});
	// Rows written again as they were are read, and change nothing.
	view.InstanceRevision = 8;
	CHECK(counts() == std::pair<uint64_t, uint64_t>{1, 0});
	rows[3].Frame.Position.Y = 30;
	view.InstanceRevision = 9;
	CHECK(counts() == std::pair<uint64_t, uint64_t>{1, 1});
	// Without a promise every call reads them.
	view.InstanceRevision = 0;
	CHECK(counts() == std::pair<uint64_t, uint64_t>{1, 0});
	rows[3].Frame.Position.Y = 31;
	CHECK(counts() == std::pair<uint64_t, uint64_t>{1, 1});
}

TEST_CASE("an authored particle field gives a weather's precipitation its look", "[weather]") {
	ecs::Store store("weather.effects.authored");
	const auto provider = Provider(store);
	const auto look = store.CreateInstance(ecs::Classes::Find(core::Name("GpuParticleField")), "Rain");
	REQUIRE(look != ecs::NULL_ENTITY);
	auto field = *store.Get<scene::GpuParticleField>(look);
	field.Styles[0] = {{1.0f, 0.2f, 0.2f}, 1.0f, 0.5f, {}};
	store.Set(look, field);
	store.Set(look, scene::GpuParticleSource{provider, 0.5f});
	auto view = ViewOf(store, provider);
	render::WeatherEffectsFrame frame;
	effects::RibbonBuffer ribbons;
	std::vector<render::SceneLight> lights;
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	REQUIRE(frame.Precipitation);
	CHECK(frame.Precipitation->Field.Styles[0].Colour == core::Color3{1.0f, 0.2f, 0.2f});
	CHECK(frame.Precipitation->Field.Styles[0].Size == Approx(0.5f));
	CHECK(frame.Precipitation->Precipitation.BoundMillimetresPerHour == 4);
	CHECK(frame.Precipitation->Precipitation.Scale == 0.5f);
	CHECK_FALSE(frame.Precipitation->Precipitation.SizedStones);

	// Authored bounds and following reach the weather-driven field.
	field.HalfExtent = {16, 24, 16};
	field.VelocityResponse = 1.5f;
	store.Set(look, field);
	view.Lighting.EnvironmentState.Clock.Tick = 50;
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	REQUIRE(frame.Precipitation);
	CHECK(frame.Precipitation->Field.HalfExtent == core::Vector3{16, 24, 16});
	CHECK(frame.Precipitation->Field.VelocityResponse == Approx(1.5f));
	CHECK_FALSE(frame.Precipitation->Precipitation.AuthoredSamples);
	field.SpawnSamples = {{{1, 2, 3}, 4, {0, -5, 0}, 0}};
	store.Set(look, field);
	view.Lighting.EnvironmentState.Clock.Tick = 75;
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	REQUIRE(frame.Precipitation);
	CHECK(frame.Precipitation->Precipitation.AuthoredSamples);

	// Disabling the authored field stops that weather's precipitation.
	field.Enabled = false;
	store.Set(look, field);
	view.Lighting.EnvironmentState.Clock.Tick = 100;
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	CHECK_FALSE(frame.Precipitation);
}

TEST_CASE("a roof suppresses indoor precipitation without changing the authored rain rate", "[weather]") {
	ecs::Store store("weather.roof");
	const auto provider = Provider(store);
	auto view = ViewOf(store, provider);
	scene::DrawInstance roof;
	roof.Frame.Position = {0, 100, 0};
	roof.HalfExtent = {256, 1, 256};
	view.Instances = std::span<const scene::DrawInstance>(&roof, 1);
	render::WeatherEffectsFrame frame;
	effects::RibbonBuffer ribbons;
	std::vector<render::SceneLight> lights;
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	CHECK_FALSE(frame.Precipitation);
	const auto query = weather::QueryWeather(store, provider, view.CameraFrame.Position);
	REQUIRE(query);
	CHECK(query->Precipitation.LiquidMillimetresPerHour == Approx(8));
}

TEST_CASE("storm lightning reaches actual ribbons and expires by layer clock and copied age", "[weather]") {
	ecs::Store store("weather.flash");
	const auto provider = Provider(store);
	auto view = ViewOf(store, provider);
	weather::StormEvent event;
	event.Layer = weather::WeatherLayerName(store, provider);
	event.Id = {1, 1, 1};
	event.StartMetres = {0, 100, 0};
	event.EndMetres = {10, 0, 0};
	event.BranchSeed = 24;
	store.Set(provider, weather::WeatherEvents{{event}, 0});
	render::WeatherEffectsFrame frame;
	effects::RibbonBuffer ribbons;
	std::vector<render::SceneLight> lights;
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	CHECK(ribbons.Runs.size() == weather::MAX_LIGHTNING_SEGMENTS);
	CHECK(ribbons.Vertices.size() == weather::MAX_LIGHTNING_SEGMENTS * 4);
	REQUIRE(lights.size() == 1);
	CHECK(lights[0].Range == 512);
	ribbons = {};
	lights.clear();
	view.Lighting.EnvironmentState.Clock.Tick = 6;
	view.Lighting.EnvironmentState.Clock.ElapsedFractionQ32 =
		static_cast<uint32_t>(uint64_t{3} * (uint64_t{1} << 32) / 10);
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	CHECK(ribbons.Runs.empty());
	CHECK(lights.empty());

	// A later flash expires by its copied elapsed age across skipped base-rate edits.
	event.Id = {1, 1, 2};
	event.Tick = 1000;
	event.ElapsedSeconds = UINT64_MAX - 100;
	event.StartMetres = {0, 100, 0};
	event.EndMetres = {10, 0, 0};
	store.Set(provider, weather::WeatherEvents{{event}, 0});
	auto &clock = view.Lighting.EnvironmentState.Clock;
	clock.Tick = 1020;
	clock.TickRate = 100;
	clock.ElapsedSeconds = event.ElapsedSeconds;
	clock.ElapsedFractionQ32 = uint32_t{1} << 30;
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	REQUIRE(ribbons.Runs.size() == weather::MAX_LIGHTNING_SEGMENTS);
	REQUIRE(lights.size() == 1);
	CHECK(lights.front().Colour.R == Approx(15.0f * (1.0f - 0.25f / 0.3f)));
	ribbons = {};
	lights.clear();
	clock.TickRate = 40;
	clock.Tick = 1024;
	clock.ElapsedFractionQ32 = uint32_t{3} << 29;
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	CHECK(ribbons.Runs.empty());
	CHECK(lights.empty());
}

TEST_CASE("ground fog follows elevated terrain and composes once above the medium", "[weather]") {
	ecs::Store store("weather.fog.terrain");
	const auto provider = Provider(store);
	auto controls = *store.Get<scene::WeatherCompute>(provider);
	controls.FogStrength = 1;
	controls.BaseHeightMetres = 40;
	controls.BaseTemperatureCelsius = 5;
	controls.VapourMixingRatio = 0.03f;
	controls.AtmosphereDensityStrength = 0.5f;
	controls.AtmosphereHazeStrength = 0.5f;
	++controls.DefinitionRevision;
	store.Set(provider, controls);
	auto clock = *store.Get<scene::WeatherClock>(provider);
	clock.DefinitionRevision = controls.DefinitionRevision;
	store.Set(provider, clock);
	auto view = ViewOf(store, provider);
	view.CameraFrame.Position.Y = 100;
	view.Lighting.VolumeCount = 1;
	view.Lighting.Volumes[0].Enabled = true;
	view.Lighting.EnvironmentState.Air.Colour = {0.3f, 0.4f, 0.5f};
	scene::DrawInstance ground;
	ground.Frame.Position = {0, 25, 0};
	ground.HalfExtent = {512, 1, 512};
	view.Instances = std::span<const scene::DrawInstance>(&ground, 1);
	render::WeatherEffectsFrame frame;
	effects::RibbonBuffer ribbons;
	std::vector<render::SceneLight> lights;
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	REQUIRE(frame.Fog);
	CHECK(frame.Fog->Frame.Position.Y - frame.Fog->HalfExtent.Y == Approx(26));
	CHECK(frame.Fog->Frame.Position.Y + frame.Fog->HalfExtent.Y == Approx(40));
	CHECK(frame.Fog->Extinction > 0);
	CHECK(frame.Lighting.VolumeCount == 2);
	CHECK(frame.Lighting.EnvironmentState.Air.Colour == view.Lighting.EnvironmentState.Air.Colour);
	CHECK(frame.Lighting.EnvironmentState.Air.Density > view.Lighting.EnvironmentState.Air.Density);
	CHECK(frame.Lighting.EnvironmentState.Air.Haze == view.Lighting.EnvironmentState.Air.Haze);
	render::CollectWeatherEffects(store, view, frame, ribbons, lights);
	CHECK(frame.Lighting.VolumeCount == 2);
}

TEST_CASE("cloud overhead dims the sky ambient a camera draws with and nothing else", "[weather]") {
	ecs::Store store("weather.shade");
	const auto provider = Provider(store);
	auto controls = *store.Get<scene::WeatherCompute>(provider);
	auto clock = *store.Get<scene::WeatherClock>(provider);
	controls.PrecipitationRate = 0;
	controls.Domain = scene::WeatherDomain::Horizon;
	controls.VapourMixingRatio = controls.VapourScale;
	render::WeatherEffectsFrame frame;
	effects::RibbonBuffer ribbons;
	std::vector<render::SceneLight> lights;
	core::Vector3 eye{0, 2, 0};
	bool drawn = true;
	float cover = 1, height = scene::CloudCompute{}.Height;
	// Accepts `controls` as a new definition and draws one frame of it.
	const auto collect = [&] {
		clock.DefinitionRevision = ++controls.DefinitionRevision;
		store.Set(provider, controls);
		store.Set(
			provider, scene::WeatherAcceptedDefinition{controls, weather::WeatherLayerName(store, provider)}
		);
		store.Set(provider, clock);
		auto view = ViewOf(store, provider);
		view.CameraFrame.Position = eye;
		view.Lighting.OutdoorAmbient = {0.4f, 0.5f, 0.6f};
		auto &environment = view.Lighting.EnvironmentState;
		environment.HasClouds = true;
		environment.CloudLayer.Enabled = drawn;
		environment.CloudLayer.Cover = cover;
		environment.CloudLayer.Density = 1;
		environment.CloudVolume.Height = height;
		render::CollectWeatherEffects(store, view, frame, ribbons, lights);
		return view;
	};
	// Share of the authored sky light that reaches the drawn view.
	const auto share = [&] {
		const auto view = collect();
		const auto &shown = frame.HasLighting ? frame.Lighting : view.Lighting;
		CHECK(shown.Ambient == view.Lighting.Ambient);
		CHECK(shown.Direct == view.Lighting.Direct);
		const float red = shown.OutdoorAmbient.R / view.Lighting.OutdoorAmbient.R;
		CHECK(shown.OutdoorAmbient.B / view.Lighting.OutdoorAmbient.B == Approx(red));
		const auto &above = shown.EnvironmentState.SkyAmbientAboveCloud;
		CHECK(above.has_value() == (red < 1));
		if (above) CHECK(*above == view.Lighting.OutdoorAmbient);
		return red;
	};

	controls.Coverage = 1;
	const float overcast = share();
	CHECK(overcast >= weather::MINIMUM_SKY_LIGHT);
	CHECK(overcast < 0.6f);
	cover = 0.25f;
	CHECK(share() > overcast);
	cover = 1;
	// The rain path composes its own lighting and dims it alike.
	controls.AtmosphereHazeStrength = 0.5f;
	CHECK(share() == Approx(overcast));
	REQUIRE(frame.Sample);
	controls.AtmosphereHazeStrength = 0;

	// Nothing overhead leaves the packet empty: dimming off, clear sky, layer not
	// drawn, layer disabled, or a camera above the deck as it is drawn.
	const auto untouched = [&] {
		CHECK(share() == 1.0f);
		CHECK_FALSE(frame.HasLighting);
	};
	controls.AmbientDimming = 0;
	untouched();
	controls.AmbientDimming = 1;
	controls.Coverage = 0;
	untouched();
	controls.Coverage = 1;
	drawn = false;
	untouched();
	drawn = true;
	controls.Enabled = false;
	untouched();
	controls.Enabled = true;
	eye.Y = controls.BaseHeightMetres + controls.ThicknessMetres + controls.CellSizeMetres;
	untouched();
	height *= 4;
	CHECK(share() == Approx(overcast));
	height /= 4;

	// With world time passing, clearing weather lightens the view over seconds.
	eye.Y = 2;
	REQUIRE(share() == Approx(overcast));
	controls.Coverage = 0;
	float previous = overcast;
	uint32_t ticks = 0;
	for (; ticks < 1200 && frame.HasLighting; ++ticks) {
		store.AdvanceTick(1.0f / 60.0f);
		const float now = share();
		CHECK(now >= previous);
		CHECK(now - previous < 0.02f);
		previous = now;
	}
	CHECK(previous == 1.0f);
	CHECK(ticks > 60);

	// A camera cut shows the weather where it lands.
	controls.Coverage = 1;
	store.AdvanceTick(1.0f / 60.0f);
	CHECK(share() > 0.95f);
	eye.Y += 5000;
	store.AdvanceTick(1.0f / 60.0f);
	untouched();
	eye.Y = 2;
	store.AdvanceTick(1.0f / 60.0f);
	CHECK(share() == Approx(overcast));
}
