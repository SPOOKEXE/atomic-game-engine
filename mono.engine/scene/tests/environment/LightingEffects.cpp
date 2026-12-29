#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

TEST_SUITE_ID("engine.scene.lighting-effects")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::AuroraEffect;
using engine::scene::BloomEffect;
using engine::scene::DepthOfFieldEffect;
using engine::scene::FogEffect;
using engine::scene::GodRaysEffect;
using engine::scene::LightingOf;
using engine::scene::StarsEffect;

namespace {
	Entity Lighting(Store &store) {
		engine::scene::InstallServices(store);
		const Entity lighting = store.FindFirstRoot("Lighting");
		REQUIRE(lighting != NULL_ENTITY);
		return lighting;
	}

	Entity Add(Store &store, const char *className, Entity parent) {
		const Entity effect = store.CreateInstance(Classes::Find(Name(className)), className);
		REQUIRE(effect != NULL_ENTITY);
		REQUIRE(store.SetParent(effect, parent));
		return effect;
	}

	void CheckValues(const BloomEffect *actual, const BloomEffect &expected) {
		REQUIRE(actual != nullptr);
		CHECK(actual->Intensity == expected.Intensity);
		CHECK(actual->Threshold == expected.Threshold);
		CHECK(actual->Radius == expected.Radius);
		CHECK(actual->Enabled == expected.Enabled);
	}

	void CheckValues(const DepthOfFieldEffect *actual, const DepthOfFieldEffect &expected) {
		REQUIRE(actual != nullptr);
		CHECK(actual->Intensity == expected.Intensity);
		CHECK(actual->FocusDistance == expected.FocusDistance);
		CHECK(actual->FocusRange == expected.FocusRange);
		CHECK(actual->Radius == expected.Radius);
		CHECK(actual->Enabled == expected.Enabled);
	}

	void CheckValues(const GodRaysEffect *actual, const GodRaysEffect &expected) {
		REQUIRE(actual != nullptr);
		CHECK(actual->Intensity == expected.Intensity);
		CHECK(actual->Threshold == expected.Threshold);
		CHECK(actual->Radius == expected.Radius);
		CHECK(actual->Enabled == expected.Enabled);
	}

	void CheckValues(const FogEffect *actual, const FogEffect &expected) {
		REQUIRE(actual != nullptr);
		CHECK(actual->Color == expected.Color);
		CHECK(actual->Start == expected.Start);
		CHECK(actual->End == expected.End);
		CHECK(actual->HazeDistance == expected.HazeDistance);
		CHECK(actual->Enabled == expected.Enabled);
	}
}

TEST_CASE(
	"effect children are creatable and Lighting has no old effect properties", "[scene][lighting-effects]"
) {
	engine::scene::RegisterSceneClasses();
	Store store("lighting-effects.classes");
	const Entity lighting = Lighting(store);
	for (const char *className : {"BloomEffect", "DepthOfFieldEffect", "GodRaysEffect", "FogEffect"}) {
		const auto klass = Classes::Find(Name(className));
		REQUIRE(klass.IsValid());
		CHECK(Classes::Describe(klass).Creatable);
		CHECK(Add(store, className, lighting) != NULL_ENTITY);
	}
	float value = 0.0f;
	CHECK_FALSE(store.GetProperty(lighting, Name("BloomIntensity"), &value, sizeof(value)));
	CHECK_FALSE(store.GetProperty(lighting, Name("FogStart"), &value, sizeof(value)));
}

TEST_CASE("effect property bounds and raw component writes resolve correctly", "[scene][lighting-effects]") {
	engine::scene::RegisterSceneClasses();
	Store store("lighting-effects.bounds");
	const Entity lighting = Lighting(store);
	const Entity bloom = Add(store, "BloomEffect", lighting);
	const Entity depth = Add(store, "DepthOfFieldEffect", lighting);
	const Entity rays = Add(store, "GodRaysEffect", lighting);
	const Entity fog = Add(store, "FogEffect", lighting);
	const float high = 1000000.0f;
	const float low = -2.0f;
	REQUIRE(store.SetProperty(bloom, Name("Intensity"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(bloom, Name("Threshold"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(bloom, Name("Radius"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(depth, Name("Intensity"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(depth, Name("FocusDistance"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(depth, Name("FocusRange"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(depth, Name("Radius"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(rays, Name("Intensity"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(rays, Name("Threshold"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(rays, Name("Radius"), &high, sizeof(high)));
	REQUIRE(store.SetProperty(fog, Name("Start"), &low, sizeof(low)));
	REQUIRE(store.SetProperty(fog, Name("End"), &low, sizeof(low)));
	CHECK(store.Get<BloomEffect>(bloom)->Intensity == 100.0f);
	CHECK(store.Get<BloomEffect>(bloom)->Threshold == 10000.0f);
	CHECK(store.Get<BloomEffect>(bloom)->Radius == 128.0f);
	CHECK(store.Get<DepthOfFieldEffect>(depth)->Intensity == 1.0f);
	CHECK(store.Get<DepthOfFieldEffect>(depth)->FocusDistance == 100000.0f);
	CHECK(store.Get<DepthOfFieldEffect>(depth)->FocusRange == 100000.0f);
	CHECK(store.Get<DepthOfFieldEffect>(depth)->Radius == 128.0f);
	CHECK(store.Get<GodRaysEffect>(rays)->Intensity == 100.0f);
	CHECK(store.Get<GodRaysEffect>(rays)->Threshold == 10000.0f);
	CHECK(store.Get<GodRaysEffect>(rays)->Radius == 512.0f);
	const auto bounded = LightingOf(store);
	CHECK(bounded.FogStart == 0.0f);
	CHECK(bounded.FogEnd > bounded.FogStart);

	store.GetMutable<BloomEffect>(bloom)->Intensity = -1.0f;
	store.GetMutable<DepthOfFieldEffect>(depth)->Intensity = 9.0f;
	store.GetMutable<GodRaysEffect>(rays)->Radius = -1.0f;
	store.GetMutable<FogEffect>(fog)->Start = 12.0f;
	const auto raw = LightingOf(store);
	CHECK(raw.BloomIntensity == 0.0f);
	CHECK(raw.DepthOfFieldIntensity == 1.0f);
	CHECK(raw.GodRayRadius == 0.0f);
	CHECK(raw.FogStart == 12.0f);
	CHECK(raw.FogEnd == std::nextafter(12.0f, std::numeric_limits<float>::max()));
	store.GetMutable<FogEffect>(fog)->Start = std::numeric_limits<float>::max();
	store.GetMutable<FogEffect>(fog)->End = std::numeric_limits<float>::quiet_NaN();
	const auto extreme = LightingOf(store);
	CHECK(extreme.FogStart == std::nextafter(std::numeric_limits<float>::max(), 0.0f));
	CHECK(extreme.FogEnd == std::numeric_limits<float>::max());
	CHECK(std::isfinite(extreme.FogStart));
	CHECK(std::isfinite(extreme.FogEnd));
	store.GetMutable<FogEffect>(fog)->Start = std::numeric_limits<float>::infinity();
	store.GetMutable<FogEffect>(fog)->End = -std::numeric_limits<float>::infinity();
	const auto infinite = LightingOf(store);
	CHECK(infinite.FogStart == extreme.FogStart);
	CHECK(infinite.FogEnd == extreme.FogEnd);
	CHECK(infinite.HazeDistance == 0.0f);
	REQUIRE(store.SetProperty(fog, Name("HazeDistance"), &low, sizeof(low)));
	CHECK(store.Get<FogEffect>(fog)->HazeDistance == 0.0f);
	const float haze = 26000.0f;
	REQUIRE(store.SetProperty(fog, Name("HazeDistance"), &haze, sizeof(haze)));
	CHECK(LightingOf(store).HazeDistance == haze);
	for (const float wrong : {-5.0f, std::numeric_limits<float>::quiet_NaN()}) {
		store.GetMutable<FogEffect>(fog)->HazeDistance = wrong;
		CHECK(LightingOf(store).HazeDistance == 0.0f);
	}
	store.GetMutable<FogEffect>(fog)->HazeDistance = std::numeric_limits<float>::infinity();
	CHECK(LightingOf(store).HazeDistance == engine::scene::MAXIMUM_HAZE_DISTANCE);
}

TEST_CASE("first descendant of each effect kind wins until moved or destroyed", "[scene][lighting-effects]") {
	engine::scene::RegisterSceneClasses();
	Store store("lighting-effects.selection");
	const Entity lighting = Lighting(store);
	const Entity outside = Add(store, "BloomEffect", store.FindFirstRoot("Workspace"));
	store.GetMutable<BloomEffect>(outside)->Intensity = 99.0f;
	const Entity first = Add(store, "BloomEffect", lighting);
	const Entity second = Add(store, "BloomEffect", lighting);
	store.GetMutable<BloomEffect>(first)->Intensity = 2.0f;
	store.GetMutable<BloomEffect>(second)->Intensity = 3.0f;
	CHECK(LightingOf(store).BloomIntensity == 2.0f);
	store.GetMutable<BloomEffect>(first)->Enabled = false;
	CHECK(LightingOf(store).BloomIntensity == 0.0f);
	REQUIRE(store.SetInstanceName(first, "Renamed"));
	CHECK(LightingOf(store).BloomIntensity == 0.0f);
	REQUIRE(store.SetParent(first, outside));
	CHECK(LightingOf(store).BloomIntensity == 3.0f);
	const Entity nested = Add(store, "GodRaysEffect", second);
	store.GetMutable<GodRaysEffect>(nested)->Intensity = 4.0f;
	CHECK(LightingOf(store).GodRayIntensity == 4.0f);
	store.Destroy(nested);
	CHECK(LightingOf(store).GodRayIntensity == 0.0f);
	store.Destroy(second);
	CHECK(LightingOf(store).BloomIntensity == 0.0f);
	REQUIRE(store.SetParent(first, lighting));
	CHECK(LightingOf(store).BloomIntensity == 0.0f);
	store.GetMutable<BloomEffect>(first)->Enabled = true;
	CHECK(LightingOf(store).BloomIntensity == 2.0f);
}

// Games keep template rigs under Lighting. A part or model there is storage,
// and an effect inside one is not read; a Folder is still walked through.
TEST_CASE("an effect inside a model under Lighting is storage", "[scene][lighting-effects]") {
	engine::scene::RegisterSceneClasses();
	Store store("lighting-effects.storage");
	const Entity lighting = Lighting(store);
	const Entity rig = Add(store, "Model", lighting);
	const Entity limb = Add(store, "Part", rig);
	store.GetMutable<BloomEffect>(Add(store, "BloomEffect", rig))->Intensity = 5.0f;
	store.GetMutable<GodRaysEffect>(Add(store, "GodRaysEffect", limb))->Intensity = 6.0f;
	CHECK(LightingOf(store).BloomIntensity == 0.0f);
	CHECK(LightingOf(store).GodRayIntensity == 0.0f);

	const Entity folder = Add(store, "Folder", lighting);
	store.GetMutable<BloomEffect>(Add(store, "BloomEffect", folder))->Intensity = 7.0f;
	CHECK(LightingOf(store).BloomIntensity == 7.0f);
}

TEST_CASE("disabled fog leaves a black background and a far no-fog range", "[scene][lighting-effects]") {
	engine::scene::RegisterSceneClasses();
	Store store("lighting-effects.fog");
	const Entity lighting = Lighting(store);
	const auto blank = LightingOf(store);
	CHECK(blank.FogColor == engine::core::Color3{});
	CHECK(blank.FogStart >= 1000000000.0f);
	const Entity first = Add(store, "FogEffect", lighting);
	const Entity second = Add(store, "FogEffect", lighting);
	store.GetMutable<FogEffect>(first)->Enabled = false;
	store.GetMutable<FogEffect>(second)->Start = 10.0f;
	CHECK(LightingOf(store).FogStart == blank.FogStart);
	store.Destroy(first);
	CHECK(LightingOf(store).FogStart == 10.0f);
}

TEST_CASE("effect children survive a store snapshot and a subtree clone", "[scene][lighting-effects]") {
	engine::scene::RegisterSceneClasses();
	Store source("lighting-effects.snapshot");
	const Entity lighting = Lighting(source);
	const Entity bloom = Add(source, "BloomEffect", lighting);
	const Entity depth = Add(source, "DepthOfFieldEffect", lighting);
	const Entity rays = Add(source, "GodRaysEffect", lighting);
	const Entity fog = Add(source, "FogEffect", lighting);
	BloomEffect bloomValues;
	bloomValues.Intensity = 2.5f;
	bloomValues.Threshold = 0.75f;
	bloomValues.Radius = 11.0f;
	DepthOfFieldEffect depthValues;
	depthValues.Intensity = 0.6f;
	depthValues.FocusDistance = 31.0f;
	depthValues.FocusRange = 3.0f;
	depthValues.Radius = 9.0f;
	GodRaysEffect raysValues;
	raysValues.Intensity = 4.0f;
	raysValues.Threshold = 0.4f;
	raysValues.Radius = 65.0f;
	raysValues.Enabled = false;
	FogEffect fogValues;
	fogValues.Color = {0.2f, 0.3f, 0.4f};
	fogValues.Start = 18.0f;
	fogValues.End = 82.0f;
	fogValues.HazeDistance = 4500.0f;
	source.Set(bloom, bloomValues);
	source.Set(depth, depthValues);
	source.Set(rays, raysValues);
	source.Set(fog, fogValues);
	const Entity bloomCopy = source.CloneInstance(bloom);
	const Entity depthCopy = source.CloneInstance(depth);
	const Entity raysCopy = source.CloneInstance(rays);
	const Entity fogCopy = source.CloneInstance(fog);
	REQUIRE(bloomCopy != NULL_ENTITY);
	REQUIRE(depthCopy != NULL_ENTITY);
	REQUIRE(raysCopy != NULL_ENTITY);
	REQUIRE(fogCopy != NULL_ENTITY);
	CheckValues(source.Get<BloomEffect>(bloomCopy), bloomValues);
	CheckValues(source.Get<DepthOfFieldEffect>(depthCopy), depthValues);
	CheckValues(source.Get<GodRaysEffect>(raysCopy), raysValues);
	CheckValues(source.Get<FogEffect>(fogCopy), fogValues);
	CHECK(LightingOf(source).BloomIntensity == 2.5f);
	CHECK(LightingOf(source).GodRayIntensity == 0.0f);
	engine::core::ByteWriter writer;
	REQUIRE(source.Save(writer));
	Store restored("lighting-effects.restored");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	CheckValues(restored.Get<BloomEffect>(bloom), bloomValues);
	CheckValues(restored.Get<DepthOfFieldEffect>(depth), depthValues);
	CheckValues(restored.Get<GodRaysEffect>(rays), raysValues);
	CheckValues(restored.Get<FogEffect>(fog), fogValues);
	CHECK(LightingOf(restored).BloomIntensity == 2.5f);
	CHECK(LightingOf(restored).DepthOfFieldFocusDistance == 31.0f);
	CHECK(LightingOf(restored).GodRayIntensity == 0.0f);
	CHECK(LightingOf(restored).FogStart == 18.0f);
	CHECK(LightingOf(restored).HazeDistance == 4500.0f);
}

// Worlds were saved before a fog had haze: five numbers, whether it applies, and three
// bytes of zero.
TEST_CASE(
	"a fog saved before haze loads, and one without haze is saved the same", "[scene][lighting-effects]"
) {
	engine::scene::RegisterSceneClasses();
	const auto &type = engine::ecs::Components::Describe(engine::ecs::Components::Of<FogEffect>());
	engine::core::ByteWriter old;
	for (const float value : {0.2f, 0.3f, 0.4f, 18.0f, 82.0f})
		old.WriteFloat(value);
	old.WriteUInt8(1);
	for (int zero = 0; zero < 3; ++zero)
		old.WriteUInt8(0);
	std::array<FogEffect, 2> read;
	read[0].HazeDistance = 7.0f;
	engine::core::ByteReader reader(old.Bytes());
	type.Read(reader, read.data(), 1);
	CHECK_FALSE(reader.Failed());
	CHECK(reader.Remaining() == 0);
	CheckValues(&read[0], FogEffect{.Color = {0.2f, 0.3f, 0.4f}, .Start = 18.0f, .End = 82.0f});
	engine::core::ByteWriter again;
	type.Write(again, read.data(), 1);
	CHECK(std::ranges::equal(again.Bytes(), old.Bytes()));

	// One with haze and one without in a row.
	std::array<FogEffect, 2> rows{read[0], read[0]};
	rows[0].HazeDistance = 900.0f;
	rows[0].Enabled = false;
	engine::core::ByteWriter both;
	type.Write(both, rows.data(), rows.size());
	engine::core::ByteReader back(both.Bytes());
	type.Read(back, read.data(), read.size());
	CHECK_FALSE(back.Failed());
	CheckValues(&read[0], rows[0]);
	CheckValues(&read[1], rows[1]);
}

TEST_CASE("stars effect defaults, property clamps and resolution", "[scene][lighting-effects]") {
	engine::scene::RegisterSceneClasses();
	Store store("lighting-effects.stars");
	const Entity lighting = Lighting(store);
	CHECK_FALSE(LightingOf(store).Stars.Enabled);

	const Entity stars = Add(store, "StarsEffect", lighting);
	const StarsEffect defaults;
	const StarsEffect *authored = store.Get<StarsEffect>(stars);
	REQUIRE(authored != nullptr);
	CHECK(authored->Enabled);
	CHECK(authored->Density == defaults.Density);
	CHECK(authored->Size == 1.5f);
	CHECK(authored->Seed == 1u);
	const auto resolved = LightingOf(store).Stars;
	CHECK(resolved.Enabled);
	CHECK(resolved.Density == 0.35f);
	CHECK(resolved.Brightness == 2.0f);

	const float high = 1000.0f;
	const float low = -1.0f;
	for (const char *name : {"Density", "Size", "Brightness", "ColorVariation", "Twinkle", "HorizonFade"})
		REQUIRE(store.SetProperty(stars, Name(name), &high, sizeof(high)));
	CHECK(authored->Density == 1.0f);
	CHECK(authored->Size == 8.0f);
	CHECK(authored->Brightness == 20.0f);
	CHECK(authored->ColorVariation == 1.0f);
	CHECK(authored->Twinkle == 1.0f);
	CHECK(authored->HorizonFade == 0.5f);
	REQUIRE(store.SetProperty(stars, Name("Size"), &low, sizeof(low)));
	CHECK(authored->Size == 0.5f);

	// Raw component writes bypass the property clamps and are clamped on resolution.
	store.GetMutable<StarsEffect>(stars)->Size = 100.0f;
	store.GetMutable<StarsEffect>(stars)->Twinkle = std::numeric_limits<float>::quiet_NaN();
	CHECK(LightingOf(store).Stars.Size == 8.0f);
	CHECK(LightingOf(store).Stars.Twinkle == 0.0f);
	store.GetMutable<StarsEffect>(stars)->Density = 0.0f;
	CHECK_FALSE(LightingOf(store).Stars.Enabled);
	store.GetMutable<StarsEffect>(stars)->Density = 0.5f;

	// The first provider wins even when disabled, like every other Lighting effect.
	const Entity second = Add(store, "StarsEffect", lighting);
	store.GetMutable<StarsEffect>(second)->Seed = 9;
	CHECK(LightingOf(store).Stars.Seed == 1u);
	store.GetMutable<StarsEffect>(stars)->Enabled = false;
	CHECK_FALSE(LightingOf(store).Stars.Enabled);
	store.Destroy(stars);
	CHECK(LightingOf(store).Stars.Seed == 9u);
}

TEST_CASE("an aurora is resolved within its ranges and survives a snapshot", "[scene][lighting-effects]") {
	engine::scene::RegisterSceneClasses();
	Store store("lighting-effects.aurora");
	const Entity lighting = Lighting(store);
	CHECK_FALSE(LightingOf(store).Aurora.Enabled);
	const Entity first = Add(store, "AuroraEffect", lighting);
	const Entity second = Add(store, "AuroraEffect", lighting);
	AuroraEffect values;
	values.Brightness = 3.0f;
	values.Cover = 0.8f;
	values.Speed = 2.0f;
	values.Color = {0.2f, 0.9f, 0.5f};
	values.CrownColor = {0.9f, 0.1f, 0.3f};
	values.Seed = 12;
	store.Set(first, values);

	engine::core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	Store restored("lighting-effects.aurora-restored");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	const auto shown = LightingOf(restored).Aurora;
	CHECK(shown.Enabled);
	CHECK(shown.Brightness == 3.0f);
	CHECK(shown.Cover == 0.8f);
	CHECK(shown.Speed == 2.0f);
	CHECK(shown.Color == values.Color);
	CHECK(shown.CrownColor == values.CrownColor);
	CHECK(shown.Seed == 12u);

	// Raw writes go past the properties' ranges, and what is drawn does not.
	const float high = 1000.0f;
	REQUIRE(store.SetProperty(first, Name("Cover"), &high, sizeof(high)));
	CHECK(store.Get<AuroraEffect>(first)->Cover == 1.0f);
	store.GetMutable<AuroraEffect>(first)->Brightness = high;
	store.GetMutable<AuroraEffect>(first)->Speed = std::numeric_limits<float>::quiet_NaN();
	CHECK(LightingOf(store).Aurora.Brightness == 20.0f);
	CHECK(LightingOf(store).Aurora.Speed == 0.0f);
	store.GetMutable<AuroraEffect>(first)->Cover = 0.0f;
	CHECK_FALSE(LightingOf(store).Aurora.Enabled);

	// The first one counts, also when it is off.
	store.GetMutable<AuroraEffect>(first)->Cover = 0.5f;
	store.GetMutable<AuroraEffect>(first)->Enabled = false;
	CHECK_FALSE(LightingOf(store).Aurora.Enabled);
	store.Destroy(first);
	CHECK(LightingOf(store).Aurora.Enabled);
	CHECK(store.Alive(second));
}

TEST_CASE("stars effect survives a store snapshot", "[scene][lighting-effects]") {
	engine::scene::RegisterSceneClasses();
	Store source("lighting-effects.stars-snapshot");
	const Entity stars = Add(source, "StarsEffect", Lighting(source));
	StarsEffect values;
	values.Density = 0.6f;
	values.Size = 3.0f;
	values.Brightness = 7.0f;
	values.Color = {1.0f, 0.5f, 0.25f};
	values.ColorVariation = 0.9f;
	values.Twinkle = 0.4f;
	values.HorizonFade = 0.2f;
	values.Seed = 77;
	source.Set(stars, values);
	engine::core::ByteWriter writer;
	REQUIRE(source.Save(writer));
	Store restored("lighting-effects.stars-restored");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	const StarsEffect *loaded = restored.Get<StarsEffect>(stars);
	REQUIRE(loaded != nullptr);
	CHECK(loaded->Density == 0.6f);
	CHECK(loaded->Size == 3.0f);
	CHECK(loaded->Brightness == 7.0f);
	CHECK(loaded->Color == values.Color);
	CHECK(loaded->ColorVariation == 0.9f);
	CHECK(loaded->Twinkle == 0.4f);
	CHECK(loaded->HorizonFade == 0.2f);
	CHECK(loaded->Seed == 77u);
	CHECK(loaded->Enabled);
}

TEST_CASE("a SkyboxCompute saved with a star density still loads", "[scene][lighting-effects]") {
	engine::scene::RegisterSceneClasses();
	using engine::scene::SkyboxCompute;
	const auto &type = engine::ecs::Components::Describe(engine::ecs::Components::Of<SkyboxCompute>());
	REQUIRE(type.Read != nullptr);

	// The layout written before stars moved out: the density float sits between
	// the ground colour and the sun size, and its slot is still on the wire.
	engine::core::ByteWriter writer;
	for (const float channel : {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f})
		writer.WriteFloat(channel);
	writer.WriteFloat(0.35f);
	writer.WriteFloat(0.05f);
	writer.WriteUInt32(41);
	writer.WriteName(Name("Night"));
	writer.WriteBool(false);
	SkyboxCompute sky;
	engine::core::ByteReader reader(writer.Bytes());
	type.Read(reader, &sky, 1);
	REQUIRE_FALSE(reader.Failed());
	CHECK(reader.AtEnd());
	CHECK(sky.Ground.B == 0.9f);
	CHECK(sky.SunSize == 0.05f);
	CHECK(sky.Seed == 41u);
	CHECK(sky.Shader == engine::scene::SkyboxComputeShader::Night);
	CHECK_FALSE(sky.Enabled);

	engine::core::ByteWriter rewritten;
	type.Write(rewritten, &sky, 1);
	CHECK(rewritten.Size() == writer.Size());
}
