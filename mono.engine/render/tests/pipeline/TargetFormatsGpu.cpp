// Real-device proof that a precision setting changes what a frame is stored in,
// and that every pass still draws the same picture into it.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Highlights.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.targetformatsgpu")
TEST_DEPENDS("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.render.imageformats")

namespace {
	using namespace engine;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 192;
	constexpr uint32_t HEIGHT = 128;

	// A floor, three boxes, a pane to see through and two authored materials, lit by
	// a sun that casts shadows. `Draw` renders it through one pipeline document.
	// `AddEffects` turns on everything the passes over a finished image draw.
	struct FormatScene {
		FixtureDevice Fixture;
		// The last row is drawn only by `AddEffects`.
		std::array<scene::DrawInstance, 8> Rows;
		render::SceneTarget Target{WIDTH, HEIGHT};
		render::View View;
		render::OverlayImage Overlay;
		render::SceneLight Lamp;
		gui::HighlightStyle Style;
		// The green box.
		gui::HighlightSource Highlighted{{}, 3, 0, 0};

		FormatScene() {
			Fixture.Initialise();
			AddShaders();

			const auto box = [&](size_t row, core::Vector3 at, core::Vector3 half, core::Color3 tint) {
				Rows[row].Source = row + 1;
				Rows[row].Frame.Position = at;
				Rows[row].HalfExtent = half;
				Rows[row].Tint = tint;
			};
			box(0, {0, -1.5f, -7}, {8, .1f, 6}, {.6f, .6f, .6f});
			box(1, {-2.4f, -.6f, -7}, {.8f, .8f, .8f}, {.9f, .2f, .15f});
			box(2, {0, -.4f, -8}, {.7f, 1, .7f}, {.2f, .75f, .3f});
			box(3, {2.4f, -.7f, -6.5f}, {.7f, .7f, .7f}, {.25f, .35f, .9f});
			Rows[3].EmissiveStrength = .5f;
			box(4, {-.9f, -.4f, -4.5f}, {.6f, .7f, .05f}, {.9f, .8f, .2f});
			Rows[4].Transparency = .5f;
			box(5, {1.2f, -.9f, -5}, {.4f, .5f, .1f}, {1, 1, 1});
			Rows[5].Shader = core::Name("formats.surface");
			box(6, {-3.4f, .9f, -6}, {.5f, .5f, .1f}, {1, 1, 1});
			Rows[6].Shader = core::Name("formats.fragment");

			View.World = 2701;
			View.WorldName = core::Name("target-formats-world");
			View.Target = &Target;
			View.CameraFrame = core::CFrame::LookAt({0, .6f, 0}, {0, -.6f, -7});
			View.Camera.NearPlane = .1f;
			View.Camera.FarPlane = 64;
			View.Instances = std::span(Rows).first(7);
			View.OverrideLighting = true;
			View.Lighting.Direction = core::Vector3{.45f, -.8f, -.4f};
			View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
			View.Lighting.Ambient = {.2f, .22f, .26f};
			View.Lighting.OutdoorAmbient = View.Lighting.Ambient;
			Fixture.Render.SetLighting(View.Lighting);
		}

		void AddShaders() {
			render::ShaderCompiler compiler;
			const auto fragment = compiler.Compile(
				"#version 450\nlayout(location=0) out vec4 colour; void main(){colour=vec4(.1,.5,.8,1);}",
				render::ShaderStage::Fragment,
				"formats-fragment.frag"
			);
			INFO(fragment.Error);
			REQUIRE_FALSE(fragment.Failed);
			REQUIRE(Fixture.Render.AddShader(core::Name("formats.fragment"), fragment.SpirV));

			AddSurface("formats.surface", "o.Albedo = vec3(.8, .3, .6);");
		}

		void AddSurface(const char *name, const std::string &body) {
			const auto assembled = render::AssembleShader(
				name, "void Surface(SurfaceInput i, inout SurfaceOutput o) { " + body + " }\n", {}
			);
			INFO(assembled.Error);
			REQUIRE(assembled.Error.empty());
			render::ShaderCompiler compiler;
			const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, name);
			const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, name);
			INFO(forward.Error << gbuffer.Error);
			REQUIRE_FALSE(forward.Failed);
			REQUIRE_FALSE(gbuffer.Failed);
			REQUIRE(Fixture.Render.AddMaterialShader(core::Name(name), forward.SpirV, {}, gbuffer.SpirV, {}));
		}

		// The default frame with `settings`, which are lines of a document.
		void Install(std::string_view name, const std::string &settings) {
			std::string text = Write(graph::DefaultPbrDocument());
			text.insert(text.find("node \"output\""), settings);
			InstallText(name, std::move(text));
		}

		// Installs a document with a last node that keeps `composed-image` from being
		// reused.
		void InstallText(std::string_view name, std::string text) {
			const core::Name kind("target-formats-boundary");
			if (graph::NodeCatalogue::Find(kind) == nullptr) {
				graph::NodeKindSpec boundary;
				boundary.Kind = kind;
				boundary.Scope = graph::NodeScope::Frame;
				boundary.Queue = graph::ExecutionQueue::Cpu;
				boundary.Category = graph::NodeCategory::Output;
				boundary.Inputs.push_back(
					{.Name = core::Name("image"), .Kind = graph::ResourceKind::Texture}
				);
				REQUIRE(graph::RegisterNodeKind(std::move(boundary)));
			}
			REQUIRE(Fixture.Render.InstallNodeHandler(kind, [](const graph::RunContext &) { return true; }));

			text += "node \"boundary\" \"target-formats-boundary\" frame\n"
					"reads \"composed-image\" \"image\"\n";
			graph::PipelineDocument document;
			graph::PipelineDocumentError error;
			const auto read = graph::Read(text, document, error);
			INFO(error.Reason);
			REQUIRE(read == graph::PipelineDocumentStatus::Ok);
			const graph::PipelineSet library;
			const auto admission = Fixture.Render.SetPipelineDocument(core::Name(name), document, &library);
			INFO((admission ? std::string() : render::FormatPipelineFailure(*admission.Failure)));
			REQUIRE(admission);
		}

		void AddEffects() {
			const auto pass = [&](const char *name, const char *source) {
				const auto assembled = render::AssembleShader(name, source, {});
				INFO(assembled.Error);
				REQUIRE(assembled.Error.empty());
				render::ShaderCompiler compiler;
				const auto compiled =
					compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, name);
				INFO(compiled.Error);
				REQUIRE_FALSE(compiled.Failed);
				std::vector<core::Name> images;
				for (const auto &image : assembled.Images)
					images.emplace_back(image);
				REQUIRE(Fixture.Render.AddPassShader(core::Name(name), compiled.SpirV, {}, images));
			};
			pass("effects.mark", "vec4 Pass(PassInput i) { return vec4(step(i.UV.x, .25)); }");
			pass("effects.early", "vec4 Pass(PassInput i) { return vec4(.5, 0, 0, step(i.UV.y, .1)); }");
			// Reads the image the lighting stage drew, so both stages share it.
			pass(
				"effects.late",
				"#pragma image mark\n"
				"vec4 Pass(PassInput i) { return vec4(0, .4, .4, mark(i.UV).r * step(.9, i.UV.y)); }"
			);
			scene::WorldLighting &lighting = View.Lighting;
			lighting.Passes[0] = {
				.Shader = core::Name("effects.mark"), .Output = core::Name("mark"), .Composite = false
			};
			lighting.Passes[1] = {.Shader = core::Name("effects.early")};
			lighting.Passes[2] = {
				.Shader = core::Name("effects.late"), .Stage = scene::PassStage::Transparent
			};
			lighting.PassCount = 3;
			lighting.ScreenSpaceReflections = scene::ScreenSpaceReflectionsQuality::Half;
			lighting.HalfResolutionAmbientOcclusion = true;
			scene::VolumeState &fog = lighting.Volumes[0];
			fog.Frame.Position = {0, 0, -6};
			fog.HalfExtent = {4, 2, 4};
			fog.Density = .1f;
			fog.NoiseStrength = 0;
			fog.Enabled = true;
			lighting.VolumeCount = 1;
			Fixture.Render.SetLighting(lighting);
			AddSurface("effects.mirror", "o.Albedo = vec3(.9); o.Roughness = .05; o.Metalness = 1.0;");
			Rows[0].Shader = core::Name("effects.mirror");

			// A block under the lamp, so its shadow crosses the fog.
			Rows[7].Source = 8;
			Rows[7].Frame.Position = {-.9f, .2f, -3.5f};
			Rows[7].HalfExtent = {.15f, .15f, .15f};
			View.Instances = Rows;
			Lamp.Position = {-.9f, .8f, -2.5f};
			Lamp.Range = 12;
			Lamp.Colour = {6, 5, 4};
			Lamp.Shadows = true;
			View.Lights = std::span(&Lamp, 1);

			Style.FillColor = {1, .6f, 0};
			Style.FillOpacity = .5f;
			Style.OutlineOpacity = 1;
			View.Highlights = std::span(&Style, 1);
			View.HighlightSources = std::span(&Highlighted, 1);
		}

		CapturedImage Draw(std::string_view pipeline) {
			View.Pipeline = core::Name(pipeline);
			View.Damage.Scene = true;
			View.Damage.Objects = true;
			Fixture.Render.Render(std::span(&View, 1), Overlay, nullptr, false);
			CapturedImage image = CapturePresentationResource(
				Fixture.Render, core::Name("composed-image"), View.Slot, WIDTH, HEIGHT
			);
			// Nothing reads the alpha of a finished picture, and float11 has none to
			// hand on.
			for (uint32_t y = 0; y < HEIGHT; ++y)
				for (uint32_t x = 0; x < WIDTH; ++x)
					image.Bytes[y * image.RowStrideBytes + x * 4 + 3] = std::byte{255};
			return image;
		}

		// Draws with some effects changed, then puts the lighting back.
		CapturedImage DrawLit(std::string_view pipeline, const scene::WorldLighting &lighting) {
			View.Lighting = lighting;
			Fixture.Render.SetLighting(lighting);
			return Draw(pipeline);
		}

		const auto &Slot() {
			return render::RendererAccess::State(Fixture.Render)->PbrSlots[View.Slot];
		}
	};

	const std::string REDUCED = R"(set "precision" "float11" "deferred-lighting"
set "precision" "float11" "sky"
set "precision" "float11" "fog"
set "precision" "float11" "mirror-overlay"
set "precision" "float11" "transparent"
set "precision" "float11" "wormholes"
set "precision" "float11" "shader-lenses"
set "precision" "float11" "dof"
set "precision" "float11" "god-rays"
set "precision" "float11" "bloom"
set "precision.normal" "unorm16" "gbuffer"
set "precision.material" "unorm16" "gbuffer"
set "precision" "float16" "depth-linearise"
set "precision" "depth16" "shadow"
)";

	// Pixels whose colour differs at all.
	size_t Differing(const CapturedImage &left, const CapturedImage &right) {
		size_t count = 0;
		for (uint32_t y = 0; y < left.Height; ++y)
			for (uint32_t x = 0; x < left.Width; ++x) {
				const size_t at = y * left.RowStrideBytes + x * 4;
				count += std::memcmp(left.Bytes.data() + at, right.Bytes.data() + at, 4) != 0;
			}
		return count;
	}
}

TEST_CASE("a frame in other precisions matches the default one", "[render][gpu][precision][.]") {
	FormatScene scene;
	// Installing a document builds what its first frame draws with, and the
	// engine's own document needs nothing built.
	const auto created = [] {
		const auto counter =
			core::Metrics::Get(render::Describe(render::RenderCounter::PipelineTargetCreates));
		return counter ? counter->Value : 0.0;
	};
	double before = created();
	scene.Install("formats.default", "");
	CHECK(created() == before);
	scene.Install("formats.reduced", REDUCED);
	CHECK(created() > before);
	before = created();
	render::RenderCounterReader work(scene.Fixture.Render);
	(void)scene.Draw("formats.reduced");
	CHECK(work[render::RenderCounter::PipelineTargetCreates] == 0);
	CHECK(created() == before);

	scene.Install(
		"formats.wide",
		"set \"precision\" \"float32\" \"deferred-lighting\"\nset \"precision\" \"float32\" \"fog\"\n"
		"set \"precision\" \"float32\" \"transparent\"\nset \"precision\" \"float32\" \"dof\"\n"
		"set \"precision.normal\" \"float16\" \"gbuffer\"\nset \"precision\" \"unorm16\" \"ssao\"\n"
		"set \"precision\" \"unorm16\" \"ssao-upsample\"\n"
		"set \"precision\" \"float16\" \"tonemap\"\n"
	);

	scene.Install("formats.depth", "set \"precision.depth\" \"depth16\" \"gbuffer\"\n");

	for (const bool wireframe : {false, true}) {
		scene.Fixture.Render.SetWireframe(wireframe);
		const CapturedImage expected = scene.Draw("formats.default");
		const std::string suffix = wireframe ? "-wireframe" : "";

		const CapturedImage reduced = scene.Draw("formats.reduced");
		CHECK(scene.Slot().Lit.Format == SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT);
		CHECK(scene.Slot().Normal.Format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM);
		CHECK(scene.Slot().LinearDepth.Format == SDL_GPU_TEXTUREFORMAT_R16_FLOAT);
		CHECK(
			render::RendererAccess::State(scene.Fixture.Render)->ShadowFormat ==
			SDL_GPU_TEXTUREFORMAT_D16_UNORM
		);
		// Float11 keeps six bits of mantissa, about one part in a hundred, and the
		// display curve leaves that at most a few codes. An edge that a half float
		// distance moves by a texel is the rest.
		CheckImage(
			scene.Fixture.Render,
			"target-formats",
			"reduced" + suffix,
			REDUCED,
			expected.View(),
			reduced.View(),
			{.Absolute = 6.0 / 255,
			 .AllowedMismatchedPixels = WIDTH * HEIGHT / 200,
			 .MaximumRootMeanSquareError = 2.5 / 255}
		);

		const CapturedImage wide = scene.Draw("formats.wide");
		CHECK(scene.Slot().Lit.Format == SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT);
		CHECK(scene.Slot().Occlusion.Format == SDL_GPU_TEXTUREFORMAT_R16_UNORM);
		CheckImage(
			scene.Fixture.Render,
			"target-formats",
			"wide" + suffix,
			"float32 light",
			expected.View(),
			wide.View(),
			{.Absolute = 3.0 / 255,
			 .AllowedMismatchedPixels = WIDTH * HEIGHT / 200,
			 .MaximumRootMeanSquareError = 1.5 / 255}
		);

		// Sixteen bits resolve this scene to about a hundredth of a unit, so only
		// pixels where two surfaces meet can change owner.
		const CapturedImage depth = scene.Draw("formats.depth");
		CHECK(
			render::RendererAccess::State(scene.Fixture.Render)->SlotAt(scene.View.Slot).Depth.Format ==
			SDL_GPU_TEXTUREFORMAT_D16_UNORM
		);
		CheckImage(
			scene.Fixture.Render,
			"target-formats",
			"depth16" + suffix,
			"sixteen-bit scene depth",
			expected.View(),
			depth.View(),
			{.Absolute = 6.0 / 255,
			 .AllowedMismatchedPixels = WIDTH * HEIGHT / 100,
			 .MaximumRootMeanSquareError = 2.5 / 255}
		);
	}

	// Every pipeline these formats need exists by now.
	scene.Fixture.Render.SetWireframe(false);
	work.Reset();
	(void)scene.Draw("formats.reduced");
	(void)scene.Draw("formats.wide");
	(void)scene.Draw("formats.default");
	CHECK(work[render::RenderCounter::PipelineTargetCreates] == 0);
}

TEST_CASE(
	"a saved version 3 frame draws the default frame's picture, effect for effect",
	"[render][gpu][effects][.]"
) {
	FormatScene scene;
	scene.AddEffects();
	scene.Install("effects.default", "");

	std::ifstream input(
		engine::testing::SourceRoot() / "mono.engine/graph/tests/golden/DefaultFramesVersion3.pipelines"
	);
	const std::string saved{std::istreambuf_iterator<char>(input), {}};
	graph::PipelineSet frames;
	graph::PipelineDocumentError error;
	REQUIRE(graph::Read(saved, frames, error) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(frames.Find(core::Name("default")) != nullptr);
	scene.InstallText("effects.version3", Write(*frames.Find(core::Name("default"))));

	const CapturedImage full = scene.Draw("effects.default");
	CHECK(Differing(full, scene.Draw("effects.version3")) == 0);

	// Turning a node off takes away the effect it draws and nothing else, so the
	// picture is the one the world gives with that effect off.
	const scene::WorldLighting lit = scene.View.Lighting;
	const auto without = [&](const char *node) {
		const std::string name = std::string("effects.no-") + node;
		scene.Install(name, std::string("enable \"") + node + "\" no\n");
		CapturedImage image = scene.Draw(name);
		const size_t changed = Differing(full, image);
		INFO(node << " changes " << changed << " pixels");
		CHECK(changed > 100);
		return image;
	};

	scene::WorldLighting off = lit;
	off.ScreenSpaceReflections = scene::ScreenSpaceReflectionsQuality::Off;
	CHECK(Differing(without("screen-space-reflections"), scene.DrawLit("effects.default", off)) == 0);
	scene.DrawLit("effects.default", lit);

	off = lit;
	off.PassCount = 2;
	CHECK(Differing(without("transparent-passes"), scene.DrawLit("effects.default", off)) == 0);
	scene.DrawLit("effects.default", lit);

	const CapturedImage plain = without("highlights");
	scene.View.Highlights = {};
	scene.View.HighlightSources = {};
	CHECK(Differing(plain, scene.Draw("effects.default")) == 0);
	scene.View.Highlights = std::span(&scene.Style, 1);
	scene.View.HighlightSources = std::span(&scene.Highlighted, 1);

	// The late pass reads the image the lighting stage drew, so both go dark.
	off = lit;
	off.PassCount = 0;
	CHECK(Differing(without("lighting-passes"), scene.DrawLit("effects.default", off)) == 0);
	scene.DrawLit("effects.default", lit);

	// The fog reads the lamp's atlases; the opaque scene does not.
	(void)without("local-shadows");
}
