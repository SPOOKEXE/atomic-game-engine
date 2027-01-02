#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>

TEST_SUITE_ID("engine.scene.upscale-options")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::scene;

namespace {
	template <class Value> bool Write(Store &store, Entity lighting, const char *name, Value value) {
		return store.SetProperty(lighting, Name(name), &value, sizeof(value));
	}
	template <class Value> Value Read(const Store &store, Entity lighting, const char *name) {
		Value value{};
		REQUIRE(store.GetProperty(lighting, Name(name), &value, sizeof(value)));
		return value;
	}
}

TEST_CASE("every upscaler names the sizes it takes and gets one of them", "[scene][upscale-options]") {
	for (const Upscaler upscaler : Upscalers()) {
		INFO(NameOf(upscaler));
		CHECK(UpscalerNamed(NameOf(upscaler)) == upscaler);
		const auto sizes = RenderScalesOf(upscaler);
		CHECK(sizes.empty() == (upscaler == Upscaler::Default));
		for (size_t index = 1; index < sizes.size(); index++)
			CHECK(sizes[index] < sizes[index - 1]);
		for (const float size : sizes) {
			CHECK(FittedRenderScale(upscaler, size) == size);
			// What a settings file keeps comes back as the same size.
			CHECK(FittedRenderScale(upscaler, *ParseRenderScale(RenderScaleText(size))) == size);
		}
	}
	CHECK(UpscalerNamed("fsr2") == Upscaler::FSR2);
	CHECK_FALSE(UpscalerNamed("xess"));

	CHECK(FittedRenderScale(Upscaler::Neural, 1.0f) == 0.5f);
	CHECK(FittedRenderScale(Upscaler::FSR1, 1.0f) == Approx(1.0f / 1.3f));
	CHECK(FittedRenderScale(Upscaler::FSR2, 0.0f) == Approx(2.0f / 3.0f));
	// DLSS has a third, and nothing from there to a half.
	CHECK(FittedRenderScale(Upscaler::DLSS, 0.4f) == Approx(1.0f / 3.0f));
	CHECK(FittedRenderScale(Upscaler::None, 0.5f) == 1.0f);
}

TEST_CASE(
	"sizes and targets are read as they are written and refused otherwise", "[scene][upscale-options]"
) {
	CHECK(ParseRenderScale("auto") == 0.0f);
	CHECK(*ParseRenderScale("67%") == Approx(0.67f));
	CHECK(*ParseRenderScale("0.5") == 0.5f);
	for (const char *wrong : {"", "%", "10%", "200%", "50 %", "0", "nan", "half"}) {
		INFO(wrong);
		CHECK_FALSE(ParseRenderScale(wrong));
	}
	for (const int32_t lines : UpscaleTargets())
		CHECK(ParseUpscaleTarget(UpscaleTargetText(lines)) == lines);
	CHECK(ParseUpscaleTarget("1440") == 1440);
	for (const char *wrong : {"", "p", "900p", "-720", "1440px"}) {
		INFO(wrong);
		CHECK_FALSE(ParseUpscaleTarget(wrong));
	}
}

TEST_CASE(
	"typed upscaling sets what it names and says what is wrong with the rest", "[scene][upscale-options]"
) {
	UpscaleOptions options;
	options.Sharpness = 0.7f;
	CHECK(ApplyUpscaleWords(options, {}).empty());
	CHECK(ApplyUpscaleWords(options, {.Upscaler = "fsr2", .RenderScale = "50%", .Target = "1440p"}).empty());
	CHECK(options.Method == Upscaler::FSR2);
	CHECK(options.RenderScale == 0.5f);
	CHECK(options.TargetLines == 1440);
	CHECK(options.Sharpness == 0.7f);

	const UpscaleOptions before = options;
	const std::string wrong = ApplyUpscaleWords(options, {"xess", "5%", "900", "2"});
	CHECK(options == before);
	for (const char *said : {"'xess'", "Neural, DLSS", "'5%'", "25% to 100%", "'900'", "2160p", "'2'"}) {
		INFO(said);
		CHECK(wrong.find(said) != std::string::npos);
	}
	CHECK(ApplyUpscaleWords(options, {.Target = "window", .Sharpness = "0.5"}).empty());
	CHECK(options.TargetLines == 0);
	CHECK(options.Sharpness == 0.5f);
}

TEST_CASE("Lighting holds the upscaling of a world, in range and in its save", "[scene][upscale-options]") {
	RegisterSceneClasses();
	Store store("upscale-options.world");
	InstallServices(store);
	const Entity lighting = store.FindFirstRoot("Lighting");
	CHECK_FALSE(UpscaleOptionsOf(store));
	CHECK(Read<Name>(store, lighting, "Upscaler") == Name("Default"));
	// A value that is the default anyway leaves the row as it was.
	REQUIRE(Write(store, lighting, "Upscaler", Name("Default")));
	CHECK_FALSE(store.Has<UpscaleOptions>(lighting));

	// Sizes without an upscaler wait for one.
	REQUIRE(Write(store, lighting, "UpscaleRenderScale", 0.5f));
	REQUIRE(Write(store, lighting, "UpscaleTargetLines", int32_t(1500)));
	CHECK_FALSE(UpscaleOptionsOf(store));
	REQUIRE(Write(store, lighting, "Upscaler", Name("FSR2")));
	REQUIRE(UpscaleOptionsOf(store));
	CHECK(UpscaleOptionsOf(store)->Method == Upscaler::FSR2);
	CHECK(UpscaleOptionsOf(store)->RenderScale == 0.5f);
	CHECK(UpscaleOptionsOf(store)->TargetLines == 1440);

	CHECK_FALSE(Write(store, lighting, "Upscaler", Name("XeSS")));
	CHECK_FALSE(Write(store, lighting, "UpscaleSharpness", std::numeric_limits<float>::quiet_NaN()));
	REQUIRE(Write(store, lighting, "UpscaleSharpness", 9.0f));
	CHECK(Read<float>(store, lighting, "UpscaleSharpness") == 1.0f);
	REQUIRE(Write(store, lighting, "UpscaleRenderScale", 0.01f));
	CHECK(Read<float>(store, lighting, "UpscaleRenderScale") == 0.25f);
	CHECK(FittedUpscaleOptions(*UpscaleOptionsOf(store)).RenderScale == Approx(1.0f / 3.0f));

	engine::core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	Store loaded("upscale-options.loaded");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(loaded.Load(reader));
	CHECK(UpscaleOptionsOf(loaded) == UpscaleOptionsOf(store));

	// A row out of a file from elsewhere is brought into range where it is used.
	UpscaleOptions wild;
	wild.Method = static_cast<Upscaler>(200);
	wild.RenderScale = -3.0f;
	wild.TargetLines = std::numeric_limits<int32_t>::max();
	wild.Reserved[1] = 7;
	const UpscaleOptions tamed = ClampedUpscaleOptions(wild);
	CHECK(tamed.Method == Upscaler::Default);
	CHECK(tamed.RenderScale == 0.0f);
	CHECK(tamed.TargetLines == 2160);
	CHECK(tamed.Reserved[1] == 0);
}
