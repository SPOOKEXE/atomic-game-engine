#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.raytrace-options")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using namespace engine::scene;

namespace {
	Entity Lighting(Store &store) {
		InstallServices(store);
		const Entity lighting = store.FindFirstRoot("Lighting");
		REQUIRE(lighting != NULL_ENTITY);
		return lighting;
	}

	Entity AddOptions(Store &store, Entity parent) {
		const Entity options = store.CreateInstance(Classes::Find(Name("RaytraceOptions")), "Rays");
		REQUIRE(options != NULL_ENTITY);
		REQUIRE(store.SetParent(options, parent));
		return options;
	}

	template <class Value> bool Write(Store &store, Entity options, const char *name, Value value) {
		return store.SetProperty(options, Name(name), &value, sizeof(value));
	}
}

TEST_CASE("rays are off until somebody asks, and the first options win", "[scene][raytrace-options]") {
	RegisterSceneClasses();
	Store store("raytrace-options.first");
	const Entity lighting = Lighting(store);
	CHECK_FALSE(RaytraceOptionsOf(store));
	CHECK(Classes::Describe(Classes::Find(Name("RaytraceOptions"))).Creatable);

	const Entity first = AddOptions(store, lighting), second = AddOptions(store, lighting);
	CHECK(*store.Get<RaytraceOptions>(first) == RaytraceOptions{});
	CHECK_FALSE(store.Get<RaytraceOptions>(first)->Enabled);
	CHECK_FALSE(RaytraceOptionsOf(store));

	// The second is behind one that is off, and that one still decides.
	REQUIRE(Write(store, second, "Enabled", true));
	REQUIRE(Write(store, second, "Bounces", int32_t(7)));
	CHECK_FALSE(RaytraceOptionsOf(store));
	REQUIRE(Write(store, first, "Enabled", true));
	REQUIRE(RaytraceOptionsOf(store));
	CHECK(RaytraceOptionsOf(store)->Bounces == 4);
	store.Destroy(first);
	REQUIRE(RaytraceOptionsOf(store));
	CHECK(RaytraceOptionsOf(store)->Bounces == 7);

	// A player's own frame goes first, and no choice gives the rays back.
	store.SetResource(LocalRenderingProfile{Name("Raster Upscaled")});
	CHECK_FALSE(RaytraceOptionsOf(store));
	store.SetResource(LocalRenderingProfile{});
	CHECK(RaytraceOptionsOf(store));

	// Anywhere else it is only stored.
	REQUIRE(store.SetParent(second, WorkspaceOf(store)));
	CHECK_FALSE(RaytraceOptionsOf(store));
}

TEST_CASE("every raytrace option is kept in its range", "[scene][raytrace-options]") {
	RegisterSceneClasses();
	Store store("raytrace-options.ranges");
	const Entity options = AddOptions(store, Lighting(store));
	const auto level = [&](const char *name, float RaytraceOptions::*member, float low, float high) {
		INFO(name);
		REQUIRE(Write(store, options, name, 1e9f));
		CHECK(store.Get<RaytraceOptions>(options)->*member == high);
		REQUIRE(Write(store, options, name, -1e9f));
		CHECK(store.Get<RaytraceOptions>(options)->*member == low);
		CHECK_FALSE(Write(store, options, name, std::numeric_limits<float>::quiet_NaN()));
		CHECK(store.Get<RaytraceOptions>(options)->*member == low);
	};
	const auto count = [&](const char *name, int32_t RaytraceOptions::*member, int32_t low, int32_t high) {
		INFO(name);
		REQUIRE(Write(store, options, name, std::numeric_limits<int32_t>::max()));
		CHECK(store.Get<RaytraceOptions>(options)->*member == high);
		REQUIRE(Write(store, options, name, std::numeric_limits<int32_t>::min()));
		CHECK(store.Get<RaytraceOptions>(options)->*member == low);
	};
	level("OcclusionDistance", &RaytraceOptions::OcclusionDistance, 0.01f, 1000.0f);
	level("ReflectionRoughness", &RaytraceOptions::ReflectionRoughness, 0.1f, 1.0f);
	level("SunSize", &RaytraceOptions::SunSize, 0.0f, 45.0f);
	level("MaxDistance", &RaytraceOptions::MaxDistance, 0.0f, 100'000.0f);
	level("RestDistance", &RaytraceOptions::RestDistance, 0.0f, 100'000.0f);
	level("Detail", &RaytraceOptions::Detail, 0.1f, 1000.0f);
	level("BrightestRay", &RaytraceOptions::BrightestRay, 0.1f, 65'000.0f);
	level("ResolutionScale", &RaytraceOptions::ResolutionScale, 0.25f, 1.0f);
	level("Sharpness", &RaytraceOptions::Sharpness, 0.0f, 1.0f);
	count("ShadowRays", &RaytraceOptions::ShadowRays, 1, 16);
	count("IndirectRays", &RaytraceOptions::IndirectRays, 1, 16);
	count("ReflectionRays", &RaytraceOptions::ReflectionRays, 1, 16);
	count("RefractionRays", &RaytraceOptions::RefractionRays, 1, 16);
	count("Bounces", &RaytraceOptions::Bounces, 1, 8);
	count("BounceSteps", &RaytraceOptions::BounceSteps, 0, 65'536);
	count("MaxTriangles", &RaytraceOptions::MaxTriangles, 65'536, 4'194'304);
	count("HistoryFrames", &RaytraceOptions::HistoryFrames, 1, 256);
	count("DenoisePasses", &RaytraceOptions::DenoisePasses, 1, 6);

	REQUIRE(Write(store, options, "Mode", Name("PathTraced")));
	REQUIRE(Write(store, options, "Upscaler", Name("FSR1")));
	for (const char *size : {"Shadows", "GlobalIllumination", "Reflections", "Refraction"}) {
		INFO(size);
		REQUIRE(Write(store, options, size, Name("Quarter")));
		CHECK_FALSE(Write(store, options, size, Name("Eighth")));
	}
	const RaytraceOptions *held = store.Get<RaytraceOptions>(options);
	CHECK(held->Mode == RaytraceMode::PathTraced);
	CHECK(held->Upscaler == RaytraceUpscaler::FSR1);
	CHECK(held->Shadows == RaytraceResolution::Quarter);
	CHECK(held->Refraction == RaytraceResolution::Quarter);

	// What a writer of the component left out of range is brought back where it is read.
	RaytraceOptions broken;
	broken.Enabled = true;
	broken.SunSize = std::numeric_limits<float>::infinity();
	broken.Bounces = 900;
	broken.Shadows = RaytraceResolution(200);
	store.Set(options, broken);
	REQUIRE(RaytraceOptionsOf(store));
	CHECK(RaytraceOptionsOf(store)->SunSize == RaytraceOptions{}.SunSize);
	CHECK(RaytraceOptionsOf(store)->Bounces == 8);
	CHECK(RaytraceOptionsOf(store)->Shadows == RaytraceResolution::Full);
}

TEST_CASE("raytrace options survive a snapshot and a clone", "[scene][raytrace-options]") {
	RegisterSceneClasses();
	Store source("raytrace-options.source");
	const Entity options = AddOptions(source, Lighting(source));
	RaytraceOptions wanted;
	wanted.Enabled = true;
	wanted.OcclusionOnly = true;
	wanted.LightCache = false;
	wanted.MaxTriangles = 200'000;
	wanted.Detail = 0.5f;
	wanted.Reflections = RaytraceResolution::Off;
	source.Set(options, wanted);
	const Entity copy = source.CloneInstance(options);
	REQUIRE(copy != NULL_ENTITY);
	CHECK(*source.Get<RaytraceOptions>(copy) == wanted);
	engine::core::ByteWriter writer;
	REQUIRE(source.Save(writer));
	Store restored("raytrace-options.restored");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	CHECK(RaytraceOptionsOf(restored) == wanted);
}

TEST_CASE("Lighting has the ray tracing settings as properties", "[scene][raytrace-options]") {
	RegisterSceneClasses();
	Store store("raytrace-options.lighting");
	const Entity lighting = Lighting(store);
	const auto profile = [&] {
		Name held;
		REQUIRE(store.GetProperty(lighting, Name("RaytraceProfile"), &held, sizeof(held)));
		return std::string(held.Text());
	};
	const auto bounces = [&] {
		int32_t held = 0;
		REQUIRE(store.GetProperty(lighting, Name("RaytraceBounces"), &held, sizeof(held)));
		return held;
	};

	// Nothing is stored until something is asked for, and what that would be can be read.
	CHECK(profile() == "Off");
	CHECK(bounces() == RaytraceOptions{}.Bounces);
	REQUIRE(Write(store, lighting, "RaytraceProfile", Name("Off")));
	REQUIRE(Write(store, lighting, "RaytraceBounces", RaytraceOptions{}.Bounces));
	CHECK_FALSE(store.Has<RaytraceOptions>(lighting));

	// Each profile fills in the settings and is known by them.
	for (const char *ready : {"Performance", "Balanced", "Quality", "PathTraced"}) {
		INFO(ready);
		REQUIRE(Write(store, lighting, "RaytraceProfile", Name(ready)));
		CHECK(profile() == ready);
		REQUIRE(RaytraceOptionsOf(store));
		CHECK(RaytraceOptionsOf(store) == *store.Get<RaytraceOptions>(lighting));
		CHECK(RaytraceOptionsOf(store)->Upscaler == RaytraceUpscaler::None);
	}
	CHECK(RaytraceOptionsOf(store)->Mode == RaytraceMode::PathTraced);
	CHECK_FALSE(Write(store, lighting, "RaytraceProfile", Name("Fast")));

	// One that differs makes it Custom, and putting it back names the profile again.
	REQUIRE(Write(store, lighting, "RaytraceProfile", Name("Performance")));
	REQUIRE(Write(store, lighting, "RaytraceBounces", int32_t(6)));
	CHECK(profile() == "Custom");
	CHECK(RaytraceOptionsOf(store)->Bounces == 6);
	REQUIRE(Write(store, lighting, "RaytraceBounces", int32_t(2)));
	CHECK(profile() == "Performance");

	// Off and Custom are a switch that keeps the settings.
	REQUIRE(Write(store, lighting, "RaytraceMaxDistance", 80.0f));
	REQUIRE(Write(store, lighting, "RaytraceProfile", Name("Off")));
	CHECK_FALSE(RaytraceOptionsOf(store));
	CHECK(profile() == "Off");
	REQUIRE(Write(store, lighting, "RaytraceProfile", Name("Custom")));
	REQUIRE(RaytraceOptionsOf(store));
	CHECK(RaytraceOptionsOf(store)->MaxDistance == 80.0f);
	CHECK(RaytraceOptionsOf(store)->Bounces == 2);

	// A player's own frame goes before them.
	store.SetResource(LocalRenderingProfile{Name("Raster Upscaled")});
	CHECK_FALSE(RaytraceOptionsOf(store));
}

TEST_CASE(
	"an old RaytraceOptions under Lighting is what its properties are about", "[scene][raytrace-options]"
) {
	RegisterSceneClasses();
	Store store("raytrace-options.child");
	const Entity lighting = Lighting(store);
	CHECK(RaytraceOptionsHolder(store, lighting) == lighting);
	REQUIRE(Write(store, lighting, "RaytraceProfile", Name("PathTraced")));
	const Entity rays = AddOptions(store, lighting);
	CHECK(RaytraceOptionsHolder(store, lighting) == rays);
	CHECK_FALSE(Classes::Describe(store.ClassOf(rays)).Retired.empty());

	// It goes first, even while it is off.
	CHECK_FALSE(RaytraceOptionsOf(store));
	REQUIRE(Write(store, rays, "Bounces", int32_t(7)));
	REQUIRE(Write(store, rays, "Enabled", true));
	int32_t bounces = 0;
	REQUIRE(store.GetProperty(lighting, Name("RaytraceBounces"), &bounces, sizeof(bounces)));
	CHECK(bounces == 7);
	// A write to Lighting is a write to it.
	REQUIRE(Write(store, lighting, "RaytraceReflections", Name("Half")));
	CHECK(store.Get<RaytraceOptions>(rays)->Reflections == RaytraceResolution::Half);
	CHECK(RaytraceOptionsOf(store) == *store.Get<RaytraceOptions>(rays));
	// With it gone, Lighting has what was its own.
	store.DestroyInstance(rays);
	REQUIRE(RaytraceOptionsOf(store));
	CHECK(RaytraceProfileOf(*RaytraceOptionsOf(store)) == RaytraceProfile::PathTraced);
}

TEST_CASE("a ray tracing setting shows while something reads it", "[scene][raytrace-options]") {
	RegisterSceneClasses();
	Store store("raytrace-options.applies");
	const Entity lighting = Lighting(store);
	std::vector<std::string> groups;
	const auto shown = [&] {
		std::vector<std::string> names;
		groups.clear();
		for (const auto &property : store.PropertiesOf(lighting)) {
			if (!property.Spelling.starts_with("Raytrace")) continue;
			if (property.Applies != nullptr && !property.Applies(store, lighting)) continue;
			CHECK_FALSE(property.Description.empty());
			names.emplace_back(property.Spelling);
			groups.emplace_back(property.PropertiesTag.Text());
		}
		return names;
	};
	const auto has = [](const std::vector<std::string> &names, const char *name) {
		return std::ranges::find(names, name) != names.end();
	};
	CHECK(shown() == std::vector<std::string>{"RaytraceProfile", "RaytraceEnabled"});

	REQUIRE(Write(store, lighting, "RaytraceProfile", Name("Quality")));
	const auto hybrid = shown();
	CHECK(hybrid.front() == "RaytraceProfile");
	// The common ones are together at the top.
	CHECK(std::ranges::is_partitioned(groups, [](const std::string &group) {
		return group == "Ray Tracing";
	}));
	for (const char *name :
		 {"RaytraceBounces", "RaytraceMaxDistance", "RaytraceShadowRays", "RaytraceUpscaler"})
		CHECK(has(hybrid, name));
	CHECK_FALSE(has(hybrid, "RaytraceSharpness"));
	CHECK_FALSE(has(hybrid, "RaytraceOcclusionDistance"));
	REQUIRE(Write(store, lighting, "RaytraceUpscaler", Name("FSR2")));
	REQUIRE(Write(store, lighting, "RaytraceOcclusionOnly", true));
	CHECK(has(shown(), "RaytraceSharpness"));
	CHECK(has(shown(), "RaytraceOcclusionDistance"));
	REQUIRE(Write(store, lighting, "RaytraceProfile", Name("PathTraced")));
	CHECK_FALSE(has(shown(), "RaytraceShadows"));
	CHECK(has(shown(), "RaytraceIndirectRays"));
}
