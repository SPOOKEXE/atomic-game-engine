// Real-device proof that projected decals paint the surfaces inside their boxes
// and nothing else: over a curve, by receiver, in order, with the camera inside,
// through glass, and in every surface image they claim.

#include "RenderFixture.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <numbers>
#include <span>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.decalgpu")
TEST_DEPENDS("engine.render.decals")
TEST_DEPENDS("engine.graph.pipelinedocument")

namespace {
	using namespace engine;
	using namespace engine::render::test;

	const std::array CAPTURED{"albedo", "normal", "material", "emissive", "tonemapped"};

	// The default graph with a boundary that keeps the surface images for capture.
	void Install(render::Renderer &renderer) {
		auto document = graph::DefaultPbrDocument();
		const core::Name kind("decal-test-boundary");
		graph::NodeKindSpec boundary;
		boundary.Kind = kind;
		boundary.Scope = graph::NodeScope::Frame;
		boundary.Queue = graph::ExecutionQueue::Cpu;
		boundary.Category = graph::NodeCategory::Output;
		for (const char *image : CAPTURED)
			boundary.Inputs.push_back({.Name = core::Name(image), .Kind = graph::ResourceKind::Texture});
		if (graph::NodeCatalogue::Find(kind) == nullptr)
			REQUIRE(graph::RegisterNodeKind(std::move(boundary)));
		REQUIRE(renderer.InstallNodeHandler(kind, [](const graph::RunContext &) { return true; }));
		document.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = kind,
			 .NodeKind = kind,
			 .Scope = graph::NodeScope::Frame}
		);
		for (const char *image : CAPTURED)
			document.Record(
				{.Kind = graph::EditKind::Reads, .Target = core::Name(image), .Key = core::Name(image)}
			);
		graph::RenderGraph pipeline;
		core::Name offender;
		REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(core::Name("decal-test"), pipeline));
	}

	struct Colour {
		int R = 0, G = 0, B = 0;
		bool operator==(const Colour &) const = default;
	};

	Colour At(const CapturedImage &image, uint32_t x, uint32_t y) {
		const auto *pixel =
			reinterpret_cast<const uint8_t *>(image.Bytes.data() + y * image.RowStrideBytes + x * 4);
		return {pixel[0], pixel[1], pixel[2]};
	}

	bool Red(const Colour &colour) {
		return colour.R > 150 && colour.G < 60 && colour.B < 60;
	}

	bool Green(const Colour &colour) {
		return colour.G > 150 && colour.R < 60 && colour.B < 60;
	}

	template <class Test> size_t CountOf(const CapturedImage &image, Test &&test) {
		size_t count = 0;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x)
				count += test(At(image, x, y));
		return count;
	}

	size_t Differing(const CapturedImage &a, const CapturedImage &b) {
		size_t count = 0;
		for (uint32_t y = 0; y < a.Height; ++y)
			for (uint32_t x = 0; x < a.Width; ++x)
				count += !(At(a, x, y) == At(b, x, y));
		return count;
	}

	// A solid decal whose `LookVector` points along `outward`.
	effects::DecalInstance Paint(
		const core::Vector3 &place,
		const core::Vector3 &outward,
		const core::Vector3 &half,
		core::Color3 colour
	) {
		const core::Vector3 up =
			std::abs(outward.Y) > 0.9f ? core::Vector3{0, 0, -1} : core::Vector3{0, 1, 0};
		effects::DecalInstance decal;
		decal.Frame = core::CFrame::LookAt(place, place + outward, up);
		decal.HalfExtent = half;
		decal.Colour = colour;
		decal.Emission = {0, 0, 0};
		return decal;
	}

	constexpr core::Color3 RED{1, 0, 0}, GREEN{0, 1, 0};
}

TEST_CASE("projected decals paint the surfaces inside their boxes", "[render][gpu][decal][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	Install(fixture.Render);
	const core::Name sphere("decal-test.Sphere");
	REQUIRE(fixture.Render.AddMesh(sphere, assets::MakeBuiltin(assets::BuiltinMesh::Sphere)));

	const render::SceneTarget target{160, 160};
	render::View view;
	view.World = 731;
	view.WorldName = core::Name("decal-gpu-world");
	view.Pipeline = core::Name("decal-test");
	view.Target = &target;
	view.CameraFrame = core::CFrame::LookAt({0, 0, 0}, {0, 0, -1});
	view.Camera.NearPlane = .1f;
	view.Camera.FarPlane = 64;
	view.Camera.FieldOfViewRadians = 1.5707963f;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {.5f, .5f, .5f};
	view.Lighting.OutdoorAmbient = view.Lighting.Ambient;
	view.Lighting.Direct = {};

	// A grey wall ten metres away that fills the view: a metre is eight pixels.
	const auto box = [](uint64_t source, const core::Vector3 &place, const core::Vector3 &half) {
		scene::DrawInstance row;
		row.Source = source;
		row.Frame.Position = place;
		row.HalfExtent = half;
		row.Tint = {.4f, .4f, .4f};
		return row;
	};
	std::vector<scene::DrawInstance> rows{box(1, {0, 0, -10.5f}, {12, 12, .5f})};
	effects::DecalFrame decals;
	uint64_t revision = 0;
	bool ran = false;
	const auto draw = [&](const char *image) {
		decals.Revision = decals.Instances.empty() ? 0 : ++revision;
		view.Instances = rows;
		view.Decals = &decals;
		view.Damage.Scene = true;
		render::OverlayImage overlay;
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		ran = frame.Ran(core::Name("decals"));
		return CaptureResource(
			fixture.Render, core::Name(image), view.Slot, target.Width, target.Height, ImageFormat::Rgba8Unorm
		);
	};
	const core::Vector3 toEye{0, 0, 1};
	// Mesa's software driver is given one blend for each image and still writes the blue of the
	// material, which is masked out, and loses the glow. So neither is asked of it.
	const char *const device = SDL_GetStringProperty(
		SDL_GetGPUDeviceProperties(static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)),
		SDL_PROP_GPU_DEVICE_NAME_STRING,
		""
	);
	const bool obeysBlends = !std::string_view(device).starts_with("llvmpipe");

	const CapturedImage bare = draw("albedo");
	const CapturedImage bareNormal = draw("normal");
	const CapturedImage bareMaterial = draw("material");
	CHECK_FALSE(ran);
	CHECK(CountOf(bare, Red) == 0);

	SECTION("a flat wall") {
		// Two metres square: sixteen pixels, exactly where it was put and no deeper.
		decals.Instances = {Paint({2, 3, -10}, toEye, {1, 1, .5f}, RED)};
		const CapturedImage one = draw("albedo");
		CHECK(ran);
		const size_t painted = CountOf(one, Red);
		CHECK(painted >= 14 * 14);
		CHECK(painted <= 17 * 17);
		CHECK(Red(At(one, 80 + 16, 80 - 24)));
		CHECK(At(one, 80 + 16, 80 + 24) == At(bare, 80 + 16, 80 + 24));
		CHECK(At(one, 80 - 16, 80 - 24) == At(bare, 80 - 16, 80 - 24));
		CHECK(Differing(one, bare) <= 18 * 18);
		// It did not touch the images it has no weight in.
		CHECK(Differing(draw("material"), bareMaterial) == 0);
		CHECK(Differing(draw("normal"), bareNormal) == 0);

		// Beside the wall's surface, or turned away from it, it paints nothing.
		decals.Instances = {Paint({2, 3, -8}, toEye, {1, 1, .5f}, RED)};
		CHECK(Differing(draw("albedo"), bare) == 0);
		decals.Instances = {Paint({2, 3, -10}, {0, 0, -1}, {1, 1, .5f}, RED)};
		CHECK(Differing(draw("albedo"), bare) == 0);

		// An ellipse is pi quarters of the box.
		decals.Instances = {Paint({0, 0, -10}, toEye, {4, 4, .5f}, RED)};
		const double square = double(CountOf(draw("albedo"), Red));
		decals.Instances[0].Shape = effects::DecalShape::Ellipse;
		const double round = double(CountOf(draw("albedo"), Red));
		CHECK(round / square > .72);
		CHECK(round / square < .82);

		// The camera inside the box sees the far wall painted, which lies short of
		// the quarter of the depth the paint thins over.
		decals.Instances = {Paint({0, 0, -5}, toEye, {30, 30, 8}, RED)};
		CHECK(CountOf(draw("albedo"), Red) == 160 * 160);

		// The later decal is on top, whichever it is.
		decals.Instances = {
			Paint({0, 0, -10}, toEye, {2, 2, .5f}, RED), Paint({0, 0, -10}, toEye, {1, 1, .5f}, GREEN)
		};
		const CapturedImage stacked = draw("albedo");
		CHECK(Green(At(stacked, 80, 80)));
		CHECK(Red(At(stacked, 80 + 12, 80)));
		std::swap(decals.Instances[0], decals.Instances[1]);
		CHECK(Red(At(draw("albedo"), 80, 80)));
	}

	SECTION("through every projection") {
		// Twenty metres high, so a metre is eight pixels as it is on the wall above. The
		// wall stands where an oblique picture does not lean, and the box before it does.
		view.Camera.OrthographicSize = 20;
		view.Camera.ObliqueDistance = 10;
		view.Camera.ObliqueAngleRadians = 0;
		view.Camera.ObliqueDepth = .5f;
		for (const auto projection :
			 {scene::CameraProjection::Orthographic, scene::CameraProjection::Oblique}) {
			INFO(scene::Describe(projection));
			view.Camera.Projection = projection;
			rows = {box(1, {0, 0, -10.5f}, {12, 12, .5f}), box(2, {-4, -4, -6.5f}, {2, 2, .5f})};
			decals.Instances.clear();
			const CapturedImage clean = draw("albedo");
			decals.Instances = {
				Paint({2, 3, -10}, toEye, {1, 1, .5f}, RED), Paint({-4, -4, -6}, toEye, {1, 1, .3f}, GREEN)
			};
			// Seen from the camera, so far closer than where parallel rays meet.
			decals.Instances[0].FadeDistance = decals.Instances[1].FadeDistance = 60;
			const CapturedImage painted = draw("albedo");
			CHECK(ran);
			CHECK(CountOf(painted, Red) >= 14 * 14);
			CHECK(CountOf(painted, Red) <= 17 * 17);
			CHECK(Red(At(painted, 80 + 16, 80 - 24)));
			CHECK(CountOf(painted, Green) >= 14 * 14);
			CHECK(CountOf(painted, Green) <= 17 * 17);
			// Four metres nearer than where nothing leans, at half a metre each.
			const int lean = projection == scene::CameraProjection::Oblique ? -16 : 0;
			CHECK(Green(At(painted, uint32_t(80 - 32 + lean), 80 + 32)));
			CHECK(Differing(painted, clean) <= 2 * 18 * 18);
		}
		// The check at the end is of the first picture, which had this lens.
		view.Camera.Projection = scene::CameraProjection::Perspective;
	}

	SECTION("a picture stands upright and is not mirrored") {
		// Left half red and right half green above, transparent below.
		assets::TextureData picture;
		picture.Width = picture.Height = 16;
		picture.Pixels.resize(16 * 16 * 4);
		for (uint32_t y = 0; y < 16; ++y)
			for (uint32_t x = 0; x < 16; ++x) {
				std::byte *const pixel = picture.Pixels.data() + (y * 16 + x) * 4;
				pixel[x < 8 ? 0 : 1] = std::byte{255};
				pixel[3] = y < 8 ? std::byte{255} : std::byte{0};
			}
		const core::Name name("decal-test.picture");
		decals.Instances = {Paint({0, 0, -10}, toEye, {4, 4, .5f}, {1, 1, 1})};
		decals.Instances[0].ColourMap = name;
		// Not loaded yet, so not a white square either.
		CHECK(Differing(draw("albedo"), bare) == 0);
		REQUIRE(fixture.Render.AddTexture(name, picture));
		const CapturedImage shown = draw("albedo");
		CHECK(Red(At(shown, 80 - 16, 80 - 16)));
		CHECK(Green(At(shown, 80 + 16, 80 - 16)));
		CHECK(At(shown, 80 - 16, 80 + 16) == At(bare, 80 - 16, 80 + 16));
	}

	SECTION("a tiled picture repeats at its size on every side and thins out by its height") {
		// Eight texels a side: red in the upper left quarter and green in the rest.
		assets::TextureData quarters;
		quarters.Width = quarters.Height = 8;
		quarters.Format = assets::TextureFormat::RGBA8;
		quarters.Pixels.resize(8 * 8 * 4);
		for (size_t texel = 0; texel < 64; ++texel) {
			const bool red = texel % 8 < 4 && texel / 8 < 4;
			quarters.Pixels[texel * 4 + (red ? 0 : 1)] = std::byte{255};
			quarters.Pixels[texel * 4 + 3] = std::byte{255};
		}
		const core::Name name("decal-test.quarters");
		REQUIRE(fixture.Render.AddTexture(name, quarters));
		decals.Instances = {Paint({0, 0, -10}, toEye, {9, 9, 9}, {1, 1, 1})};
		decals.Instances[0].ColourMap = name;
		decals.Instances[0].TileSize = 4;
		const CapturedImage front = draw("albedo");
		// A tile is 32 pixels from the middle of the box on, whatever the size of the box.
		for (const auto &[x, y] : std::array<std::array<int, 2>, 4>{{{8, 8}, {40, 8}, {-24, 8}, {8, 40}}})
			CHECK(Red(At(front, uint32_t(80 + x), uint32_t(80 + y))));
		for (const auto &[x, y] : std::array<std::array<int, 2>, 4>{{{24, 8}, {-8, 8}, {8, 24}, {8, -8}}})
			CHECK(Green(At(front, uint32_t(80 + x), uint32_t(80 + y))));

		// Laid from above, the wall is one of its upright sides and takes the same picture.
		decals.Instances[0].Frame = core::CFrame::LookAt({0, 0, -10}, {0, 1, -10}, {0, 0, -1});
		decals.Instances[0].FadeStartCosine = -.5f;
		decals.Instances[0].FadeEndCosine = -.9f;
		// Its depth now runs up the wall, where it would fade.
		decals.Instances[0].DepthFade = 0;
		const CapturedImage above = draw("albedo");
		CHECK(CountOf(above, Red) > 1000);
		// But for the first and the last row of the box: an outline is smoothed there and an end is not.
		CHECK(Differing(above, front) <= 2 * 144);

		// Low on the left and high on the right. Half of the decal is left on the wall.
		assets::TextureData steps = quarters;
		for (size_t texel = 0; texel < 64; ++texel) {
			steps.Pixels[texel * 4] = std::byte{255};
			steps.Pixels[texel * 4 + 1] = std::byte{0};
			steps.Pixels[texel * 4 + 3] = std::byte(texel % 8 < 4 ? 64 : 192);
		}
		const core::Name high("decal-test.steps");
		REQUIRE(fixture.Render.AddTexture(high, steps));
		decals.Instances = {Paint({0, 0, -9}, toEye, {9, 9, 2}, {1, 1, 1})};
		decals.Instances[0].ColourMap = high;
		decals.Instances[0].TileSize = 4;
		decals.Instances[0].DepthFade = 1;
		const CapturedImage faded = draw("albedo");
		CHECK_FALSE(At(faded, 88, 80) == At(bare, 88, 80));
		CHECK_FALSE(Red(At(faded, 104, 80)));
		decals.Instances[0].HeightMix = 1;
		const CapturedImage mixed = draw("albedo");
		CHECK(At(mixed, 88, 80) == At(bare, 88, 80));
		CHECK(Red(At(mixed, 104, 80)));
	}

	SECTION("a curve") {
		// A ball in front of the wall, hit two hundred times on the side that faces us.
		rows.push_back(box(2, {0, 0, -6}, {3, 3, 3}));
		rows.back().Mesh = sphere;
		const CapturedImage clean = draw("albedo");
		for (int hit = 0; hit < 200; ++hit) {
			// Even points over a cap, by the golden angle.
			const float down = 1.0f - 0.5f * (static_cast<float>(hit) + 0.5f) / 200.0f;
			const float around = static_cast<float>(hit) * 2.3999632f;
			const float out = std::sqrt(1.0f - down * down);
			const core::Vector3 normal{out * std::cos(around), out * std::sin(around), down};
			decals.Instances.push_back(
				Paint(core::Vector3{0, 0, -6} + normal * 3.0f, normal, {.12f, .12f, .3f}, RED)
			);
		}
		const CapturedImage hit = draw("albedo");
		const size_t marked = CountOf(hit, Red);
		CHECK(marked > 600);
		// None falls through to the wall: a painted pixel is one the ball covers.
		size_t onWall = 0;
		for (uint32_t y = 0; y < 160; ++y)
			for (uint32_t x = 0; x < 160; ++x) {
				const float px = (float(x) - 79.5f) / 80.0f, py = (float(y) - 79.5f) / 80.0f;
				// The ball's outline from here: sin = 3 / 6.
				if (std::sqrt(px * px + py * py) > std::tan(std::asin(.5f)) + .02f)
					onWall += !(At(hit, x, y) == At(clean, x, y));
			}
		CHECK(onWall == 0);

		// One wide decal wraps the ball and goes as the surface turns from it.
		decals.Instances = {Paint({0, 0, -3}, toEye, {3, 3, 3}, RED)};
		const CapturedImage wrapped = draw("albedo");
		CHECK(Red(At(wrapped, 80, 80)));
		CHECK(Red(At(wrapped, 80 + 15, 80)));
		decals.Instances[0].FadeStartCosine = .95f;
		decals.Instances[0].FadeEndCosine = .9f;
		const CapturedImage narrow = draw("albedo");
		CHECK(Red(At(narrow, 80, 80)));
		CHECK(CountOf(narrow, Red) * 2 < CountOf(wrapped, Red));
	}

	SECTION("receivers") {
		using effects::DecalReceivers;
		// A character, a tagged crate and a plain one, side by side against the wall.
		for (int crate = 0; crate < 3; ++crate)
			rows.push_back(box(uint64_t(10 + crate), {float(crate - 1) * 4, 0, -9.5f}, {1, 1, .5f}));
		rows[1].Rig = 5;
		rows[2].TagMask = 8;
		const std::array places{80 - 36, 80, 80 + 36};
		const auto painted = [&](DecalReceivers receivers, uint64_t need, uint64_t skip, uint64_t owner) {
			decals.Instances = {Paint({0, 0, -9.5f}, toEye, {9, 4, 1}, RED)};
			decals.Instances[0].Receivers = receivers;
			decals.Instances[0].ReceiverTags = need;
			decals.Instances[0].IgnoreTags = skip;
			decals.Instances[0].Owner = owner;
			const CapturedImage image = draw("albedo");
			// Character, tagged, plain, wall.
			return std::array{
				Red(At(image, places[0], 80)),
				Red(At(image, places[1], 80)),
				Red(At(image, places[2], 80)),
				Red(At(image, 80 + 18, 80))
			};
		};
		CHECK(painted(DecalReceivers::Everything, 0, 0, 0) == std::array{true, true, true, true});
		CHECK(painted(DecalReceivers::Scenery, 0, 0, 0) == std::array{false, true, true, true});
		CHECK(painted(DecalReceivers::Characters, 0, 0, 0) == std::array{true, false, false, false});
		CHECK(painted(DecalReceivers::Everything, 8, 0, 0) == std::array{false, true, false, false});
		CHECK(painted(DecalReceivers::Everything, 0, 8, 0) == std::array{true, false, true, true});
		CHECK(painted(DecalReceivers::ParentOnly, 0, 0, 12) == std::array{false, false, true, false});
		CHECK(painted(DecalReceivers::ParentOnly, 0, 0, 99) == std::array{false, false, false, false});
		// A crate half way through appearing takes it in the pixels it shows. The wall
		// behind the others is still not its.
		(void)painted(DecalReceivers::ParentOnly, 0, 0, 12);
		const size_t whole = CountOf(draw("albedo"), Red);
		rows[3].Reveal = 0.5f;
		const size_t half = CountOf(draw("albedo"), Red);
		INFO(half << " of " << whole << " pixels");
		CHECK(half > whole * 2 / 5);
		CHECK(half < whole * 3 / 5);
	}

	SECTION("glass takes none and shows what is painted behind it") {
		rows.push_back(box(3, {0, 0, -5}, {2, 2, .1f}));
		rows.back().Transparency = .5f;
		rows.back().Tint = {.2f, .2f, .9f};
		const CapturedImage clear = draw("tonemapped");
		// A box around the pane and not the wall.
		decals.Instances = {Paint({0, 0, -5}, toEye, {2, 2, 1}, RED)};
		CHECK(Differing(draw("tonemapped"), clear) == 0);
		decals.Instances = {Paint({0, 0, -10}, toEye, {2, 2, 1}, RED)};
		const CapturedImage behind = draw("tonemapped");
		CHECK(At(behind, 80, 80).G != At(clear, 80, 80).G);
	}

	SECTION("every surface image") {
		assets::TextureData tilted;
		tilted.Width = tilted.Height = 4;
		tilted.Format = assets::TextureFormat::RGBA8_LINEAR;
		tilted.Pixels.resize(4 * 4 * 4);
		// Leaning halfway to the picture's right.
		for (size_t pixel = 0; pixel < 16; ++pixel) {
			tilted.Pixels[pixel * 4 + 0] = std::byte{218};
			tilted.Pixels[pixel * 4 + 1] = std::byte{128};
			tilted.Pixels[pixel * 4 + 2] = std::byte{218};
			tilted.Pixels[pixel * 4 + 3] = std::byte{255};
		}
		const core::Name name("decal-test.tilted");
		REQUIRE(fixture.Render.AddTexture(name, tilted));
		decals.Instances = {Paint({0, 0, -10}, toEye, {4, 4, .5f}, RED)};
		effects::DecalInstance &decal = decals.Instances[0];
		decal.ColourWeight = 0;
		decal.SurfaceWeight = 1;
		decal.Roughness = .2f;
		decal.Metalness = 1;
		decal.NormalMap = name;
		CHECK(Differing(draw("albedo"), bare) == 0);
		const CapturedImage material = draw("material");
		CHECK(std::abs(At(material, 80, 80).R - 51) <= 1);
		CHECK(At(material, 80, 80).G == 255);
		// Occlusion is the surface's own.
		if (obeysBlends) CHECK(At(material, 80, 80).B == At(bareMaterial, 80, 80).B);
		CHECK(At(material, 20, 20) == At(bareMaterial, 20, 20));
		// Ten bits a channel, red lowest: a normal leaning to +X and the eye.
		const CapturedImage normals = draw("normal");
		uint32_t packed = 0;
		std::memcpy(&packed, normals.Bytes.data() + 80 * normals.RowStrideBytes + 80 * 4, sizeof(packed));
		const auto channel = [&](int shift) { return float(packed >> shift & 1023) / 1023.0f * 2.0f - 1.0f; };
		CHECK(std::abs(channel(0) - .7071f) < .02f);
		CHECK(std::abs(channel(10)) < .02f);
		CHECK(std::abs(channel(20) - .7071f) < .02f);

		// Emission reaches the lit image, brighter than the wall ever is.
		const Colour dim = At(draw("tonemapped"), 80, 80);
		decal.Emission = {0, 4, 0};
		const Colour lit = At(draw("tonemapped"), 80, 80);
		if (obeysBlends) CHECK(lit.G > dim.G + 60);
	}

	// With the list empty again the frame is what it was, and the node does nothing.
	decals.Instances.clear();
	rows.resize(1);
	CHECK(Differing(draw("albedo"), bare) == 0);
	CHECK_FALSE(ran);
}
