// Real-device proof that a precision setting changes what a frame is stored in,
// and that every pass still draws the same picture into it.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <span>
#include <string>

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
	struct FormatScene {
		FixtureDevice Fixture;
		std::array<scene::DrawInstance, 7> Rows;
		render::SceneTarget Target{WIDTH, HEIGHT};
		render::View View;
		render::OverlayImage Overlay;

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
			View.Instances = Rows;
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

			const auto assembled = render::AssembleShader(
				"formats.surface",
				"void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(.8, .3, .6); }\n",
				{}
			);
			INFO(assembled.Error);
			REQUIRE(assembled.Error.empty());
			const auto forward =
				compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, "formats.surface");
			const auto gbuffer =
				compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, "formats.surface");
			INFO(forward.Error << gbuffer.Error);
			REQUIRE_FALSE(forward.Failed);
			REQUIRE_FALSE(gbuffer.Failed);
			REQUIRE(Fixture.Render.AddMaterialShader(
				core::Name("formats.surface"), forward.SpirV, {}, gbuffer.SpirV, {}
			));
		}

		// Installs the default frame with `settings`, which are `set` lines, and a
		// last node that keeps `composed-image` from being reused.
		void Install(std::string_view name, const std::string &settings) {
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

			std::string text = Write(graph::DefaultPbrDocument());
			text.insert(text.find("node \"output\""), settings);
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
