// The sky and its independent linear fog effect.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.atmosphere")

using Catch::Approx;
using engine::core::Color3;
using engine::core::Name;
using engine::core::Vector2;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::Atmosphere;
using engine::scene::AtmosphereClass;
using engine::scene::Clouds;
using engine::scene::Environment;
using engine::scene::EnvironmentOf;
using engine::scene::InstallServices;
using engine::scene::LightingOf;
using engine::scene::LightingServiceComponent;
using engine::scene::RegisterSceneClasses;
using engine::scene::WorldLighting;

namespace {
	Entity Lighting(Store &store) {
		InstallServices(store);
		const Entity service = store.FindFirstRoot("Lighting");
		REQUIRE(service != engine::ecs::NULL_ENTITY);
		return service;
	}

	Entity AddAtmosphere(Store &store, const Atmosphere &air) {
		const Entity instance = store.CreateInstance(AtmosphereClass(), "Atmosphere");
		REQUIRE(store.SetParent(instance, Lighting(store)));
		store.Set(instance, air);
		return instance;
	}
}

TEST_CASE(
	"the sky is found below Lighting by class, and a world without one is clear air", "[scene][atmosphere]"
) {
	RegisterSceneClasses();
	Store store("atmosphere_test.lookup");
	Lighting(store);

	// Not the struct's own defaults, which describe a hazy day: a place that
	// never asked for haze must not acquire it on load.
	CHECK(EnvironmentOf(store).Air.Density == Approx(0.0f));
	CHECK_FALSE(EnvironmentOf(store).CloudLayer.Enabled);

	// A descendant walk rather than a child lookup, so a cloud layer under the
	// atmosphere resolves too.
	Atmosphere authored;
	authored.Density = 0.6f;
	const Entity air = AddAtmosphere(store, authored);
	const Entity clouds = store.CreateInstance(Classes::Find(Name("CloudCompute")), "Clouds");
	REQUIRE(store.SetParent(clouds, air));
	Clouds layer;
	layer.Cover = 0.75f;
	store.Set(clouds, layer);
	CHECK(EnvironmentOf(store).CloudLayer.Cover == Approx(0.75f));

	// This module's fixture rule: found by class and never by name, so a script
	// renaming `Lighting` cannot make the sky disappear.
	REQUIRE(store.SetInstanceName(store.FindFirstRoot("Lighting"), "Weather"));
	CHECK(EnvironmentOf(store).Air.Density == Approx(0.6f));
	CHECK(EnvironmentOf(store).CloudLayer.Cover == Approx(0.75f));
}

TEST_CASE("the resolved lighting carries the sky beside an undisturbed fog", "[scene][atmosphere]") {
	// Resolved once, where the fog is resolved, so a portal's far half and the
	// eye's own view read one answer rather than searching the tree twice. The
	// fog and the atmosphere are separate models and a world may author either.
	RegisterSceneClasses();
	Store store("atmosphere_test.resolved");

	const Entity fog = store.CreateInstance(Classes::Find(Name("FogEffect")), "Fog");
	REQUIRE(store.SetParent(fog, Lighting(store)));
	auto *effect = store.GetMutable<engine::scene::FogEffect>(fog);
	REQUIRE(effect != nullptr);
	effect->Color = Color3{0.2f, 0.3f, 0.4f};
	effect->Start = 25.0f;
	effect->End = 90.0f;

	Atmosphere air;
	air.Colour = Color3{0.9f, 0.5f, 0.2f};
	air.Density = 0.25f;
	air.Haze = 3.0f;
	AddAtmosphere(store, air);

	const Entity clouds = store.CreateInstance(Classes::Find(Name("CloudCompute")), "Clouds");
	REQUIRE(store.SetParent(clouds, Lighting(store)));

	Clouds layer;
	layer.Cover = 0.3f;
	layer.WindSpeed = 12.0f;
	layer.WindDirection = Vector2{-2.0f, 3.0f};
	store.Set(clouds, layer);

	const WorldLighting resolved = LightingOf(store);
	CHECK(resolved.FogStart == Approx(25.0f));
	CHECK(resolved.FogEnd == Approx(90.0f));
	CHECK(resolved.FogColor.B == Approx(0.4f));
	CHECK(resolved.EnvironmentState.Air.Density == Approx(0.25f));
	CHECK(resolved.EnvironmentState.Air.Colour.R == Approx(0.9f));
	CHECK(resolved.EnvironmentState.Air.Haze == Approx(3.0f));
	CHECK(resolved.EnvironmentState.CloudLayer.Enabled);
	CHECK(resolved.EnvironmentState.CloudLayer.Cover == Approx(0.3f));
	CHECK(resolved.EnvironmentState.CloudLayer.WindSpeed == Approx(12.0f));
	CHECK(resolved.EnvironmentState.CloudLayer.WindDirection == Vector2{-2.0f, 3.0f});
	const engine::core::Vector3 breeze = BreezeOf(resolved.EnvironmentState.CloudLayer);
	CHECK(breeze.X == Approx(-12.0 / std::sqrt(13.0)));
	CHECK(breeze.Y == 0.0f);
	CHECK(breeze.Z == Approx(18.0 / std::sqrt(13.0)));
	CHECK(BreezeOf(Clouds{.WindDirection = {}}) == engine::core::Vector3{});
	CHECK_FALSE(resolved.EnvironmentState.HasAtmosphereCompute);
	CHECK(resolved.EnvironmentState.HasClouds);
}

TEST_CASE("computed clouds advance from deterministic world time", "[scene][atmosphere][compute]") {
	RegisterSceneClasses();
	Store store("atmosphere_test.time");
	const Entity clouds = store.CreateInstance(Classes::Find(Name("CloudCompute")), "Clouds");
	REQUIRE(store.SetParent(clouds, Lighting(store)));

	CHECK(EnvironmentOf(store).CloudTime == Approx(0.0));
	store.AdvanceTick(0.25f);
	CHECK(EnvironmentOf(store).CloudTime == Approx(0.25));

	store.GetMutable<Clouds>(clouds)->WindDirection = Vector2{};
	CHECK(EnvironmentOf(store).CloudLayer.WindDirection == Vector2::XAxis);
}

TEST_CASE("only the first provider of each kind below Lighting resolves", "[scene][atmosphere][skybox]") {
	RegisterSceneClasses();
	Store store("atmosphere_test.providers");
	const Entity lighting = Lighting(store);

	const Entity outside = store.CreateInstance(Classes::Find(Name("SkyboxCompute")), "Outside");
	store.GetMutable<engine::scene::SkyboxCompute>(outside)->Seed = 90;

	const Entity firstSky = store.CreateInstance(Classes::Find(Name("SkyboxTextures")), "FirstSky");
	REQUIRE(store.SetParent(firstSky, lighting));
	store.GetMutable<engine::scene::SkyboxTextures>(firstSky)->Front = Name("sky/front.atex");

	const Entity secondSky = store.CreateInstance(Classes::Find(Name("SkyboxCompute")), "SecondSky");
	REQUIRE(store.SetParent(secondSky, lighting));
	store.GetMutable<engine::scene::SkyboxCompute>(secondSky)->Seed = 22;

	const Entity firstCloud = store.CreateInstance(Classes::Find(Name("CloudCompute")), "FirstCloud");
	REQUIRE(store.SetParent(firstCloud, lighting));
	store.GetMutable<Clouds>(firstCloud)->Cover = 0.2f;
	store.GetMutable<engine::scene::CloudCompute>(firstCloud)->Steps = 5;

	const Entity secondCloud = store.CreateInstance(Classes::Find(Name("CloudCompute")), "SecondCloud");
	REQUIRE(store.SetParent(secondCloud, lighting));
	store.GetMutable<Clouds>(secondCloud)->Cover = 0.9f;

	const Environment environment = EnvironmentOf(store);
	CHECK(environment.Skybox == engine::scene::SkyboxSource::Textures);
	CHECK(environment.Textures.Front == Name("sky/front.atex"));
	CHECK(environment.CloudLayer.Cover == Approx(0.2f));
	CHECK(environment.CloudVolume.Steps == 5);
	CHECK(environment.CloudProvider == firstCloud);
}

TEST_CASE(
	"compute variants carry the common authored component and a closed shader choice",
	"[scene][atmosphere][compute]"
) {
	RegisterSceneClasses();
	Store store("atmosphere_test.compute");
	const Entity lighting = Lighting(store);

	const Entity air =
		store.CreateInstance(Classes::Find(Name("AtmosphereProcedural")), "ComputedAtmosphere");
	REQUIRE(store.SetParent(air, lighting));
	store.GetMutable<Atmosphere>(air)->Density = 0.7f;
	store.GetMutable<engine::scene::AtmosphereProcedural>(air)->Samples = 31;

	const Entity clouds = store.CreateInstance(Classes::Find(Name("CloudCompute")), "ComputedClouds");
	REQUIRE(store.SetParent(clouds, lighting));
	store.GetMutable<Clouds>(clouds)->Cover = 0.4f;
	store.GetMutable<engine::scene::CloudCompute>(clouds)->Steps = 23;

	const Environment environment = EnvironmentOf(store);
	CHECK(environment.HasAtmosphere);
	CHECK(environment.HasAtmosphereCompute);
	CHECK(environment.Air.Density == Approx(0.7f));
	CHECK(environment.AirCompute.Enabled);
	CHECK(environment.AirCompute.Samples == 31);
	CHECK(environment.HasClouds);
	CHECK(environment.CloudLayer.Cover == Approx(0.4f));
	CHECK(environment.CloudVolume.Steps == 23);

	// Each shader is a closed dropdown: a member name sets it and anything else
	// is refused.
	const Entity sky = store.CreateInstance(Classes::Find(Name("SkyboxCompute")), "Sky");
	REQUIRE(store.SetParent(sky, lighting));
	const Name nebula("Nebula");
	const Name voxel("Voxel");
	const Name mars("Mars");
	REQUIRE(store.SetProperty(sky, Name("Shader"), &nebula, sizeof(nebula)));
	REQUIRE(store.SetProperty(clouds, Name("Shader"), &voxel, sizeof(voxel)));
	REQUIRE(store.SetProperty(air, Name("Shader"), &mars, sizeof(mars)));
	CHECK(store.Get<engine::scene::SkyboxCompute>(sky)->Shader == engine::scene::SkyboxComputeShader::Nebula);
	CHECK(store.Get<engine::scene::CloudCompute>(clouds)->Shader == engine::scene::CloudComputeShader::Voxel);
	CHECK(
		store.Get<engine::scene::AtmosphereProcedural>(air)->Shader ==
		engine::scene::AtmosphereProceduralShader::Mars
	);

	const Name unknown("NotAComputeShader");
	CHECK_FALSE(store.SetProperty(sky, Name("Shader"), &unknown, sizeof(unknown)));
	CHECK(store.Get<engine::scene::SkyboxCompute>(sky)->Shader == engine::scene::SkyboxComputeShader::Nebula);
	CHECK(engine::ecs::EnumTable::MembersOf(Name("SkyboxComputeShader")).size() == 5);
	CHECK(engine::ecs::EnumTable::MembersOf(Name("CloudComputeShader")).size() == 4);
	CHECK(engine::ecs::EnumTable::MembersOf(Name("AtmosphereProceduralShader")).size() == 4);
}

TEST_CASE("enabled properties preserve authored provider switches", "[scene][atmosphere][enabled]") {
	RegisterSceneClasses();
	Store store("atmosphere_test.enabled");
	const Entity lighting = Lighting(store);
	const Entity sky = store.CreateInstance(Classes::Find(Name("SkyboxTextures")), "Sky");
	const Entity clouds = store.CreateInstance(Classes::Find(Name("CloudCompute")), "Clouds");
	const Entity atmosphere = store.CreateInstance(Classes::Find(Name("AtmosphereProcedural")), "Atmosphere");
	REQUIRE(store.SetParent(sky, lighting));
	REQUIRE(store.SetParent(clouds, lighting));
	REQUIRE(store.SetParent(atmosphere, lighting));

	const bool disabled = false;
	REQUIRE(store.SetProperty(sky, Name("Enabled"), &disabled, sizeof(disabled)));
	REQUIRE(store.SetProperty(clouds, Name("Enabled"), &disabled, sizeof(disabled)));
	REQUIRE(store.SetProperty(atmosphere, Name("ProceduralEnabled"), &disabled, sizeof(disabled)));
	CHECK_FALSE(store.Get<engine::scene::SkyboxTextures>(sky)->Enabled);
	CHECK_FALSE(store.Get<Clouds>(clouds)->Enabled);
	CHECK_FALSE(store.Get<engine::scene::AtmosphereProcedural>(atmosphere)->Enabled);

	const Environment environment = EnvironmentOf(store);
	CHECK_FALSE(environment.Textures.Enabled);
	CHECK_FALSE(environment.CloudLayer.Enabled);
	CHECK_FALSE(environment.AirCompute.Enabled);
	CHECK(environment.HasClouds);
	CHECK(environment.HasAtmosphereCompute);
}

TEST_CASE("CloudCompute is the one cloud class", "[scene][atmosphere][clouds]") {
	RegisterSceneClasses();
	const engine::ecs::ClassId cloudCompute = Classes::Find(Name("CloudCompute"));
	REQUIRE(cloudCompute.IsValid());
	CHECK(Classes::Describe(cloudCompute).Parent == Classes::Find(Name("Instance")));
	// The retired names resolve to it, and no class is registered under them.
	CHECK(Classes::Find(Name("Clouds")) == cloudCompute);
	CHECK(Classes::Find(Name("CloudProcedural")) == cloudCompute);
	for (size_t index = 0; index < Classes::Count(); index++) {
		const Name name = Classes::Describe(engine::ecs::ClassId{static_cast<uint32_t>(index)}).Name;
		CHECK(name != Name("Clouds"));
		CHECK(name != Name("CloudProcedural"));
	}

	Store store("atmosphere_test.one_class");
	const Entity cloud = store.CreateInstance(Classes::Find(Name("Clouds")), "Legacy");
	CHECK(store.ClassOf(cloud) == cloudCompute);

	// One property set with one `Enabled`.
	const auto &properties = Classes::Describe(cloudCompute).Properties;
	for (const char *name :
		 {"Color",
		  "Cover",
		  "Density",
		  "WindSpeed",
		  "WindDirection",
		  "CellSize",
		  "Detail",
		  "Height",
		  "Thickness",
		  "Steps",
		  "Seed",
		  "Shader",
		  "Enabled"}) {
		INFO(name);
		CHECK(std::count_if(properties.begin(), properties.end(), [&](const auto &property) {
				  return property.Name == Name(name);
			  }) == 1);
	}
	CHECK(std::none_of(properties.begin(), properties.end(), [](const auto &property) {
		return property.Name == Name("ComputeEnabled");
	}));

	const Clouds look = *store.Get<Clouds>(cloud);
	const engine::scene::CloudCompute shape = *store.Get<engine::scene::CloudCompute>(cloud);
	CHECK(look.Enabled);
	CHECK(look.Cover == Approx(0.5f));
	CHECK(look.Density == Approx(0.7f));
	CHECK(shape.Steps == 12);
	CHECK(shape.CellSize == Approx(0.18f));
	CHECK(shape.Shader == engine::scene::CloudComputeShader::Cumulus);

	// Property writes clamp into the documented ranges.
	const float high = 5.0f;
	REQUIRE(store.SetProperty(cloud, Name("Cover"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(cloud, Name("Detail"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(cloud, Name("CellSize"), &high, sizeof(high)));
	CHECK(store.Get<Clouds>(cloud)->Cover == Approx(1.0f));
	CHECK(store.Get<engine::scene::CloudCompute>(cloud)->Detail == Approx(1.0f));
	CHECK(store.Get<engine::scene::CloudCompute>(cloud)->CellSize == Approx(4.0f));
}

TEST_CASE("authored values out of range are clamped on resolve", "[scene][atmosphere]") {
	// Raw component data can arrive from a file or wire, so resolve clamps it.
	RegisterSceneClasses();
	Store store("atmosphere_test.clamp");

	Atmosphere air;
	air.Density = 4.0f;
	air.Offset = -9.0f;
	air.Glare = 100.0f;
	air.Haze = -2.0f;
	AddAtmosphere(store, air);

	const Atmosphere resolved = EnvironmentOf(store).Air;
	CHECK(resolved.Density == Approx(1.0f));
	CHECK(resolved.Offset == Approx(-1.0f));
	CHECK(resolved.Glare == Approx(10.0f));
	CHECK(resolved.Haze == Approx(0.0f));

	const Entity cloud = store.CreateInstance(Classes::Find(Name("CloudCompute")), "Clouds");
	REQUIRE(store.SetParent(cloud, Lighting(store)));
	engine::scene::CloudCompute shape;
	shape.Steps = 500;
	shape.Thickness = 0.0f;
	shape.CellSize = -1.0f;
	shape.Scattering = 3.0f;
	store.Set(cloud, shape);

	const Environment environment = EnvironmentOf(store);
	CHECK(environment.CloudVolume.Steps == 64);
	CHECK(environment.CloudVolume.Thickness == Approx(0.001f));
	CHECK(environment.CloudVolume.CellSize == Approx(0.001f));
	CHECK(environment.CloudVolume.Scattering == 1.0f);

	// A row keeps how far light spreads, and one saved before that reads as none.
	const auto &type =
		engine::ecs::Components::Describe(engine::ecs::Components::Of<engine::scene::CloudCompute>());
	engine::core::ByteWriter row;
	shape.Scattering = 0.6f;
	type.Write(row, &shape, 1);
	engine::scene::CloudCompute read;
	engine::core::ByteReader input(row.Bytes());
	type.Read(input, &read, 1);
	CHECK(input.Remaining() == 0);
	CHECK(read.Scattering == 0.6f);
	CHECK(read.CellSize == -1.0f);
	engine::core::ByteReader old(row.Bytes().subspan(4, row.Bytes().size() - 8));
	type.Read(old, &read, 1);
	CHECK_FALSE(old.Failed());
	CHECK(old.Remaining() == 0);
	CHECK(read.Scattering == 0.0f);
	CHECK(read.CellSize == -1.0f);
	CHECK(read.Steps == 500);
}

TEST_CASE(
	"a cloud with a weather source draws that weather with its own shadow settings",
	"[scene][atmosphere][weather]"
) {
	RegisterSceneClasses();
	Store store("atmosphere_test.cloud_source");
	const Entity lighting = Lighting(store);

	// The weather sits first, so without the source rule it would be selected
	// and draw itself.
	const Entity weather = store.CreateInstance(Classes::Find(Name("WeatherCompute")), "Weather");
	REQUIRE(store.SetParent(weather, lighting));
	auto controls = *store.Get<engine::scene::WeatherCompute>(weather);
	controls.ShadowStrength = 0.3f;
	controls.Seed = 77;
	store.Set(weather, controls);

	const Entity cloud = store.CreateInstance(Classes::Find(Name("CloudCompute")), "Clouds");
	REQUIRE(store.SetParent(cloud, lighting));
	Clouds look;
	look.Cover = 0.4f;
	store.Set(cloud, look);
	store.Set(cloud, engine::scene::CloudSource{weather});

	Environment environment = EnvironmentOf(store);
	CHECK(environment.HasWeatherCompute);
	CHECK(environment.CloudProvider == weather);
	CHECK(environment.Weather.Seed == 77);
	CHECK(environment.CloudLayer.Cover == Approx(0.4f));
	CHECK(environment.Weather.ShadowStrength == Approx(0.3f));

	// The cloud reads what a new one would have, and the first write gives it settings
	// of its own, which replace the weather's.
	const auto number = [&](Entity on, const char *name) {
		float value = 0.0f;
		REQUIRE(store.GetProperty(on, Name(name), &value, sizeof(value)));
		return value;
	};
	CHECK(number(cloud, "ShadowStrength") == Approx(0.7f));
	CHECK(number(weather, "ShadowStrength") == Approx(0.3f));
	CHECK_FALSE(store.Has<engine::scene::CloudShadows>(cloud));
	const float strength = 0.9f, wild = 7.0f, none = std::numeric_limits<float>::quiet_NaN();
	const bool off = false;
	const int32_t negative = -1, cascades = 2;
	CHECK_FALSE(store.SetProperty(cloud, Name("ShadowStrength"), &none, sizeof(none)));
	REQUIRE(store.SetProperty(cloud, Name("ShadowStrength"), &wild, sizeof(wild)));
	CHECK(number(cloud, "ShadowStrength") == Approx(1.0f));
	REQUIRE(store.SetProperty(cloud, Name("ShadowStrength"), &strength, sizeof(strength)));
	REQUIRE(store.SetProperty(cloud, Name("ShadowsEnabled"), &off, sizeof(off)));
	CHECK_FALSE(store.SetProperty(cloud, Name("ShadowCascades"), &negative, sizeof(negative)));
	REQUIRE(store.SetProperty(cloud, Name("ShadowCascades"), &cascades, sizeof(cascades)));
	// The weather's own property of that name is still the weather's.
	REQUIRE(store.SetProperty(weather, Name("ShadowCascades"), &cascades, sizeof(cascades)));
	CHECK_FALSE(store.Has<engine::scene::CloudShadows>(weather));
	CHECK(EnvironmentOf(store).Weather.ShadowCascades == 2);
	environment = EnvironmentOf(store);
	CHECK(environment.Weather.ShadowStrength == Approx(0.9f));
	CHECK_FALSE(environment.Weather.ShadowsEnabled);

	// A saved world keeps the link and the shadows.
	engine::core::ByteWriter saved;
	REQUIRE(store.Save(saved));
	Store loaded("atmosphere_test.cloud_source_loaded");
	engine::core::ByteReader reader(saved.Bytes());
	REQUIRE(loaded.Load(reader));
	const Environment reloaded = EnvironmentOf(loaded);
	CHECK(reloaded.CloudProvider == weather);
	CHECK(reloaded.CloudLayer.Cover == Approx(0.4f));
	CHECK_FALSE(reloaded.Weather.ShadowsEnabled);

	// Without the link, the weather draws itself again, as older worlds do.
	store.Set(cloud, engine::scene::CloudSource{});
	environment = EnvironmentOf(store);
	CHECK(environment.CloudProvider == weather);
	CHECK(environment.CloudLayer.Cover != Approx(0.4f));

	// With no weather to draw, the cloud keeps its own settings.
	store.Destroy(weather);
	environment = EnvironmentOf(store);
	CHECK(environment.HasClouds);
	CHECK_FALSE(environment.HasWeatherCompute);
	CHECK_FALSE(environment.Weather.Enabled);
	CHECK(environment.Weather.ShadowStrength == Approx(0.9f));
	CHECK_FALSE(environment.Weather.ShadowsEnabled);
}

TEST_CASE("a retired CloudShadows instance still sets its cloud's shadows", "[scene][atmosphere][weather]") {
	RegisterSceneClasses();
	const auto retiredClass = Classes::Find(Name("CloudShadows"));
	const auto described = Classes::Describe(retiredClass);
	CHECK_FALSE(described.StudioVisible);
	CHECK(described.Creatable);
	// The note names properties the cloud has.
	const auto cloudProperties = Classes::Describe(Classes::Find(Name("CloudCompute"))).Properties;
	size_t named = 0;
	for (const auto &property : cloudProperties)
		named += property.Name.Text().starts_with("Shadow") &&
				 described.Retired.find(property.Name.Text()) != std::string_view::npos;
	CHECK(named == 6);
	const std::string parentClass = GENERATE(std::string("CloudCompute"), std::string("WeatherCompute"));
	Store store("atmosphere_test.retired_shadows");
	const Entity cloud = store.CreateInstance(Classes::Find(Name(parentClass)), "Clouds");
	REQUIRE(store.SetParent(cloud, Lighting(store)));

	// As a script does it: made, written, put under the cloud, and written again.
	const Entity shadows = store.CreateInstance(retiredClass, "Shadows");
	const auto write = [&](const char *name, auto value) {
		REQUIRE(store.SetProperty(shadows, Name(name), &value, sizeof(value)));
	};
	write("Strength", 0.4f);
	engine::scene::FoldCloudShadows(store);
	CHECK(EnvironmentOf(store).Weather.ShadowStrength == Approx(0.7f));
	REQUIRE(store.SetParent(shadows, cloud));
	engine::scene::FoldCloudShadows(store);
	Environment environment = EnvironmentOf(store);
	CHECK(environment.Weather.ShadowStrength == Approx(0.4f));
	CHECK(environment.Weather.ShadowsEnabled);
	write("Enabled", false);
	write("DistanceMetres", 512.0f);
	engine::scene::FoldCloudShadows(store);
	environment = EnvironmentOf(store);
	CHECK_FALSE(environment.Weather.ShadowsEnabled);
	CHECK(environment.Weather.ShadowDistanceMetres == Approx(512.0f));
	CHECK(store.Has<engine::scene::CloudShadows>(cloud) == (parentClass == "CloudCompute"));

	// One that has not changed writes nothing.
	store.Observe<engine::scene::CloudShadows>();
	store.Observe<engine::scene::WeatherCompute>();
	const uint64_t settled = store.ComponentChangeVersion<engine::scene::CloudShadows>() +
							 store.ComponentChangeVersion<engine::scene::WeatherCompute>();
	engine::scene::FoldCloudShadows(store);
	CHECK(
		store.ComponentChangeVersion<engine::scene::CloudShadows>() +
			store.ComponentChangeVersion<engine::scene::WeatherCompute>() ==
		settled
	);
	// Nor does one that hangs under something else.
	REQUIRE(store.SetParent(shadows, Lighting(store)));
	CHECK_FALSE(engine::scene::FoldCloudShadows(store, shadows));
}

TEST_CASE("cloud shadows out of a file or off the wire are in range", "[scene][atmosphere][weather]") {
	RegisterSceneClasses();
	const float broken[]{
		std::numeric_limits<float>::quiet_NaN(),
		std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity()
	};
	const engine::scene::CloudShadows plain;
	const auto &type =
		engine::ecs::Components::Describe(engine::ecs::Components::Of<engine::scene::CloudShadows>());
	const auto crossed = [&](const engine::scene::CloudShadows &sent) {
		engine::core::ByteWriter bytes;
		type.Write(bytes, &sent, 1);
		std::vector<std::byte> row(bytes.Bytes().begin(), bytes.Bytes().end());
		// The bool is last, and any byte that is not zero means true.
		if (sent.Enabled) row.back() = std::byte{200};
		engine::core::ByteReader reader(row);
		engine::scene::CloudShadows read;
		type.Read(reader, &read, 1);
		CHECK_FALSE(reader.Failed());
		CHECK(reader.Remaining() == 0);
		uint8_t stored = 0;
		std::memcpy(&stored, &read.Enabled, 1);
		CHECK(stored == (sent.Enabled ? 1 : 0));
		return read;
	};
	engine::scene::CloudShadows good;
	good.Strength = 0.25f;
	good.DistanceMetres = 100.0f;
	good.Resolution = 512;
	good.Cascades = 3;
	good.UpdateSeconds = 0.5f;
	good.Enabled = false;
	CHECK(crossed(good) == good);

	for (const float value : broken) {
		engine::scene::CloudShadows bad;
		bad.Strength = bad.DistanceMetres = bad.UpdateSeconds = value;
		CHECK(crossed(bad) == plain);
	}
	engine::scene::CloudShadows wild;
	wild.Strength = wild.DistanceMetres = wild.UpdateSeconds = -3.0f;
	wild.Resolution = wild.Cascades = 0;
	engine::scene::CloudShadows read = crossed(wild);
	CHECK(read.Strength == 0.0f);
	CHECK(read.DistanceMetres == 0.0f);
	CHECK(read.UpdateSeconds == 0.01f);
	CHECK(read.Resolution == 32);
	CHECK(read.Cascades == 1);
	wild.Strength = wild.DistanceMetres = wild.UpdateSeconds = std::numeric_limits<float>::max();
	wild.Resolution = wild.Cascades = std::numeric_limits<uint32_t>::max();
	read = crossed(wild);
	CHECK(read.Strength == 1.0f);
	CHECK(read.DistanceMetres == 1048576.0f);
	CHECK(read.UpdateSeconds == 30.0f);
	CHECK(read.Resolution == 2048);
	CHECK(read.Cascades == 4);
}
