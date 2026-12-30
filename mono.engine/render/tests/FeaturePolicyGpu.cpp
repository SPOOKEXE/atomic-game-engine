// What a world and a camera refuse is not drawn. One scene shows all the features
// at once, and a frame that refuses one of them must be the frame of the same
// scene without the thing it is for.

#include "PictureScenes.hpp"
#include "StageFixture.hpp"
#include "foliage/FoliageShapes.hpp"

#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/content/RenderFeatures.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.featurepolicygpu")
TEST_DEPENDS("engine.examples.e2e.renderfeaturesdemo")

namespace {
	using namespace engine;
	using namespace engine::render;
	using scene::RenderFeature;

	constexpr uint32_t WIDTH = 240, HEIGHT = 160;
	const core::Name GRADE("policy.grade"), PASS("policy.pass"), LENS("policy.lens");

	struct Seen {
		std::vector<uint8_t> Pixels;
		FrameResult Frame;
		uint64_t Guard = 0;
		// Plants sorted for the camera and for the sun's maps.
		uint64_t Plants = 0;
		// The frames before it, for a pass whose picture is drawn once and kept.
		std::vector<FrameResult> Before;

		bool Ran(const char *node) const {
			const core::Name name(node);
			return Frame.Ran(name) ||
				   std::ranges::any_of(Before, [&](const FrameResult &frame) { return frame.Ran(name); });
		}
	};

	// The picture behind a token. Also writes `name`.ppm into the folder that
	// `ATOMIC_STAGE_SHOTS` names, for somebody to look at.
	std::vector<uint8_t> Await(Renderer &renderer, uint64_t token, const std::string &name) {
		REQUIRE(token != 0);
		for (int tries = 0; tries < 10000; ++tries) {
			if (auto taken = TakeSceneCapture(renderer, token)) {
				if (const char *folder = std::getenv("ATOMIC_STAGE_SHOTS")) {
					std::ofstream out(std::string(folder) + "/" + name + ".ppm", std::ios::binary);
					out << "P6\n" << WIDTH << " " << HEIGHT << "\n255\n";
					for (size_t at = 0; at + 3 < taken->Pixels.size(); at += 4)
						out.write(reinterpret_cast<const char *>(&taken->Pixels[at]), 3);
				}
				return std::move(taken->Pixels);
			}
			SDL_Delay(1);
		}
		FAIL("no picture");
		return {};
	}

	// Pixels a channel of which is more than `step` apart.
	size_t Apart(const Seen &first, const Seen &second, int step) {
		REQUIRE(first.Pixels.size() == second.Pixels.size());
		size_t count = 0;
		for (size_t at = 0; at + 3 < first.Pixels.size(); at += 4) {
			int most = 0;
			for (size_t channel = 0; channel < 3; ++channel)
				most = std::max(
					most, std::abs(int(first.Pixels[at + channel]) - int(second.Pixels[at + channel]))
				);
			count += most > step;
		}
		return count;
	}

	// A floor under broken cloud, a slab the sun throws a shadow of, a lamp over a box, a polished
	// plate before a red block, a mirror, a pane of thick glass, and every effect.
	class Everything {
	  public:
		test::Stage Stage{WIDTH, HEIGHT};
		// Frames drawn before the one that is looked at.
		int Settling = 2;

		explicit Everything(const std::string &pipeline = test::Raster())
			: Mirror(Stage.View.CameraFrame, {-4.0f, 0.2f, -10.0f}, 2.0f, 1.8f, 160, 144) {
			Stage.Use(pipeline);
			AddShaders();
			GrowPlant();
			const auto block = [&](core::Vector3 at, core::Vector3 half, core::Color3 colour) -> auto & {
				scene::DrawInstance row;
				row.Source = Stage.Rows.size() + 1;
				row.Frame.Position = at;
				row.HalfExtent = half;
				row.Tint = colour;
				row.SpecularFactor = 0.0f;
				return Stage.Rows.emplace_back(row);
			};
			block({0.0f, -2.5f, -7.0f}, {9.0f, 0.5f, 9.0f}, {0.6f, 0.6f, 0.6f});
			block({-2.6f, -1.0f, -6.0f}, {0.6f, 1.0f, 0.2f}, {0.7f, 0.6f, 0.3f});
			block({3.6f, -1.0f, -6.0f}, {0.5f, 0.2f, 0.5f}, {0.3f, 0.6f, 0.7f});
			block({0.4f, -1.0f, -8.5f}, {0.7f, 1.0f, 0.2f}, {0.9f, 0.1f, 0.1f});
			// Where the lamp shines back at the eye: smooth, so that it is a spot and not a haze,
			// and dark, so that the sky beside it does not drown it.
			scene::DrawInstance &sheet =
				block({1.7f, -1.98f, -2.9f}, {0.6f, 0.02f, 0.6f}, {0.06f, 0.06f, 0.06f});
			sheet.RoughnessMap = core::Name("stage.black");
			sheet.MetalnessMap = core::Name("stage.white");
			sheet.SpecularFactor = 1.0f;
			scene::DrawInstance &plate =
				block({0.4f, -1.98f, -6.5f}, {1.3f, 0.02f, 1.6f}, {0.95f, 0.95f, 0.95f});
			plate.RoughnessMap = core::Name("stage.black");
			plate.MetalnessMap = core::Name("stage.white");
			plate.SpecularFactor = 1.0f;
			scene::DrawInstance &lit = block({2.6f, 0.4f, -9.0f}, {0.4f, 0.4f, 0.4f}, {1.0f, 1.0f, 1.0f});
			lit.EmissiveTint = {1.0f, 0.7f, 0.3f};
			lit.EmissiveStrength = 6.0f;
			Glowing = Stage.Rows.size() - 1;
			// One face and not a box, whose far side a blend would show as well.
			scene::DrawInstance &glass = Stage.Add(
				{1.0f, -0.9f, -4.5f},
				glm::angleAxis(0.6f, glm::vec3(0, 1, 0)),
				{1.4f, 1.8f},
				{0.8f, 0.95f, 0.9f}
			);
			glass.TransmissionFactor = 0.9f;
			glass.IndexOfRefraction = 1.5f;
			glass.Thickness = 0.4f;
			Glass = Stage.Rows.size() - 1;
			Mirror.Part.Source = Stage.Rows.size() + 1;
			Stage.Rows.push_back(Mirror.Part);

			SceneLight lamp;
			lamp.Position = {3.6f, 0.4f, -6.0f};
			lamp.Range = 6.0f;
			lamp.Radius = 0.25f;
			lamp.Colour = {1.5f, 1.4f, 1.2f};
			Stage.Lights.push_back(lamp);
			// The sun stands behind the scene, so its rays reach the picture.
			auto &lighting = Stage.View.Lighting;
			lighting.Direction = core::Vector3{0.25f, -0.55f, 0.8f}.Unit();
			lighting.Direct = {1.1f, 1.0f, 0.9f};
			lighting.Ambient = lighting.OutdoorAmbient = {0.2f, 0.22f, 0.25f};
			lighting.EnvironmentState.HasClouds = true;
			lighting.EnvironmentState.CloudLayer.Cover = 0.7f;
			lighting.EnvironmentState.CloudLayer.Density = 0.9f;
		}

		// The settled frame.
		//
		// @param without What the scene is to lack, though nobody refuses it: nothing
		//                casts a shadow, nothing mirrors, glass does not bend, no effect.
		Seen
		Take(const std::string &name, uint32_t world, uint32_t camera, uint32_t asked, uint32_t without = 0) {
			INFO(name);
			const auto lacks = [&](RenderFeature feature) {
				return (without & scene::FeatureBit(feature)) != 0;
			};
			auto &view = Stage.View;
			auto &lighting = view.Lighting;
			Garden.GetMutable<scene::FoliageSpecies>(Tree)->CastShadow = !lacks(RenderFeature::Shadows);
			CollectFoliage(Garden, Plants);
			view.Foliage = Plants;
			lighting.RenderFeatures = {.Disable = world};
			view.Camera.RenderFeatures = {.Enable = asked, .Disable = camera};

			for (scene::DrawInstance &row : Stage.Rows)
				row.CastShadow = !lacks(RenderFeature::Shadows);
			Stage.Lights[0].Shadows = !lacks(RenderFeature::Shadows);
			lighting.EnvironmentState.Weather.ShadowsEnabled = !lacks(RenderFeature::Shadows);
			lighting.ScreenSpaceReflections = lacks(RenderFeature::Reflections)
												  ? scene::ScreenSpaceReflectionsQuality::Off
												  : scene::ScreenSpaceReflectionsQuality::Full;
			view.Surfaces = lacks(RenderFeature::Reflections)
								? std::span<const SurfaceView>{}
								: std::span<const SurfaceView>(&Mirror.Surface, 1);
			Stage.Rows[Glass].IndexOfRefraction = lacks(RenderFeature::Refraction) ? 1.0f : 1.5f;

			const bool effects = !lacks(RenderFeature::PostProcessing);
			lighting.BloomIntensity = effects ? 0.6f : 0.0f;
			lighting.DepthOfFieldIntensity = effects ? 1.0f : 0.0f;
			lighting.DepthOfFieldFocusDistance = 5.0f;
			lighting.DepthOfFieldFocusRange = 2.0f;
			lighting.DepthOfFieldRadius = 3.0f;
			lighting.GodRayIntensity = effects ? 0.4f : 0.0f;
			lighting.GodRayThreshold = 0.2f;
			lighting.Passes[0] = {.Shader = PASS};
			lighting.PassCount = effects ? 1 : 0;
			lighting.ShaderLenses[0] = {
				.Frame = core::CFrame(core::Vector3{-0.6f, 0.6f, -5.0f}),
				.Shader = LENS,
				.Radius = 1.0f,
				.Strength = 1.0f
			};
			lighting.ShaderLensCount = effects ? 1 : 0;
			auto &renderer = Stage.Fixture.Render;
			if (effects)
				REQUIRE(renderer.SetPostProcessShader(GRADE, Grade));
			else
				renderer.ClearPostProcessShader();

			Seen seen;
			// The first frame draws the mirror's own picture, which the next one shows.
			RenderCounterReader work(renderer);
			uint32_t mirrors = 0;
			for (int frame = 0; frame < Settling; ++frame)
				mirrors += seen.Before.emplace_back(Stage.Draw()).SurfacePasses;
			const uint64_t token = RequestSceneCapture(renderer, SceneCaptureRequest{.ViewSlot = view.Slot});
			seen.Frame = Stage.Draw();
			seen.Frame.SurfacePasses += mirrors;
			seen.Guard = work[RenderCounter::RefractionGuardPixels];
			seen.Plants = work[RenderCounter::FoliagePlantsTested];
			seen.Pixels = Await(renderer, token, name);
			return seen;
		}

		// Takes the glow away, which casters hide from the rest whatever a view refuses.
		// Adds a mirror of polished metal behind the box under the lamp, in which rays see the
		// shadows on the floor before it, and a sun no brighter than the lamp.
		void ShowBounces() {
			scene::DrawInstance wall = Stage.Rows.front();
			wall.Source = Stage.Rows.size() + 1;
			wall.Frame.Position = {3.6f, -0.9f, -7.6f};
			wall.HalfExtent = {1.4f, 1.1f, 0.05f};
			wall.Tint = {0.95f, 0.95f, 0.95f};
			wall.RoughnessMap = core::Name("stage.black");
			wall.MetalnessMap = core::Name("stage.white");
			wall.SpecularFactor = 1.0f;
			Stage.Rows.push_back(wall);
			Stage.Rows[Glowing].EmissiveStrength = 0.0f;
			Stage.View.Lighting.Direct = {0.4f, 0.4f, 0.4f};
			Stage.Lights[0].Colour = {4.0f, 4.0f, 4.0f};
		}

	  private:
		// A tree beside the slab, in a field of its own.
		void GrowPlant() {
			const core::Name mesh("policy.tree");
			REQUIRE(Stage.Fixture.Render.AddMesh(mesh, test::FoliageTreeShape(9).Mesh));
			scene::RegisterSceneClasses();
			const ecs::Entity field = Garden.CreateInstance(scene::FoliageFieldClass(), "Field");
			Garden.Set(field, scene::Transform{});
			Tree = Garden.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
			REQUIRE(Garden.SetParent(Tree, field));
			auto &look = *Garden.GetMutable<scene::FoliageSpecies>(Tree);
			look.Meshes[0] = mesh;
			look.ImpostorDistance = -1.0f;
			look.WindStrength = look.WindFlutter = 0.0f;
			REQUIRE(
				scene::AddFoliage(
					Garden,
					field,
					core::Name("Tree"),
					{scene::MakeFoliageInstance(
						core::CFrame(core::Vector3{-4.6f, -2.0f, -7.0f}), 0.5f, {0.3f, 0.6f, 0.2f}
					)}
				)
			);
		}

		// A pass that tints, a lens that shifts what is behind it, and a last step to
		// the screen with red and blue exchanged.
		void AddShaders() {
			ShaderCompiler compiler;
			const auto compile = [&](const std::string &source, const char *name) {
				auto compiled = compiler.Compile(source, ShaderStage::Fragment, name);
				INFO(compiled.Error);
				REQUIRE_FALSE(compiled.Failed);
				return compiled.SpirV;
			};
			const auto pass = AssembleShader(
				PASS.Text(), "vec4 Pass(PassInput i) { return vec4(0.0, 0.05, 0.0, 0.0); }", {}
			);
			REQUIRE(pass.Error.empty());
			auto &renderer = Stage.Fixture.Render;
			REQUIRE(renderer.AddPassShader(PASS, compile(pass.Forward, "policy.pass")));
			REQUIRE(renderer.AddLensShader(
				LENS,
				compile(
					R"glsl(#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 colour;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D depth;
void main() { colour = texture(scene, uv + vec2(0.05, 0.0)); }
)glsl",
					"policy.lens"
				)
			));
			Grade = compile(
				R"glsl(#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 colour;
layout(set = 2, binding = 0) uniform sampler2D scene;
void main() { colour = vec4(sqrt(texture(scene, uv).bgr), 1.0); }
)glsl",
				"policy.grade"
			);
		}

		test::MirrorScene Mirror;
		std::vector<uint32_t> Grade;
		ecs::Store Garden{"render.features.garden"};
		ecs::Entity Tree;
		std::vector<FoliageFieldView> Plants;
		size_t Glass = 0, Glowing = 0;
	};
}

TEST_CASE("a refused feature is not drawn, for a world and for a camera", "[render][gpu][features]") {
	Everything scene;
	const Seen all = scene.Take("all", 0, 0, 0);

	struct Kind {
		const char *Name;
		RenderFeature Feature;
		// Steps of 255 the pictures may be apart, for a blend in place of a copy.
		int Step;
		// The passes that must be there, and must not once refused.
		std::vector<const char *> Passes;
	};
	const std::array kinds{
		Kind{"shadows", RenderFeature::Shadows, 0, {"shadow", "weather-shadow-map"}},
		Kind{"reflections", RenderFeature::Reflections, 0, {"screen-space-reflections"}},
		Kind{"refraction", RenderFeature::Refraction, 1, {}},
		Kind{
			"post", RenderFeature::PostProcessing, 0, {"dof", "god-rays", "shader-lenses", "lighting-passes"}
		},
	};
	for (const Kind &kind : kinds) {
		const uint32_t bit = scene::FeatureBit(kind.Feature);
		const std::string name = kind.Name;
		INFO(name);
		const Seen without = scene.Take(name + "-without", 0, 0, 0, bit);
		// The thing shows at all.
		CHECK(Apart(all, without, 12) > 150);
		for (const char *pass : kind.Passes) {
			INFO(pass);
			CHECK(all.Ran(pass));
		}
		// The camera has the last word over the world. The refusals come after it, so whatever
		// they left undone would show what this frame drew.
		CHECK(Apart(scene.Take(name + "-asked", bit, 0, bit), all, 0) == 0);
		for (const bool camera : {false, true}) {
			INFO((camera ? "refused by the camera" : "refused by the world"));
			const Seen refused =
				scene.Take(name + (camera ? "-camera" : "-world"), camera ? 0 : bit, camera ? bit : 0, 0);
			CHECK(Apart(refused, without, kind.Step) == 0);
			for (const char *pass : kind.Passes) {
				INFO(pass);
				CHECK_FALSE(refused.Ran(pass));
			}
			const bool mirrors = kind.Feature != RenderFeature::Reflections;
			CHECK((refused.Frame.SurfaceInstances != 0) == mirrors);
			if (!mirrors) CHECK(refused.Frame.SurfacePasses == 0);
			CHECK((refused.Guard != 0) == (kind.Feature != RenderFeature::Refraction));
			// Nor are plants sorted for a map that nobody draws.
			if (kind.Feature == RenderFeature::Shadows) CHECK(refused.Plants < all.Plants);
		}
		// A refusal beats a request of the same object.
		CHECK(Apart(scene.Take(name + "-both", 0, bit, bit), without, kind.Step) == 0);
	}
	CHECK(all.Frame.SurfaceInstances != 0);
	CHECK(all.Guard != 0);

	// A lens too small to bend a pixel makes no pass of its own.
	auto &lighting = scene.Stage.View.Lighting;
	lighting.RenderFeatures = scene.Stage.View.Camera.RenderFeatures = {};
	lighting.ShaderLensCount = 1;
	for (const float radius : {1.0f, 0.0005f}) {
		INFO("lens of " << radius);
		lighting.ShaderLenses[0].Radius = radius;
		CHECK(scene.Stage.Draw().Ran(core::Name("shader-lenses")) == (radius == 1.0f));
	}
}

TEST_CASE("a view that refuses shadows does not take them from the next one", "[render][gpu][features]") {
	Everything scene;
	const uint32_t bit = scene::FeatureBit(RenderFeature::Shadows);
	const Seen shaded = scene.Take("batch-shaded", 0, 0, 0), plain = scene.Take("batch-plain", 0, bit, 0);
	auto &renderer = scene.Stage.Fixture.Render;
	for (const size_t first : {size_t(0), size_t(1)}) {
		INFO("the view " << (first == 0 ? "with" : "without") << " shadows is the first");
		std::array<View, 2> views{scene.Stage.View, scene.Stage.View};
		std::array<SceneTarget, 2> targets{scene.Stage.Target, scene.Stage.Target};
		for (size_t at = 0; at < 2; ++at) {
			views[at].Slot = at;
			views[at].Target = &targets[at];
			views[at].Damage.Scene = true;
			views[at].Camera.RenderFeatures = {.Disable = at == first ? 0 : bit};
		}
		std::array<uint64_t, 2> tokens{};
		OverlayImage overlay;
		for (int frame = 0; frame < 3; ++frame) {
			if (frame == 2)
				for (size_t at = 0; at < 2; ++at)
					tokens[at] = RequestSceneCapture(renderer, SceneCaptureRequest{.ViewSlot = at});
			REQUIRE(renderer.Render(views, overlay, nullptr, false).Submitted);
		}
		for (size_t at = 0; at < 2; ++at) {
			INFO("view " << at);
			Seen seen;
			seen.Pixels = Await(renderer, tokens[at], "batch-" + std::to_string(first) + std::to_string(at));
			CHECK(Apart(seen, at == first ? shaded : plain, 0) == 0);
		}
	}
}

// Rays answer with noise, so this looks at squares of the picture that a shadow darkens.
TEST_CASE("a refused shadow is not traced either", "[render][gpu][raytrace][features]") {
	const char *const preset = GENERATE("Ray Traced Quality", "Path Traced");
	INFO(preset);
	Everything scene(test::Preset(preset));
	scene.ShowBounces();
	scene.Stage.View.Lighting.EnvironmentState.HasClouds = false;
	scene.Settling = 4;
	const uint32_t bit = scene::FeatureBit(RenderFeature::Shadows);
	// Nothing over the scene that would spread a shadow's edge.
	const uint32_t bare = scene::FeatureBit(RenderFeature::PostProcessing);
	const std::string name = preset[0] == 'P' ? "paths" : "rays";
	const Seen all = scene.Take(name + "-all", 0, 0, 0, bare);
	// A slot of its own for each, as rays keep light from the frames before.
	++scene.Stage.View.Slot;
	const Seen without = scene.Take(name + "-without", 0, 0, 0, bare | bit);
	for (const bool camera : {false, true}) {
		++scene.Stage.View.Slot;
		const Seen refused =
			scene.Take(name + (camera ? "-camera" : "-world"), camera ? 0 : bit, camera ? bit : 0, 0, bare);
		constexpr uint32_t SIDE = 8;
		size_t squares = 0;
		for (uint32_t top = 0; top + SIDE <= HEIGHT; top += SIDE)
			for (uint32_t left = 0; left + SIDE <= WIDTH; left += SIDE) {
				uint32_t shaded = 0, still = 0;
				for (uint32_t pixel = 0; pixel < SIDE * SIDE; ++pixel) {
					const size_t at = 4 * ((top + pixel / SIDE) * WIDTH + left + pixel % SIDE) + 1;
					const int bright = without.Pixels[at];
					if (bright - int(all.Pixels[at]) < 24) continue;
					++shaded;
					still += bright - int(refused.Pixels[at]) > 12;
				}
				if (shaded < 12) continue;
				++squares;
				INFO((camera ? "camera" : "world") << " at " << left << ", " << top);
				INFO(still << " of " << shaded << " pixels still in shadow");
				CHECK(2 * still < shaded);
			}
		CHECK(squares > 20);
	}
}

TEST_CASE("the render features demo shows all three layers of its policy", "[render][gpu][features]") {
	const std::filesystem::path assets = core::Paths::Assets();
	core::Paths::SetAssetsOverride(core::Paths::Base().parent_path() / "assets");
	ecs::Store store("render.features.demo");
	ecs::Scheduler systems;
	script::RuntimeLimits limits;
	limits.Role = script::HostRole::OfBoth();
	std::string error;
	const bool loaded = examples::LoadScene(
		store, systems, examples::ExamplePath("RenderFeaturesDemo.luau"), error, nullptr, &limits
	);
	std::ifstream input(
		core::Paths::Assets() / "examples" / "RenderFeaturesDemo" / "RenderFeatures.pipeline",
		std::ios::binary
	);
	const std::string pipeline(std::istreambuf_iterator<char>(input), {});
	core::Paths::SetAssetsOverride(assets);
	INFO(error);
	REQUIRE(loaded);
	RegisterPresentationComponents();
	REQUIRE(scene::SyncRendered(store) > 0);
	REQUIRE(scene::AimSurfaceCameras(store) == 1);
	store.SetResource(DrawList{});
	CollectInstances(store);
	const auto *active = store.Resource<scene::ActiveCamera>();
	REQUIRE(active != nullptr);

	test::Stage stage(WIDTH, HEIGHT);
	stage.Use(pipeline);
	View &view = stage.View;
	view.CameraFrame = store.Get<scene::Transform>(active->Entity)->Frame;
	view.Camera = *store.Get<scene::Camera>(active->Entity);
	view.Lighting = scene::LightingOf(store);
	stage.Rows = store.Resource<DrawList>()->Instances;
	view.Instances = stage.Rows;
	WorldCameraFrame collected;
	CollectWorldCamera(store, view, {float(WIDTH), float(HEIGHT)}, collected);
	BindWorldCameraScene(collected, 0.0, view);
	stage.Lights = collected.Lights;

	const auto take = [&](const std::string &name) {
		Seen seen;
		for (int frame = 0; frame < 2; ++frame)
			stage.Draw();
		const uint64_t token = RequestSceneCapture(stage.Fixture.Render, SceneCaptureRequest{.ViewSlot = 0});
		seen.Frame = stage.Draw();
		seen.Pixels = Await(stage.Fixture.Render, token, name);
		return seen;
	};
	const Seen authored = take("demo");
	CHECK(authored.Frame.SurfaceInstances == 1);
	CHECK(authored.Frame.Ran(core::Name("demo-compute")));
	const auto parts = stage.Rows;
	for (scene::DrawInstance &row : stage.Rows)
		row.RenderFeatures.Disable = 0;
	CHECK(Apart(take("demo-lit-sphere"), authored, 12) > 20);
	stage.Rows = parts;
	view.Camera.RenderFeatures = {};
	const Seen unmirrored = take("demo-no-mirror");
	CHECK(unmirrored.Frame.SurfaceInstances == 0);
	CHECK(Apart(unmirrored, authored, 12) > 150);
	for (scene::DrawInstance &row : stage.Rows)
		row.RenderFeatures.Enable = 0;
	// The node still hands its image on, and no longer darkens the corners.
	CHECK(Apart(take("demo-no-compute"), unmirrored, 12) > 1000);
}
