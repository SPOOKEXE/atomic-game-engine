// Real-device proof of the layers of a frame and of a camera's tags: what a hidden
// layer takes out of the picture, what an effect put in one changes, and that an
// instance a camera leaves out still casts its shadow.

#include "../RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/SubgraphAssets.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <functional>
#include <span>
#include <string>

TEST_SUITE_ID("engine.render.framelayersgpu")
TEST_DEPENDS("engine.graph.framelayers")

namespace {
	using namespace engine;
	using namespace engine::render::test;
	using core::Name;

	const Name MAIN("Main"), GREY("test.grey");
	constexpr uint64_t RED_TAG = 0b01, GREEN_TAG = 0b10;

	using Change = std::function<bool(graph::PipelineDocument &, const graph::PipelineSet &, std::string &)>;

	// A red and a green block on a white floor under a low sun.
	struct Yard {
		std::array<scene::DrawInstance, 3> Rows;
		render::SceneTarget Target{256, 144};
		render::View View;

		Yard() {
			const Name cube(assets::BuiltinName(assets::BuiltinMesh::Cube));
			const auto block = [&](size_t index, core::Vector3 at, core::Vector3 half, core::Color3 tint) {
				Rows[index].Source = static_cast<uint32_t>(index + 1);
				Rows[index].Mesh = cube;
				Rows[index].Frame.Position = at;
				Rows[index].HalfExtent = half;
				Rows[index].Tint = tint;
			};
			block(0, {0, -0.5f, 0}, {30, 0.5f, 30}, {1, 1, 1});
			block(1, {-2, 1, 0}, {0.7f, 1, 0.7f}, {1, 0.05f, 0.05f});
			block(2, {2, 1, 0}, {0.7f, 1, 0.7f}, {0.05f, 1, 0.05f});
			Rows[1].TagMask = RED_TAG;
			Rows[2].TagMask = GREEN_TAG;
			View.CameraFrame = core::CFrame::LookAt({0, 5, 9}, {0, 1, 0});
			View.World = 9300;
			View.WorldName = Name("frame-layers");
			View.Target = &Target;
			View.Instances = Rows;
			View.OverrideLighting = true;
			scene::Environment &environment = View.Lighting.EnvironmentState;
			environment.Skybox = scene::SkyboxSource::Compute;
			environment.SkyCompute.Zenith = {0.1f, 0.2f, 0.7f};
			environment.SkyCompute.Horizon = {0.3f, 0.5f, 0.9f};
			environment.SkyCompute.Enabled = true;
		}
	};
}

TEST_CASE("layers and camera tags change the picture they say they do", "[render][gpu][layers][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	Yard yard;
	const std::span<const scene::DrawInstance> all = yard.Rows;

	const auto draw = [&](const Change &change = {}) {
		graph::PipelineSet set;
		graph::PipelineDocument grey;
		graph::PipelineDocumentError refused;
		REQUIRE(
			graph::Read(
				"renderpipeline 4\nresource \"in\" colour RGBA16F\ninput \"in\"\noutput \"out\"\n"
				"node \"drain\" \"hsv\" view\nset \"saturation\" \"0\"\nreads \"in\" \"source\"\n"
				"writes \"out\" \"colour\"\n",
				grey,
				refused
			) == graph::PipelineDocumentStatus::Ok
		);
		REQUIRE(set.Set(GREY, grey));
		graph::PipelineDocument document = graph::DefaultPbrDocument();
		std::string error;
		const bool made = !change || change(document, set, error);
		INFO(error);
		REQUIRE(made);
		REQUIRE(set.Set(MAIN, document));
		yard.View.Pipeline = render::InstallWorldPipeline(set, renderer, yard.View.World, MAIN);
		REQUIRE(yard.View.Pipeline == render::WorldPipelineKey(MAIN, yard.View.World));
		render::OverlayImage overlay;
		for (int frame = 0; frame < 6; ++frame) {
			yard.View.Damage.Scene = true;
			renderer.Render(std::span(&yard.View, 1), overlay, nullptr, false);
		}
		// What the window gets. A hidden layer can leave the images before it in another
		// format.
		return CapturePresentationResource(
			renderer, Name("composed-image"), yard.View.Slot, yard.Target.Width, yard.Target.Height
		);
	};
	const auto texel = [](const CapturedImage &image, uint32_t x, uint32_t y) {
		const size_t at = y * image.RowStrideBytes + x * 4;
		return std::array<int, 3>{int(image.Bytes[at]), int(image.Bytes[at + 1]), int(image.Bytes[at + 2])};
	};
	// Pixels where one channel stands well above the other two.
	const auto strong = [&](const CapturedImage &image, size_t channel) {
		size_t count = 0;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x) {
				const auto rgb = texel(image, x, y);
				count +=
					rgb[channel] > rgb[(channel + 1) % 3] + 60 && rgb[channel] > rgb[(channel + 2) % 3] + 60;
			}
		return count;
	};
	const auto apart = [&](const CapturedImage &left, const CapturedImage &right) {
		size_t count = 0;
		for (uint32_t y = 0; y < left.Height; ++y)
			for (uint32_t x = 0; x < left.Width; ++x) {
				const auto a = texel(left, x, y), b = texel(right, x, y);
				count += std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]) > 30;
			}
		return count;
	};
	const auto hide = [](const char *layer) {
		return [layer](graph::PipelineDocument &document, const graph::PipelineSet &, std::string &error) {
			return graph::HideLayer(document, Name(layer), true, error);
		};
	};
	const auto greyAt = [](graph::EffectPlace place) {
		return [place](graph::PipelineDocument &document, const graph::PipelineSet &set, std::string &error) {
			return graph::AddEffect(document, &set, place, GREY, error);
		};
	};

	const CapturedImage whole = draw();
	const size_t red = strong(whole, 0), green = strong(whole, 1);
	INFO("red " << red << ", green " << green);
	REQUIRE(red > 150);
	REQUIRE(green > 150);

	// Hidden, a layer hands on the picture it was given. Every one of these still
	// ends in the window, though the last two layers then write another format.
	const CapturedImage skyless = draw(hide("background"));
	CHECK(apart(whole, skyless) > 500);
	CHECK(strong(skyless, 0) > 100);
	const CapturedImage plain = draw(hide("post"));
	CHECK(apart(whole, plain) > 500);
	CHECK(strong(plain, 0) > 100);
	CHECK(apart(whole, draw(hide("world-transparent"))) == 0);
	CHECK(apart(whole, draw(hide("world-overlay"))) == 0);

	// An effect drains what is drawn before it and not what is drawn after.
	const CapturedImage drained = draw(greyAt({Name("drain"), Name("post"), graph::LayerPoint::End, {}}));
	CHECK(strong(drained, 0) + strong(drained, 1) == 0);
	const CapturedImage early =
		draw(greyAt({Name("drain"), Name("world-opaque"), graph::LayerPoint::End, {}}));
	CHECK(strong(early, 0) + strong(early, 1) == 0);
	const CapturedImage before =
		draw(greyAt({Name("drain"), Name("post"), graph::LayerPoint::Before, Name("tonemap")}));
	CHECK(strong(before, 0) + strong(before, 1) == 0);
	// The sky is drawn after the opaque world, so there it keeps its colour.
	const auto sky = texel(early, 128, 2);
	CHECK(apart(early, drained) > 500);
	CHECK(sky[2] > sky[0] + 10);

	// The red block goes and its shadow stays, which is where the picture without the
	// block at all is brighter.
	yard.View.Camera.HideTags = RED_TAG;
	const CapturedImage hidden = draw();
	CHECK(strong(hidden, 0) == 0);
	CHECK(strong(hidden, 1) + 40 > green);
	yard.View.Camera.HideTags = 0;
	const std::array gone{yard.Rows[0], yard.Rows[2]};
	yard.View.Instances = gone;
	const CapturedImage removed = draw();
	yard.View.Instances = all;
	size_t shaded = 0;
	for (uint32_t y = 0; y < hidden.Height; ++y)
		for (uint32_t x = 0; x < hidden.Width; ++x)
			shaded += texel(removed, x, y)[1] > texel(hidden, x, y)[1] + 20;
	INFO("shaded " << shaded);
	CHECK(shaded > 60);
	// Showing one tag shows nothing else, the floor included.
	yard.View.Camera.ShowTags = GREEN_TAG;
	const CapturedImage only = draw();
	CHECK(strong(only, 0) == 0);
	CHECK(strong(only, 1) > 150);
	CHECK(apart(only, whole) > 5000);
}
