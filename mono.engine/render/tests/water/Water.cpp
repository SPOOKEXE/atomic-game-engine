// The water nodes on a real device: a lake, a river and a sea over a lit floor,
// from above and from below, and what a still or dry world costs.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "water/WaterGpu.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/environment/WeatherVortex.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/weather/Runtime.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>

TEST_SUITE_ID("engine.render.water")
TEST_DEPENDS("engine.water.waterfield")
TEST_DEPENDS("engine.render.water-waves-gpu")

namespace {
	using namespace engine;
	using namespace engine::render;
	using core::Vector3;

	constexpr uint32_t WIDTH = 320, HEIGHT = 180;
	const core::Name WORLD("water-gpu-world"), PIPELINE("water-gpu-pipeline");

	struct Mean {
		double Red = 0, Green = 0, Blue = 0;
		double Sum() const {
			return Red + Green + Blue;
		}
	};

	// The mean colour of a box of pixels, in shares of the image.
	Mean MeanOf(const test::CapturedImage &image, double left, double top, double right, double bottom) {
		Mean mean;
		size_t count = 0;
		for (auto y = static_cast<uint32_t>(top * image.Height); y < bottom * image.Height; y++)
			for (auto x = static_cast<uint32_t>(left * image.Width); x < right * image.Width; x++) {
				const auto *pixel =
					reinterpret_cast<const uint8_t *>(image.Bytes.data() + y * image.RowStrideBytes + x * 4);
				mean.Red += pixel[0];
				mean.Green += pixel[1];
				mean.Blue += pixel[2];
				count++;
			}
		mean.Red /= static_cast<double>(count);
		mean.Green /= static_cast<double>(count);
		mean.Blue /= static_cast<double>(count);
		return mean;
	}

	// How far two pictures are apart, a byte a channel at most.
	double Apart(const test::CapturedImage &a, const test::CapturedImage &b) {
		double total = 0;
		for (uint32_t y = 0; y < a.Height; y++)
			for (uint32_t x = 0; x < a.Width * 4; x++)
				total += std::abs(
					std::to_integer<int>(a.Bytes[y * a.RowStrideBytes + x]) -
					std::to_integer<int>(b.Bytes[y * b.RowStrideBytes + x])
				);
		return total / (static_cast<double>(a.Width) * a.Height * 3.0);
	}

	struct Scene {
		test::FixtureDevice Fixture;
		ecs::Store Store{"water-gpu"};
		ecs::Entity Workspace;
		SceneTarget Target{WIDTH, HEIGHT};
		View Seen;
		std::array<scene::DrawInstance, 2> Rows;
		OverlayImage Overlay;
		size_t Shot = 0;

		Scene() {
			Fixture.Initialise();
			graph::RenderGraph pipeline;
			core::Name offender;
			REQUIRE(
				graph::Build(graph::DefaultPbrDocument(), pipeline, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			REQUIRE(Fixture.Render.SetPipeline(PIPELINE, pipeline));
			scene::RegisterSceneClasses();
			water::RegisterWaterTypes();
			Workspace = scene::InstallServices(Store);
			// A pale floor 3 m down, and a pale post that stands out of the water.
			Rows[0].Source = 1;
			Rows[0].Frame.Position = {0, -3.5f, 0};
			Rows[0].HalfExtent = {200, 0.5f, 200};
			Rows[0].Tint = {.8f, .8f, .8f};
			Rows[1].Source = 2;
			Rows[1].Frame.Position = {0, 0, -8};
			Rows[1].HalfExtent = {0.6f, 4, 0.6f};
			Rows[1].Tint = {.9f, .3f, .1f};
			Seen.World = 733;
			Seen.WorldName = WORLD;
			Seen.Target = &Target;
			Seen.Pipeline = PIPELINE;
			Seen.Instances = Rows;
			Seen.Camera.NearPlane = .1f;
			Seen.Camera.FarPlane = 600;
			Seen.Camera.FieldOfViewRadians = 1.0f;
			Seen.CameraFrame = core::CFrame::LookAt({0, 3, 6}, {0, 0, -8});
			Seen.OverrideLighting = true;
			Seen.Lighting.Ambient = {.35f, .35f, .35f};
			Seen.Lighting.OutdoorAmbient = Seen.Lighting.Ambient;
		}

		ecs::Entity Add(scene::WaterShape shape, const Vector3 &size) {
			const ecs::Entity body = Store.CreateInstance(scene::WaterBodyClass(), "Water");
			auto *settings = Store.GetMutable<scene::WaterBody>(body);
			settings->Shape = shape;
			settings->Size = size;
			Store.GetMutable<scene::WaterWaves>(body)->Height = 0.1f;
			Store.GetMutable<scene::WaterWaves>(body)->Length = 5.0f;
			REQUIRE(Store.SetParent(body, Workspace));
			return body;
		}

		// Syncs and draws one frame.
		test::CapturedImage Draw(const char *name) {
			SyncWater(Fixture.Render, Store, WORLD);
			REQUIRE(Fixture.Render.Render(std::span(&Seen, 1), Overlay, nullptr, false).Submitted);
			// The slot's image is published once its frame is finished.
			REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(Fixture.Render.Backend().Device)));
			Fixture.Render.PumpCompute();
			auto image = test::CaptureSlot(Fixture.Render, Seen.Slot, WIDTH, HEIGHT);
			// Set to a folder, each picture is kept there to look at.
			if (const char *folder = std::getenv("MONO_WATER_IMAGES"))
				test::WriteImagePreview(
					std::filesystem::path(folder) / (std::to_string(Shot++) + "-" + name + ".ppm"),
					image.View()
				);
			return image;
		}
	};
}

TEST_CASE("a water grid is fine by the eye and reaches the shore", "[render][water]") {
	WaterBodyRow row;
	row.Place = {100.0f, 5.0f, -40.0f, 3.0f};
	row.Axes = {1.0f, 0.0f, 0.0f, 1.0f};
	row.Extent = {600.0f, 20.0f, 4.0f, 1.0f};
	const auto placeAt = [&](size_t grid, float unit, bool alongX) {
		const float a = alongX ? row.Stretch.x : row.Stretch.z, b = alongX ? row.Stretch.y : row.Stretch.w;
		REQUIRE(row.Grid.z == static_cast<float>(WATER_GRID_SIDES[grid]));
		return b < 1e-3f ? unit * a : std::copysign(a * std::expm1(std::fabs(unit) * b), unit);
	};
	const size_t grid = PlaceWaterGrid(row, WaterKind::Rectangle, {350.0f, 9.0f, -45.0f});
	CHECK(std::fabs(row.Grid.x - 250.0f) < 0.26f);
	CHECK(std::fabs(row.Grid.y + 5.0f) < 0.26f);
	// Both shores along X, at least the far one along Z, and a quad near the eye
	// no wider than twice what was asked for.
	CHECK(row.Grid.x + placeAt(grid, 1.0f, true) >= 599.9f);
	CHECK(row.Grid.x + placeAt(grid, -1.0f, true) <= -599.9f);
	CHECK(row.Grid.y + placeAt(grid, 1.0f, false) >= 19.9f);
	CHECK(row.Grid.y + placeAt(grid, -1.0f, false) <= -19.9f);
	CHECK(placeAt(grid, 2.0f / row.Grid.z, true) < 0.3f);
	// A sea reaches as far as it is drawn, whatever its size says, round the eye.
	PlaceWaterGrid(row, WaterKind::Ocean, {5000.0f, 40.0f, 0.0f});
	CHECK(std::fabs(row.Grid.x - 4900.0f) < 2.0f);
	CHECK(std::fabs(row.Stretch.x * std::expm1(row.Stretch.y) - OCEAN_REACH_METRES) < 4.0f);
}

TEST_CASE("a flat camera has its water grid under the picture", "[render][water]") {
	scene::Camera lens;
	lens.FarPlane = 48000.0f;
	const Vector3 eye{3.0f, 40.0f, 900.0f};
	const auto matrix = [&](const core::CFrame &frame) {
		return scene::ResolveCamera(frame, lens, 1.6f).ViewProjection;
	};
	core::CFrame frame = core::CFrame::LookAt(eye, {3.0f, 0.0f, 0.0f});
	CHECK(HasEye(matrix(frame)));
	CHECK(WaterEye(matrix(frame), eye, 2.0f, false) == eye);
	lens.OrthographicSize = 24.0f;
	const core::AABB sea{{-1e9f, -20.0f, -1e9f}, {1e9f, 1.0f, 1e9f}};
	const core::AABB pond{{60.0f, -3.0f, -10.0f}, {80.0f, 1.0f, 10.0f}};
	for (const auto projection : {scene::CameraProjection::Orthographic, scene::CameraProjection::Oblique}) {
		lens.Projection = projection;
		for (const float slope : {20.0f, 45.0f, 90.0f})
			// Studio's flat views stand the last of these back.
			for (const float away : {50.0f, 2000.0f, 24000.0f}) {
				INFO(slope << " degrees down from " << away);
				const float turn = slope * 0.01745329f;
				const Vector3 at{70.0f, std::sin(turn) * away, std::cos(turn) * away};
				const Vector3 up = slope < 89.0f ? Vector3{0, 1, 0} : Vector3{0, 0, -1};
				frame = core::CFrame::LookAt(at, {70.0f, 0.0f, 0.0f}, up);
				lens.ObliqueDistance = away;
				CHECK_FALSE(HasEye(matrix(frame)));
				const Vector3 far = scene::ViewerOf(frame, lens).Position;
				const Vector3 over = WaterEye(matrix(frame), far, 0.0f, true);
				CHECK(std::hypot(over.X - 70.0f, over.Z) < 0.5f);
				CHECK(over.Y > 5.0f);
				CHECK(over.Y < 18.0f);
				CHECK(WaterSight(matrix(frame), far, true).Sees(sea));
				CHECK(WaterSight(matrix(frame), far, true).Sees(pond));
			}
		// Almost edge on: the middle ray meets the water ten kilometres off, and the pond shows
		// at the foot of the picture.
		const Vector3 low{70.0f, 10.0f, 30.0f};
		frame = core::CFrame::LookAt(low, low + Vector3{0.0f, -0.001f, -1.0f});
		lens.ObliqueDistance = 30.0f;
		CHECK(WaterSight(matrix(frame), scene::ViewerOf(frame, lens).Position, true).Sees(pond));
	}
}

TEST_CASE("a river knows the water its ends run into", "[render][water]") {
	water::WaterField field;
	std::vector<WaterDraw> bodies;
	const auto add = [&](scene::WaterShape shape, WaterKind kind, Vector3 place, Vector3 size) {
		water::CompiledWater body;
		body.Settings.Shape = shape;
		body.Settings.Size = size;
		body.Position = place;
		body.SurfaceY = place.Y;
		body.Bounds = {place - size * 0.5f, place + size * 0.5f};
		field.Bodies.push_back(body);
		WaterDraw draw;
		draw.Kind = kind;
		draw.Row.Place = {place.X, place.Y, place.Z, size.Y};
		draw.Row.Axes = {1, 0, 0, 1};
		draw.Row.Extent = {size.X * 0.5f, size.Z * 0.5f, 4, static_cast<float>(kind)};
		bodies.push_back(draw);
	};
	add(scene::WaterShape::Ellipse, WaterKind::Ellipse, {0, 0, 0}, {40, 4, 20});
	// Right under the spring, but far below it.
	add(scene::WaterShape::Rectangle, WaterKind::Rectangle, {60, -3, 0}, {20, 4, 20});
	add(scene::WaterShape::River, WaterKind::River, {}, {1, 1, 1});
	const std::array points{
		water::ChannelPoint{{60, 5, 0}, {}},
		water::ChannelPoint{{30, 1, 0}, {}},
		water::ChannelPoint{{12, 0.1f, 0}, {}}
	};
	const water::RiverStretch whole{0, 3};
	WaterRiver river;
	river.Body = 2;
	river.Channels = std::make_shared<const water::RiverChannels>(points, std::span(&whole, 1), 0.0f);
	const auto joins = JoinsOf(bodies, field, river, 0);
	CHECK(joins[0].Shape.z == 0.0f);
	CHECK(joins[1].Shape.z == 1.0f);
	CHECK(joins[1].Shape.x == static_cast<float>(WaterKind::Ellipse));
	CHECK(joins[1].Place == glm::vec4{0, 0, 20, 10});

	// A stream into the middle of a wider river that runs along X, whose zero is not the
	// world's. A run too short to be one, and a point that is no number, are left out before
	// them, and they still know theirs.
	const std::array waters{
		water::ChannelPoint{{0, 0, 0}, {}},
		water::ChannelPoint{{0, 0.1f, 40}, {2, 0.3f, 1}},
		water::ChannelPoint{{0, std::nanf(""), 20}, {2, 0.3f, 1}},
		water::ChannelPoint{{0, 0, 0}, {2, 0.3f, 1}},
		water::ChannelPoint{{-50, 0, 0}, {12, 1, 1}},
		water::ChannelPoint{{0, 0, 0}, {12, 1, 1}},
		water::ChannelPoint{{50, 0, 0}, {12, 1, 1}}
	};
	const std::array<water::RiverStretch, 3> stretches{{{0, 1, 5}, {1, 3, 5}, {4, 3, 2}}};
	WaterRiver both;
	both.Body = 2;
	both.Zero = {1000, 30, 0};
	both.Channels = std::make_shared<const water::RiverChannels>(waters, stretches, 0.5f);
	REQUIRE(both.Channels->Stretches().size() == 2);
	CHECK(both.Channels->Stretches()[0] == water::RiverStretch{0, 2, 3});
	CHECK(both.Channels->Stretches()[1] == water::RiverStretch{2, 3});
	const auto stream = JoinsOf(bodies, field, both, 0), wide = JoinsOf(bodies, field, both, 1);
	CHECK(stream[0].Shape.z == 0.0f);
	CHECK(stream[1].Shape == glm::vec4{static_cast<float>(WaterKind::Rectangle), 30.5f, 1, 0});
	CHECK(stream[1].Place == glm::vec4{1000, 0, 6, 12});
	CHECK(glm::length(stream[1].Axes - glm::vec4{0, 1, 1, 0}) < 1.0e-5f);
	CHECK(wide[1].Shape.z == 0.0f);

	// The wider one is drawn first, or its surface would hide the end of the stream.
	WaterSet set;
	set.Field = field;
	set.Bodies = bodies;
	uint32_t row = 0;
	for (const water::RiverPiece &piece : both.Channels->Pieces()) {
		both.Rows.push_back(row);
		row += piece.Steps + 1;
	}
	const core::CFrame above = core::CFrame::LookAt({1000, 130, 60}, {1000, 30, 0});
	const glm::mat4 view = scene::ResolveCamera(above, {}, 1.6f).ViewProjection;
	std::vector<uint32_t> order;
	for (const RiverRun &run : WaterSight(view, above.Position, false).RunsOf(set, both))
		if (order.empty() || order.back() != run.Stretch) order.push_back(run.Stretch);
	CHECK(order == std::vector<uint32_t>{1, 0});
}

// Eight kilometres of rivers are asked of the channels once, not for each pass of each frame.
TEST_CASE("an eye that hardly moves asks a river for its pieces once", "[render][water]") {
	std::vector<water::ChannelPoint> points;
	std::vector<water::RiverStretch> stretches;
	for (uint32_t line = 0; line < 12; line++) {
		stretches.push_back({static_cast<uint32_t>(points.size()), 20});
		for (int at = 0; at < 20; at++)
			points.push_back(
				{{static_cast<float>(at) * 100.0f,
				  50.0f - static_cast<float>(at),
				  static_cast<float>(line) * 150.0f},
				 {6, 1, 1}}
			);
	}
	WaterRiver river;
	river.Channels = std::make_shared<const water::RiverChannels>(points, stretches, 0.0f);
	const auto reachAt = [](float x, float z) {
		return core::AABB{{x - 300, -1, z - 300}, {x + 300, 1, z + 300}};
	};
	std::vector<uint32_t> asked;
	const auto isWhole = [&](const core::AABB &reach) {
		const std::vector<uint32_t> &kept = river.PiecesRound(reach);
		river.Channels->Over(reach, asked);
		return !asked.empty() && std::ranges::is_sorted(kept) && std::ranges::includes(kept, asked);
	};
	CHECK(isWhole(reachAt(900, 800)));
	// Two panels that look from far apart, each a step further every frame.
	for (int step = 0; step < 100; step++) {
		CHECK(isWhole(reachAt(900.0f + static_cast<float>(step), 800)));
		CHECK(isWhole(reachAt(100, 200.0f + static_cast<float>(step))));
	}
	CHECK(river.Rounds.size() == 2);
	// Many eyes, and an eye that goes far, do not pile up.
	for (int step = 0; step < 40; step++)
		CHECK(isWhole(reachAt(static_cast<float>(step) * 50.0f, static_cast<float>(step % 5) * 300.0f)));
	CHECK(river.Rounds.size() <= 8);
}

TEST_CASE("as much of a sea is white as its wind would have", "[render][water]") {
	const auto whiteOf = [](const scene::WaterWaves &settings, float wind) {
		water::WaveConditions conditions;
		conditions.Depth = 200.0f;
		const water::WaveSet set = water::MakeWaves(settings, conditions);
		const float from = WhiteCrestsFrom(set, wind);
		constexpr int SIDE = 300;
		int white = 0;
		for (int at = 0; at < SIDE * SIDE; at++) {
			const float x = static_cast<float>(at % SIDE) * 2.3f, z = static_cast<float>(at / SIDE) * 2.3f;
			white += water::EvaluateWaves(set, x, z, 1.0f, 0.0f).Crowding > from ? 1 : 0;
		}
		return static_cast<double>(white) / (SIDE * SIDE);
	};
	scene::WaterWaves settings;
	settings.Model = scene::WaterWaveModel::WindSea;
	settings.Fetch = 100.0f;
	settings.Length = 60.0f;
	settings.Count = 16;
	double before = 0.0;
	for (const float wind : {7.0f, 10.0f, 14.0f, 20.0f}) {
		settings.WindSpeed = wind;
		const double white = whiteOf(settings, wind), wanted = 3.84e-6 * std::pow(wind, 3.41);
		INFO("wind of " << wind << " m/s: white " << white << ", at sea " << wanted);
		CHECK(white > before);
		CHECK(white > 0.2 * wanted);
		CHECK(white < 2.5 * wanted);
		before = white;
	}
	// An authored swell has the crests of the wind that would raise it, and a long low one none.
	settings = {};
	settings.Height = 2.0f;
	settings.Length = 40.0f;
	CHECK(whiteOf(settings, 0.0f) > 0.002);
	settings.Height = 0.5f;
	settings.Length = 120.0f;
	CHECK(whiteOf(settings, 0.0f) == 0.0);
	CHECK(WhiteCrestsFrom({}, 20.0f) == NO_WHITE_CRESTS);
}

TEST_CASE("the crests of a sea in a strong wind are white", "[render][gpu][water][.]") {
	Scene scene;
	scene.Rows[0].Frame.Position = {0, -60, 0};
	scene.Rows[1].Frame.Position = {0, 0, 500};
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, 9, 0}, {0, 0, -40});
	const ecs::Entity sea = scene.Add(scene::WaterShape::Ocean, {1, 50, 1});
	auto *waves = scene.Store.GetMutable<scene::WaterWaves>(sea);
	waves->Model = scene::WaterWaveModel::WindSea;
	waves->Fetch = 100.0f;
	waves->Length = 60.0f;
	waves->Count = 16;
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(sea);
	const auto foamOf = [&](float wind) {
		waves->WindSpeed = wind;
		double foam = 0.0;
		for (int moment = 0; moment < 4; moment++) {
			for (int tick = 0; tick < 45; tick++)
				scene.Store.AdvanceTick(1.0f / 30.0f);
			scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
			look->Foam = 1.0f;
			const test::CapturedImage white = scene.Draw("white");
			look->Foam = 0.0f;
			foam += Apart(white, scene.Draw("clear"));
		}
		return foam;
	};
	const double light = foamOf(3.0f), strong = foamOf(16.0f);
	CAPTURE(light, strong);
	CHECK(light < 0.02);
	CHECK(strong > 0.5);
}

// A lone white flake on still water a metre deep is what gives a round sea away.
TEST_CASE(
	"the crests of a round sea are white over deep water and not over a shoal",
	"[render][gpu][water][planets][.]"
) {
	Scene scene;
	const ecs::Entity planet =
		scene.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Planet");
	auto *ball = scene.Store.GetMutable<scene::TerrainPlanet>(planet);
	ball->Radius = 20'000;
	ball->Position = {0, -20'000, 0};
	ball->HasSea = true;
	REQUIRE(scene.Store.SetParent(planet, scene::TerrainInstanceOf(scene.Store)));
	const ecs::Entity sea = scene.Add(scene::WaterShape::Ocean, {1, 50, 1});
	auto *waves = scene.Store.GetMutable<scene::WaterWaves>(sea);
	waves->Model = scene::WaterWaveModel::WindSea;
	waves->Fetch = 100.0f;
	waves->Length = 60.0f;
	waves->Count = 16;
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(sea);
	// The rim where the water ends is white by itself.
	look->ShoreFoamDepth = 0.0f;
	// From above, a shoal on the left half of the picture and sixty metres of water on the right.
	scene.Rows[0].Frame.Position = {-100, -2.5f, 0};
	scene.Rows[0].HalfExtent = {100, 0.5f, 200};
	scene.Rows[1].Frame.Position = {100, -60.5f, 0};
	scene.Rows[1].HalfExtent = {100, 0.5f, 200};
	scene.Rows[1].Tint = scene.Rows[0].Tint;
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, 60, 0}, {0, 0, 0}, {0, 0, -1});

	struct Caps {
		// Pixels that foam makes brighter, and those of them it whitens by less than half of the most.
		double Shoal = 0, Deep = 0, Thin = 0;
	};
	const auto capsOf = [&](float wind) {
		waves->WindSpeed = wind;
		Caps caps;
		for (int moment = 0; moment < 4; moment++) {
			for (int tick = 0; tick < 45; tick++)
				scene.Store.AdvanceTick(1.0f / 30.0f);
			scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
			look->Foam = 1.0f;
			const test::CapturedImage white = scene.Draw("round white");
			look->Foam = 0.0f;
			const test::CapturedImage clear = scene.Draw("round clear");
			const auto added = [&](uint32_t x, uint32_t y) {
				const size_t at = size_t(y) * white.RowStrideBytes + size_t(x) * 4;
				return std::to_integer<int>(white.Bytes[at]) - std::to_integer<int>(clear.Bytes[at]);
			};
			int most = 0;
			for (uint32_t y = 0; y < HEIGHT; y++)
				for (uint32_t x = 0; x < WIDTH; x++)
					most = std::max(most, added(x, y));
			for (uint32_t y = 0; y < HEIGHT; y++)
				for (uint32_t x = 0; x < WIDTH; x++) {
					// The step between the two beds lies in the middle.
					if (added(x, y) < 12 || (x > WIDTH * 2 / 5 && x < WIDTH * 3 / 5)) continue;
					(x < WIDTH / 2 ? caps.Shoal : caps.Deep)++;
					if (x > WIDTH / 2 && added(x, y) * 2 < most) caps.Thin++;
				}
		}
		return caps;
	};
	const Caps light = capsOf(5.0f), strong = capsOf(14.0f);
	CAPTURE(strong.Shoal, strong.Deep, strong.Thin, light.Shoal, light.Deep);
	CHECK(strong.Deep > 200);
	CHECK(strong.Shoal < strong.Deep * 0.02);
	CHECK(light.Deep < strong.Deep * 0.1);
	CHECK(light.Shoal == 0);
	// Torn and thin at the rim, not cut out of paper.
	CHECK(strong.Thin > strong.Deep * 0.3);
}

TEST_CASE("the wind of the world's settings ripples water and raises none", "[render][gpu][water][.]") {
	Scene scene;
	const ecs::Entity lake = scene.Add(scene::WaterShape::Rectangle, {60, 4, 60});
	scene.Store.GetMutable<scene::WaterWaves>(lake)->Model = scene::WaterWaveModel::Swell;
	const auto rowOf = [&] {
		SyncWater(scene.Fixture.Render, scene.Store, WORLD);
		const auto &bodies = RendererAccess::State(scene.Fixture.Render)->Water->Find(WORLD)->Bodies;
		REQUIRE(bodies.size() == 1);
		return bodies.front().Row;
	};
	const auto set = [&](const Vector3 &wind, bool follows) {
		REQUIRE(scene.Store.SetProperty(scene.Workspace, core::Name("GlobalWind"), &wind, sizeof(wind)));
		REQUIRE(
			scene.Store.SetProperty(scene.Workspace, core::Name("WindFromWeather"), &follows, sizeof(follows))
		);
	};
	const WaterBodyRow plain = rowOf();
	CHECK(glm::vec2(plain.Wind) == glm::vec2(0.0f));
	set({3.0f, 0.0f, -1.0f}, true);
	const WaterBodyRow blown = rowOf();
	CHECK(glm::vec2(blown.Wind) == glm::vec2(3.0f, -1.0f));
	CHECK(blown.Grid == plain.Grid);
	set({}, false);
	CHECK(glm::vec2(rowOf().Wind) == glm::vec2(0.0f));

	// A sea that a wind of its own raises keeps that one.
	auto *waves = scene.Store.GetMutable<scene::WaterWaves>(lake);
	waves->Model = scene::WaterWaveModel::WindSea;
	waves->WindSpeed = 8.0f;
	waves->Direction = 0.0f;
	CHECK(rowOf().Wind.x == 8.0f);
}

TEST_CASE("waves leave no pools on a beach and bare no sand under the sea", "[render][gpu][water][.]") {
	Scene scene;
	// Sand that climbs a metre in 25 toward -Z and leaves the still water at Z -10, from above.
	const float climb = 0.04f;
	scene.Rows[0].Frame = core::CFrame{Vector3{0, 0, -10}} * core::CFrame::Angles(std::atan(climb), 0, 0);
	scene.Rows[0].Frame.Position = scene.Rows[0].Frame.Position - scene.Rows[0].Frame.UpVector() * 0.5f;
	scene.Rows[0].Tint = {.5f, .4f, .3f};
	scene.Rows[1].Frame.Position = {0, 0, 500};
	constexpr float HIGH = 24.0f;
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, HIGH, -10}, {0, 0, -10}, {0, 0, -1});
	const ecs::Entity sea = scene.Add(scene::WaterShape::Ocean, {1, 50, 1});
	auto *waves = scene.Store.GetMutable<scene::WaterWaves>(sea);
	waves->Height = 0.6f;
	waves->Length = 12.0f;
	// Green and thick, so that a hand of it shows on sand.
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(sea);
	look->Colour = {0.05f, 0.9f, 0.1f};
	look->Turbidity = 0.99f;
	look->ShoreFoamDepth = 0.0f;
	look->Foam = 0.0f;
	look->WetShore = 0.0f;
	const auto draw = [&](const char *name) {
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		return scene.Draw(name);
	};
	scene.Store.GetMutable<scene::WaterBody>(sea)->Enabled = false;
	const test::CapturedImage sand = draw("sand");
	scene.Store.GetMutable<scene::WaterBody>(sea)->Enabled = true;
	// The rows of the picture that show ground so many metres over the still water.
	const auto rowOf = [&](float over) {
		const float along = over / climb;
		return static_cast<uint32_t>((0.5f - 0.5f * along / (HIGH * std::tan(0.5f))) * HEIGHT);
	};
	// Still water laps by an eighth of one and a half times 0.6 m.
	const uint32_t high = rowOf(0.34f), low = rowOf(0.14f), wetLow = rowOf(-0.18f), wetHigh = rowOf(-0.38f);
	size_t pools = 0, bared = 0, looked = 0;
	for (int moment = 0; moment < 12; moment++) {
		for (int tick = 0; tick < 13; tick++)
			scene.Store.AdvanceTick(1.0f / 30.0f);
		const test::CapturedImage image = draw("beach");
		const auto isWater = [&](uint32_t x, uint32_t y) {
			const std::byte *now = image.Bytes.data() + y * image.RowStrideBytes + x * 4;
			const std::byte *dry = sand.Bytes.data() + y * sand.RowStrideBytes + x * 4;
			// Greener than the sand is.
			return (std::to_integer<int>(now[1]) - std::to_integer<int>(now[0])) -
					   (std::to_integer<int>(dry[1]) - std::to_integer<int>(dry[0])) >
				   12;
		};
		for (uint32_t x = 0; x < image.Width; x++) {
			for (uint32_t y = high; y < low; y++, looked++)
				pools += isWater(x, y) ? 1 : 0;
			for (uint32_t y = wetLow; y < wetHigh; y++)
				bared += isWater(x, y) ? 0 : 1;
		}
	}
	CAPTURE(high, low, wetLow, wetHigh, pools, bared, looked);
	REQUIRE(looked > 1000);
	CHECK(pools == 0);
	// The sun glitters white on a pixel here and there.
	CHECK(bared * 1000 < looked);
}

TEST_CASE("water is drawn over, through and under", "[render][gpu][water][.]") {
	Scene scene;
	RenderCounterReader work(scene.Fixture.Render);
	const test::CapturedImage dry = scene.Draw("dry");
	CHECK(work[RenderCounter::WaterSurfaces] == 0);
	CHECK_FALSE(WaterMoving(scene.Fixture.Render, WORLD));

	const ecs::Entity lake = scene.Add(scene::WaterShape::Rectangle, {24, 3, 24});
	scene.Store.GetMutable<scene::Transform>(lake)->Frame.Position = {0, 0, -4};
	const test::CapturedImage wet = scene.Draw("lake");
	CHECK(work[RenderCounter::WaterSurfaces] == 1);
	CHECK(work[RenderCounter::WaterTriangles] > 1000);
	CHECK(WaterMoving(scene.Fixture.Render, WORLD));
	// The floor under the water has lost red and is darker; the post above the
	// water line has not.
	const Mean floorDry = MeanOf(dry, .1, .75, .4, .95), floorWet = MeanOf(wet, .1, .75, .4, .95);
	CHECK(floorWet.Sum() < floorDry.Sum() * 0.95);
	CHECK(floorWet.Red / floorWet.Blue < floorDry.Red / floorDry.Blue * 0.85);
	const Mean postDry = MeanOf(dry, .49, .15, .51, .25), postWet = MeanOf(wet, .49, .15, .51, .25);
	CHECK(std::fabs(postDry.Sum() - postWet.Sum()) < 6.0);

	// Nothing moved, so nothing is drawn again and the picture stands.
	scene.Seen.Damage = {};
	const uint64_t drawn = work[RenderCounter::WaterSurfaces];
	const test::CapturedImage still = scene.Draw("still");
	CHECK_FALSE(WaterMoving(scene.Fixture.Render, WORLD));
	CHECK(work[RenderCounter::WaterSurfaces] == drawn);
	CHECK(Apart(wet, still) == 0.0);
	// The clock moves the waves, which a host that saw no other change still shows.
	for (int tick = 0; tick < 30; tick++)
		scene.Store.AdvanceTick(1.0f / 30.0f);
	const test::CapturedImage later = scene.Draw("later");
	CHECK(work[RenderCounter::WaterSurfaces] == drawn + 1);
	CHECK(Apart(wet, later) > 0.2);
	// Another panel that shows the same world syncs it too, and for that one nothing moves any
	// more. The picture of this one is still older than the water.
	scene.Store.AdvanceTick(1.0f / 30.0f);
	SyncWater(scene.Fixture.Render, scene.Store, WORLD);
	SyncWater(scene.Fixture.Render, scene.Store, WORLD);
	CHECK_FALSE(WaterMoving(scene.Fixture.Render, WORLD));
	CHECK(WaterMoving(scene.Fixture.Render, WORLD, scene.Seen.Slot));
	scene.Draw("in the second panel");
	CHECK_FALSE(WaterMoving(scene.Fixture.Render, WORLD, scene.Seen.Slot));

	// Under the surface everything is bluer, and more so further off.
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, -1.5f, 6}, {0, -1.5f, -8});
	scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
	const test::CapturedImage below = scene.Draw("below");
	CHECK(work[RenderCounter::WaterUnderwaterViews] == 1);
	const Mean near = MeanOf(below, .1, .93, .9, 1.0), far = MeanOf(below, .1, .52, .4, .58);
	CHECK(far.Red / std::max(far.Blue, 1.0) < near.Red / std::max(near.Blue, 1.0));
	// The post in it is as far just over the height of the eye as just under it, and so is
	// the water before it.
	const Mean over = MeanOf(below, .485, .43, .515, .48), under = MeanOf(below, .485, .52, .515, .57);
	CHECK(std::fabs(over.Red - under.Red) < 8.0);
	CHECK(std::fabs(over.Sum() - under.Sum()) < 24.0);

	// Rain is in front of an eye above the water, and never in front of one in it.
	GpuParticleFieldView rain;
	rain.Source = ecs::Entity{6};
	rain.DefinitionRevision = 1;
	rain.Field.RequestedCount = 4096;
	rain.Field.Layers = 1;
	rain.Field.HalfExtent = {32, 32, 32};
	rain.Field.VelocityResponse = 0;
	rain.Field.Styles[0] = {{1, 1, 1}, 1, 0.3f, {}};
	for (uint32_t index = 0; index < 96; ++index)
		rain.Field.SpawnSamples.push_back(
			{{float(index % 12) - 5.5f, 3.0f - float(index / 12) * 0.75f, -2}, 2, {0, -9, 0}, 0}
		);
	scene.Seen.Lighting.EnvironmentState.Clock.WorldPaused = true;
	scene.Seen.WeatherParticles = std::span<const GpuParticleFieldView>(&rain, 1);
	CHECK(Apart(below, scene.Draw("below-rain")) < 0.05);
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, 3, 6}, {0, 0, -8});
	const test::CapturedImage raining = scene.Draw("above-rain");
	scene.Seen.WeatherParticles = {};
	CHECK(Apart(raining, scene.Draw("above-dry")) > 0.2);

	// A sea to the horizon, and a river with a fall in it.
	scene.Store.DestroyInstance(lake);
	scene.Add(scene::WaterShape::Ocean, {1, 3, 1});
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, 6, 20}, {0, 2, -30});
	const test::CapturedImage sea = scene.Draw("sea");
	CHECK(Apart(dry, sea) > 1.0);
	const ecs::Entity river = scene.Add(scene::WaterShape::River, {1, 1, 1});
	const std::array points{
		Vector3{-18, 6, -20}, Vector3{-6, 5, -14}, Vector3{2, 1, -10}, Vector3{12, .4f, -4}
	};
	for (const Vector3 &place : points) {
		const ecs::Entity point = scene.Store.CreateInstance(scene::WaterPointClass(), "Point");
		scene.Store.GetMutable<scene::Transform>(point)->Frame.Position = place;
		scene.Store.GetMutable<scene::WaterPoint>(point)->Width = 5;
		REQUIRE(scene.Store.SetParent(point, river));
	}
	const uint64_t before = work[RenderCounter::WaterSurfaces];
	const test::CapturedImage falls = scene.Draw("river");
	// The river is drawn once more for the sea to mirror its fall.
	CHECK(work[RenderCounter::WaterSurfaces] == before + 3);
	CHECK(work[RenderCounter::WaterUploadBytes] > 0);
	CHECK(Apart(sea, falls) > 0.5);
}

TEST_CASE("a box of water has sides, a bottom and an inside", "[render][gpu][water][.]") {
	Scene scene;
	RenderCounterReader work(scene.Fixture.Render);
	scene.Seen.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::Compute;
	// The post stands behind the box, and the floor well under it.
	scene.Rows[0].Frame.Position = {0, -6.5f, 0};
	scene.Rows[1].Frame.Position = {1.0f, 0, -12};
	scene.Rows[1].HalfExtent = {1.2f, 8, 0.6f};
	const auto look = [&](const char *name, const Vector3 &eye, const Vector3 &at) {
		scene.Seen.CameraFrame = core::CFrame::LookAt(eye, at);
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		return scene.Draw(name);
	};
	const Vector3 front{0, 0.5f, 7}, middle{0, 0, -4};
	const test::CapturedImage none = look("box-none", front, middle);
	const ecs::Entity box = scene.Store.CreateInstance(scene::WaterVolumeClass(), "Box");
	REQUIRE(scene.Store.SetParent(box, scene.Workspace));
	scene.Store.GetMutable<scene::WaterBody>(box)->Size = {4, 4, 4};
	scene.Store.GetMutable<scene::Transform>(box)->Frame.Position = middle;
	const test::CapturedImage wet = look("box-front", front, middle);
	CHECK(work[RenderCounter::WaterSurfaces] == 1);
	// Its side takes red from the post behind it and nothing from the picture round it.
	const Mean postDry = MeanOf(none, .56, .45, .6, .55), postWet = MeanOf(wet, .56, .45, .6, .55);
	CHECK(postWet.Red / postWet.Blue < 0.8 * postDry.Red / postDry.Blue);
	for (const double left : {.05, .75}) {
		const Mean dry = MeanOf(none, left, .1, left + .2, .9), beside = MeanOf(wet, left, .1, left + .2, .9);
		CHECK(std::fabs(dry.Sum() - beside.Sum()) < 1.0);
	}
	// Over it and under it too. It hangs in the air, so its bottom shows from below.
	const Mean below = MeanOf(look("box-below", {3, -5.5f, 3}, {0, -1, -4}), .45, .4, .55, .5);
	scene.Store.GetMutable<scene::WaterBody>(box)->Enabled = false;
	const Mean belowDry = MeanOf(look("box-below-none", {3, -5.5f, 3}, {0, -1, -4}), .45, .4, .55, .5);
	scene.Store.GetMutable<scene::WaterBody>(box)->Enabled = true;
	CHECK(std::fabs(below.Red - belowDry.Red) + std::fabs(below.Blue - belowDry.Blue) > 4.0);
	look("box-above", {2, 6, 3}, middle);

	// From inside, the floor and the post outside are seen through the water up to its side alone.
	const uint64_t before = work[RenderCounter::WaterUnderwaterViews];
	const test::CapturedImage inside = look("box-inside", {0, 0, -2.5f}, {0.3f, -0.2f, -12});
	CHECK(work[RenderCounter::WaterUnderwaterViews] == before + 1);
	scene.Store.GetMutable<scene::WaterBody>(box)->Size.Z = 40.0f;
	const test::CapturedImage deep = look("box-inside-long", {0, 0, -2.5f}, {0.3f, -0.2f, -12});
	const Mean near = MeanOf(inside, .5, .4, .6, .6), far = MeanOf(deep, .5, .4, .6, .6);
	CHECK(far.Red / far.Blue < 0.9 * near.Red / near.Blue);

	// Another box behind the first shows through it, and so does a lake under both.
	scene.Store.GetMutable<scene::WaterBody>(box)->Size.Z = 4.0f;
	const ecs::Entity other = scene.Store.CreateInstance(scene::WaterVolumeClass(), "Other");
	REQUIRE(scene.Store.SetParent(other, scene.Workspace));
	scene.Store.GetMutable<scene::WaterBody>(other)->Size = {6, 2.5f, 3};
	scene.Store.GetMutable<scene::WaterAppearance>(other)->Colour = {0.6f, 0.05f, 0.05f};
	scene.Store.GetMutable<scene::WaterAppearance>(other)->Turbidity = 0.9f;
	scene.Store.GetMutable<scene::Transform>(other)->Frame.Position = {0, 0, -9};
	const Mean through = MeanOf(look("box-two", front, middle), .45, .45, .52, .52);
	const Mean alone = MeanOf(wet, .45, .45, .52, .52);
	CHECK(through.Red / through.Blue > 1.2 * alone.Red / alone.Blue);
	scene.Add(scene::WaterShape::Rectangle, {60, 3, 60});
	scene.Store.GetMutable<scene::Transform>(box)->Frame.Position = {0, 1.5f, -4};
	look("box-over-lake", {4, 5, 7}, {0, 0, -4});
}

TEST_CASE("the net of a box of water lies on the ground in it alone", "[render][gpu][water][.]") {
	Scene scene;
	scene.Rows[1].Frame.Position = {0, 0, 500};
	scene.Seen.Lighting.Direction = Vector3{0.2f, -1.0f, 0.1f}.Unit();
	const ecs::Entity box = scene.Store.CreateInstance(scene::WaterVolumeClass(), "Box");
	REQUIRE(scene.Store.SetParent(box, scene.Workspace));
	scene.Store.GetMutable<scene::WaterBody>(box)->Size = {4, 4, 4};
	scene.Store.GetMutable<scene::Transform>(box)->Frame.Position = {0, 1.5f, -4};
	const float thick = scene.Rows[0].HalfExtent.Y;
	const Vector3 middle{0, 0.5f, -4};
	const std::array<std::pair<const char *, Vector3>, 3> eyes{
		{{"side", {1.5f, 3.0f, 2}}, {"top", {2, 8, 1}}, {"inside", {0.8f, 2.6f, -2.6f}}}
	};
	// How much the box's own net changes of each view, with the ground's top at `floor`.
	const auto shares = [&](const std::string &name, float floor) {
		std::array<double, 3> found{};
		scene.Rows[0].Frame.Position = {0, floor - thick, 0};
		for (size_t index = 0; index < eyes.size(); ++index) {
			scene.Seen.CameraFrame = core::CFrame::LookAt(eyes[index].second, middle);
			const auto draw = [&](float caustics) {
				scene.Store.GetMutable<scene::WaterAppearance>(box)->Caustics = caustics;
				scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
				return scene.Draw((name + "-" + eyes[index].first + (caustics > 0.0f ? "" : "-off")).c_str());
			};
			found[index] = Apart(draw(1.0f), draw(0.0f));
		}
		return found;
	};
	// Its bottom is at -0.5. Ground under that has no net, and ground that reaches into it has.
	for (const double share : shares("net-floor-under", -2.0f))
		CHECK(share == 0.0);
	for (const double share : shares("net-floor-raised", 0.5f))
		CHECK(share > 0.3);
	// The top of a lake in it hides the ground, and is none.
	scene.Add(scene::WaterShape::Rectangle, {60, 3, 60});
	const std::array<double, 3> lake = shares("net-lake", -2.0f);
	CHECK(lake[0] == 0.0);
	CHECK(lake[1] == 0.0);
}

TEST_CASE("sunlight falls through the waves in a net", "[render][gpu][water][.]") {
	Scene scene;
	scene.Rows[0].Frame.Position = {0, -2.0f, 0};
	scene.Rows[1].Frame.Position = {0, 0, 500};
	scene.Seen.Lighting.Direction = Vector3{0.2f, -1.0f, 0.1f}.Unit();
	const ecs::Entity pool = scene.Add(scene::WaterShape::Rectangle, {60, 3, 60});
	auto *waves = scene.Store.GetMutable<scene::WaterWaves>(pool);
	waves->Height = 0.0f;
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(pool);
	look->Foam = 0.0f;
	look->Turbidity = 0.0f;
	look->Absorption = {0.0f, 0.0f, 0.0f};
	look->Roughness = 0.0f;
	look->Refraction = 0.0f;
	const auto draw = [&](const char *name, float caustics, float sun) {
		look->Caustics = caustics;
		scene.Seen.Lighting.Direct = {sun, sun, sun};
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		return scene.Draw(name);
	};
	// From above, and from under the surface.
	const std::array eyes{
		core::CFrame::LookAt({0, 4, 0}, {0, 0, -0.5f}), core::CFrame::LookAt({0, -0.4f, 0}, {0, -1.5f, -1.5f})
	};
	for (const core::CFrame &eye : eyes) {
		scene.Seen.CameraFrame = eye;
		INFO("eye at " << eye.Position.Y);
		const test::CapturedImage plain = draw("plain", 0.0f, 0.4f), net = draw("net", 1.0f, 0.4f);
		CHECK(Apart(plain, net) > 3.0);
		// Threads are brighter than even light and the ground between them is darker, and no
		// light is made or lost on the whole.
		const double before = MeanOf(plain, 0, 0, 1, 1).Sum(), after = MeanOf(net, 0, 0, 1, 1).Sum();
		CAPTURE(before, after);
		CHECK(std::abs(after - before) < 0.1 * before);
		CHECK(Apart(draw("stronger", 2.0f, 0.4f), plain) > 1.3 * Apart(net, plain));
		// The waves move, and the net with them.
		for (int tick = 0; tick < 20; tick++)
			scene.Store.AdvanceTick(1.0f / 30.0f);
		CHECK(Apart(draw("later", 1.0f, 0.4f), net) > 1.0);
		// The sky alone makes none.
		CHECK(Apart(draw("dark", 1.0f, 0.0f), draw("dark-plain", 0.0f, 0.0f)) == 0.0);
	}
}

// Places on a planet: which way is up there, and which way everything else faces.
const std::array<std::pair<const char *, core::CFrame>, 5> ROUND_PLACES{{
	{"top", core::CFrame()},
	{"far side", core::CFrame::Angles(3.1f, 0.0f, 0.0f)},
	{"flank", core::CFrame::Angles(0.0f, 0.0f, 1.57f)},
	{"other flank", core::CFrame::Angles(-1.4f, 0.0f, 0.3f)},
	{"between", core::CFrame::Angles(0.9f, 0.4f, -2.1f)},
}};

// The water of a planet is drawn as if up were Y. The sky it mirrors is the world's.
TEST_CASE("a calm round sea looks the same wherever on its planet", "[render][gpu][water][planets][.]") {
	Scene scene;
	const ecs::Entity planet =
		scene.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Planet");
	auto *ball = scene.Store.GetMutable<scene::TerrainPlanet>(planet);
	ball->Radius = 20'000;
	ball->HasSea = true;
	REQUIRE(scene.Store.SetParent(planet, scene::TerrainInstanceOf(scene.Store)));
	const ecs::Entity sea = scene.Add(scene::WaterShape::Ocean, {1, 50, 1});
	scene.Store.GetMutable<scene::WaterWaves>(sea)->Height = 0.0f;
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(sea);
	// Ripples run another way at each place.
	look->Ripples = look->Foam = look->Caustics = 0.0f;
	const std::array<std::pair<const char *, core::CFrame>, 2> eyes{{
		{"flat", core::CFrame::LookAt({0, 3, 6}, {0, 0, -8})},
		{"steep", core::CFrame::LookAt({2, 9, 2}, {0, 0, -6})},
	}};
	std::array<test::CapturedImage, 2> top;
	for (const auto &[place, turn] : ROUND_PLACES) {
		INFO(place);
		ball->Position = turn.VectorToWorldSpace({0, -ball->Radius, 0});
		scene.Seen.Lighting.EnvironmentState.Planets = scene::LocalPlanetsOf(scene.Store);
		scene.Seen.Lighting.Direction = turn.VectorToWorldSpace(Vector3{0.6f, -0.5f, 0.7f}.Unit());
		scene.Rows[0].Frame = turn * core::CFrame(Vector3{0, -3.5f, 0});
		scene.Rows[1].Frame = turn * core::CFrame(Vector3{0, 0, -8});
		for (size_t eye = 0; eye < eyes.size(); ++eye) {
			INFO(eyes[eye].first);
			scene.Seen.CameraFrame = turn * eyes[eye].second;
			scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
			const test::CapturedImage here =
				scene.Draw((std::string("round calm ") + place + " " + eyes[eye].first).c_str());
			if (place == ROUND_PLACES[0].first) top[eye] = here;
			const double apart = Apart(here, top[eye]);
			CAPTURE(apart);
			CHECK(apart < 1.0);
		}
	}
}

// Whoever comes up in half a metre of still water at the world's zero sees sand over them, and no dark deep.
//
// @param turn Takes up to where it is there.
static void
CheckMirrorsBed(Scene &scene, ecs::Entity water, const core::CFrame &turn, const std::string &place) {
	INFO(place);
	scene.Store.GetMutable<scene::WaterWaves>(water)->Height = 0.0f;
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(water);
	look->Ripples = look->Foam = look->Caustics = 0.0f;
	scene.Seen.Lighting.Direction = turn.VectorToWorldSpace(Vector3{0.2f, -1.0f, 0.1f}.Unit());
	scene.Seen.CameraFrame = turn * core::CFrame::LookAt({0, -0.25f, 0}, {0, -0.25f, -8});
	scene.Rows[1].Frame = turn * core::CFrame(Vector3{0, 0, 500});
	const auto draw = [&](float deep, float tint) {
		scene.Rows[0].Frame = turn * core::CFrame(Vector3{0, -deep - 0.5f, 0});
		scene.Rows[0].Tint = {tint, tint, tint};
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		const test::CapturedImage image =
			scene.Draw(("under " + place + " " + std::to_string(deep) + " " + std::to_string(tint)).c_str());
		// Rays that rise by 14 to 27 degrees: the surface close by, too flat to look out through.
		return MeanOf(image, 0.3, 0.05, 0.7, 0.25).Sum();
	};
	const double sand = draw(0.6f, 0.9f), mud = draw(0.6f, 0.02f);
	const double farSand = draw(40.0f, 0.9f), farMud = draw(40.0f, 0.02f);
	CAPTURE(sand, mud, farSand, farMud);
	CHECK(sand > 1.3 * mud);
	CHECK(std::abs(farSand - farMud) < 6.0);
}

TEST_CASE(
	"the surface of shallow round water mirrors the bed from below", "[render][gpu][water][planets][.]"
) {
	Scene scene;
	const ecs::Entity planet =
		scene.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Planet");
	auto *ball = scene.Store.GetMutable<scene::TerrainPlanet>(planet);
	ball->Radius = 20'000;
	ball->HasSea = true;
	REQUIRE(scene.Store.SetParent(planet, scene::TerrainInstanceOf(scene.Store)));
	const ecs::Entity sea = scene.Add(scene::WaterShape::Ocean, {1, 100, 1});
	for (const auto &[place, turn] : ROUND_PLACES) {
		ball->Position = turn.VectorToWorldSpace({0, -ball->Radius, 0});
		scene.Seen.Lighting.EnvironmentState.Planets = scene::LocalPlanetsOf(scene.Store);
		CheckMirrorsBed(scene, sea, turn, place);
	}
}

TEST_CASE("the surface of shallow flat water mirrors the bed from below", "[render][gpu][water][.]") {
	for (const auto &[name, shape] :
		 {std::pair("sea", scene::WaterShape::Ocean),
		  std::pair("pool", scene::WaterShape::Rectangle),
		  std::pair("lake", scene::WaterShape::Ellipse)}) {
		Scene scene;
		CheckMirrorsBed(scene, scene.Add(shape, {300, 100, 300}), core::CFrame(), name);
	}
}

// Sight through the side of a long block of water goes to and fro between its walls and comes out far behind.
// Where that place lies in the picture somebody may stand before it, who was copied there once for each turn.
TEST_CASE("one who swims behind the side of a block of water is seen once", "[render][gpu][water][.]") {
	Scene scene;
	const ecs::Entity block = scene.Add(scene::WaterShape::Box, {118, 24, 400});
	scene.Store.GetMutable<scene::WaterWaves>(block)->Height = 0.0f;
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(block);
	look->Ripples = look->Foam = look->Caustics = 0.0f;
	scene.Seen.Lighting.Direction = Vector3{0.0f, -1.0f, 0.01f}.Unit();
	// The side stands 10 m before the eye and the swimmer 3 m behind it, over the floor in the middle of the
	// block.
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, 3, 210}, {0, 3.5f, 197});
	scene.Rows[0].Frame.Position = {0, -0.5f, 100};
	scene.Rows[1].HalfExtent = {0.8f, 1.2f, 0.4f};
	scene.Rows[1].Tint = {1.0f, 0.9f, 0.1f};
	const auto draw = [&](bool swims) {
		scene.Rows[1].Frame.Position = {0, 3.5f, swims ? 197.0f : 500.0f};
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		return scene.Draw(swims ? "block swimmer" : "block empty");
	};
	const test::CapturedImage with = draw(true), without = draw(false);
	size_t own = 0, copies = 0;
	for (uint32_t y = 0; y < HEIGHT; ++y)
		for (uint32_t x = 0; x < WIDTH; ++x) {
			int apart = 0;
			for (uint32_t channel = 0; channel < 3; ++channel)
				apart = std::max(
					apart,
					std::abs(
						std::to_integer<int>(with.Bytes[y * with.RowStrideBytes + x * 4 + channel]) -
						std::to_integer<int>(without.Bytes[y * without.RowStrideBytes + x * 4 + channel])
					)
				);
			if (apart < 12) continue;
			// The swimmer is 21 pixels wide and 29 high in the middle of it, and the shadow lies below.
			const int aside = std::abs(int(x) - int(WIDTH / 2)), over = int(HEIGHT / 2) - int(y);
			++(aside <= 20 && over <= 24 ? own : copies);
		}
	CAPTURE(own, copies);
	CHECK(own > 300);
	CHECK(copies < 20);
}

// The same of the ground under it.
TEST_CASE("the net of a round sea is as strong wherever on its planet", "[render][gpu][water][planets][.]") {
	Scene scene;
	const ecs::Entity planet =
		scene.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Planet");
	auto *ball = scene.Store.GetMutable<scene::TerrainPlanet>(planet);
	ball->Radius = 20'000;
	ball->HasSea = true;
	REQUIRE(scene.Store.SetParent(planet, scene::TerrainInstanceOf(scene.Store)));
	const ecs::Entity sea = scene.Add(scene::WaterShape::Ocean, {1, 50, 1});
	scene.Store.GetMutable<scene::WaterWaves>(sea)->Height = 0.0f;
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(sea);
	look->Foam = look->Turbidity = look->Refraction = look->Roughness = 0.0f;
	look->Absorption = {0.0f, 0.0f, 0.0f};
	scene.Seen.Lighting.Direct = {0.4f, 0.4f, 0.4f};

	const std::array<std::pair<const char *, core::CFrame>, 2> eyes{{
		{"over", core::CFrame::LookAt({0, 4, 0}, {0, 0, -0.5f})},
		{"under", core::CFrame::LookAt({0, -0.4f, 0}, {0, -1.5f, -1.5f})},
	}};
	std::array<double, 2> top{};
	for (const auto &[place, turn] : ROUND_PLACES) {
		INFO(place);
		// The still water is at the world's zero, with the bed 1.5 m under it.
		ball->Position = turn.VectorToWorldSpace({0, -ball->Radius, 0});
		scene.Seen.Lighting.EnvironmentState.Planets = scene::LocalPlanetsOf(scene.Store);
		scene.Seen.Lighting.Direction = turn.VectorToWorldSpace(Vector3{0.2f, -1.0f, 0.1f}.Unit());
		scene.Rows[0].Frame = turn * core::CFrame(Vector3{0, -2.0f, 0});
		scene.Rows[1].Frame = turn * core::CFrame(Vector3{0, 0, 500});
		for (size_t eye = 0; eye < eyes.size(); ++eye) {
			INFO(eyes[eye].first);
			scene.Seen.CameraFrame = turn * eyes[eye].second;
			const auto draw = [&](float caustics) {
				look->Caustics = caustics;
				scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
				return scene.Draw((std::string("round net ") + place + " " + eyes[eye].first +
								   (caustics > 0.0f ? "" : " off"))
									  .c_str());
			};
			const double net = Apart(draw(1.0f), draw(0.0f));
			CAPTURE(net, top[eye]);
			if (place == ROUND_PLACES[0].first) {
				top[eye] = net;
				CHECK(net > 1.0);
			}
			CHECK(net > 0.7 * top[eye]);
			CHECK(net < 1.4 * top[eye]);
		}
	}
}

TEST_CASE(
	"sunlight falls through the waves in a picture, or in lines under them", "[render][gpu][water][.]"
) {
	Scene scene;
	scene.Rows[0].Frame.Position = {0, -2.0f, 0};
	scene.Rows[1].Frame.Position = {0, 0, 500};
	scene.Seen.Lighting.Direction = Vector3{0.02f, -1.0f, 0.01f}.Unit();
	const ecs::Entity pool = scene.Add(scene::WaterShape::Rectangle, {60, 3, 60});
	auto *waves = scene.Store.GetMutable<scene::WaterWaves>(pool);
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(pool);
	auto *pattern = scene.Store.GetMutable<scene::WaterCaustics>(pool);
	look->Foam = look->Turbidity = look->Roughness = look->Refraction = look->Ripples = 0.0f;
	look->Absorption = {0.0f, 0.0f, 0.0f};
	// Stripes along the picture's height, a quarter of them bright: one to a copy.
	assets::TextureData stripes;
	stripes.Width = stripes.Height = 64;
	stripes.Format = assets::TextureFormat::RGBA8_LINEAR;
	for (uint32_t texel = 0; texel < 64 * 64; ++texel)
		for (int channel = 0; channel < 4; ++channel)
			stripes.Pixels.push_back(channel == 3 || texel % 64 < 16 ? std::byte{120} : std::byte{20});
	const core::Name picture("water.stripes");
	REQUIRE(scene.Fixture.Render.AddTexture(picture, stripes));

	const auto draw = [&](const std::string &name, float caustics) {
		look->Caustics = caustics;
		scene.Seen.Lighting.Direct = {0.4f, 0.4f, 0.4f};
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		return scene.Draw(name.c_str());
	};
	// How much the light changes from column to column, and from row to row.
	const auto bands = [](const test::CapturedImage &image) {
		constexpr int PARTS = 32;
		double across = 0.0, down = 0.0;
		for (int part = 1; part < PARTS; part++) {
			const double from = double(part - 1) / PARTS, middle = double(part) / PARTS,
						 to = double(part + 1) / PARTS;
			across +=
				std::abs(MeanOf(image, middle, 0, to, 1).Sum() - MeanOf(image, from, 0, middle, 1).Sum());
			down += std::abs(MeanOf(image, 0, middle, 1, to).Sum() - MeanOf(image, 0, from, 1, middle).Sum());
		}
		return std::pair{across / PARTS, down / PARTS};
	};
	// Straight down from above, and from under the surface.
	const std::array eyes{
		core::CFrame::LookAt({0, 6, 0}, {0, 0, 0}, {0, 0, -1}),
		core::CFrame::LookAt({0, -0.3f, 0}, {0, -1.5f, 0}, {0, 0, -1}),
	};
	for (const core::CFrame &eye : eyes) {
		scene.Seen.CameraFrame = eye;
		const std::string where = eye.Position.Y > 0.0f ? "-above" : "-under";
		INFO("eye" << where);
		waves->Model = scene::WaterWaveModel::Calm;
		*pattern = {};
		const test::CapturedImage plain = draw("plain" + where, 0.0f);
		const double before = MeanOf(plain, 0, 0, 1, 1).Sum();
		pattern->Size = 0.5f;
		pattern->Speed = 0.2f;
		// Without ripples the engine's net is even, and so is a picture that is not here.
		CHECK(Apart(draw("no-net" + where, 1.0f), plain) < 0.05);
		pattern->Map = core::Name("water.not-here");
		CHECK(Apart(draw("not-here" + where, 1.0f), plain) < 0.05);

		pattern->Map = picture;
		const test::CapturedImage own = draw("own" + where, 1.0f);
		auto [across, down] = bands(own);
		CAPTURE(across, down);
		CHECK(Apart(own, plain) > 3.0);
		CHECK(across > 4.0 * down);
		CHECK(std::abs(MeanOf(own, 0, 0, 1, 1).Sum() - before) < 0.1 * before);
		CHECK(Apart(draw("off" + where, 0.0f), plain) < 0.05);
		for (int tick = 0; tick < 30; tick++)
			scene.Store.AdvanceTick(1.0f / 30.0f);
		CHECK(Apart(draw("own-later" + where, 1.0f), own) > 1.0);
		// Lines have no waves to lie under here.
		pattern->Lines = 1.0f;
		CHECK(Apart(draw("calm" + where, 1.0f), plain) < 0.05);

		// One swell along X, and then along Z: both turn with it.
		waves->Model = scene::WaterWaveModel::Swell;
		waves->Height = 0.02f;
		waves->Length = 0.8f;
		waves->Spread = 0.0f;
		waves->Count = 1;
		for (const float direction : {0.0f, 90.0f}) {
			waves->Direction = direction;
			const std::string way = where + (direction > 0.0f ? "-z" : "-x");
			INFO(way);
			for (const float lines : {0.0f, 1.0f}) {
				pattern->Lines = lines;
				const std::string name = (lines > 0.0f ? "lines" : "swell") + way;
				const test::CapturedImage flat = draw(name + "-plain", 0.0f), lit = draw(name, 1.0f);
				const auto [columns, rows] = bands(lit);
				const double even = MeanOf(flat, 0, 0, 1, 1).Sum(), sum = MeanOf(lit, 0, 0, 1, 1).Sum();
				CAPTURE(name, columns, rows, even, sum);
				CHECK(Apart(lit, flat) > 3.0);
				CHECK((direction > 0.0f ? rows : columns) > 2.0 * (direction > 0.0f ? columns : rows));
				CHECK(std::abs(sum - even) < 0.15 * even);
			}
		}
	}
}

TEST_CASE("a shade on murky water has a soft edge", "[render][gpu][water][.]") {
	Scene scene;
	scene.Rows[0].Frame.Position = {0, -20.5f, 0};
	// It hangs left of the middle, over the picture, and shades the water below.
	scene.Rows[1].Frame.Position = {-30, 14, -6};
	scene.Rows[1].HalfExtent = {30, 0.2f, 60};
	scene.Seen.Lighting.Ambient = scene.Seen.Lighting.OutdoorAmbient = {.05f, .05f, .05f};
	scene.Seen.Lighting.Direct = {.8f, .8f, .8f};
	scene.Seen.Lighting.Direction = Vector3{-0.5f, -1.0f, 0.0f}.Unit();
	scene.Seen.CameraFrame = core::CFrame::LookAt({-7, 12, 0}, {-7, 0, -1});
	const ecs::Entity lake = scene.Add(scene::WaterShape::Rectangle, {120, 20, 120});
	scene.Store.GetMutable<scene::WaterWaves>(lake)->Model = scene::WaterWaveModel::Calm;
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(lake);
	look->Colour = {.6f, .7f, .7f};
	look->Absorption = {.02f, .02f, .02f};
	look->Ripples = 0.0f;
	// How bright the picture is from left to right, and how many of the strips lie between
	// the shade and the sun.
	const auto edge = [&](const char *name, float turbidity, double &shade, double &sun) {
		scene.Store.GetMutable<scene::WaterAppearance>(lake)->Turbidity = turbidity;
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		const test::CapturedImage image = scene.Draw(name);
		constexpr int STRIPS = 64;
		std::array<double, STRIPS> bright{};
		for (int strip = 0; strip < STRIPS; strip++)
			bright[strip] = MeanOf(image, double(strip) / STRIPS, .3, double(strip + 1) / STRIPS, .7).Sum();
		shade = bright.front();
		sun = bright.back();
		return std::count_if(bright.begin(), bright.end(), [&](double value) {
			return value > shade + 0.1 * (sun - shade) && value < sun - 0.1 * (sun - shade);
		});
	};
	double shade = 0.0, sun = 0.0;
	const auto hard = edge("like milk", 8.0f, shade, sun);
	INFO("like milk: " << shade << " to " << sun << " over " << hard << " strips");
	CHECK(sun > shade * 1.5);
	const auto soft = edge("murky", 0.25f, shade, sun);
	INFO("murky: " << shade << " to " << sun << " over " << soft << " strips");
	CHECK(sun > shade * 1.5);
	CHECK(hard <= 3);
	CHECK(soft >= hard + 4);
}

TEST_CASE("water in the shade does not mirror the sun", "[render][gpu][water][.]") {
	Scene scene;
	const Vector3 toSun = Vector3{0, 0.643f, -0.766f}.Unit();
	const Vector3 eye{0, 3, 6}, meets{0, 0, 6.0f - 3.0f * 0.766f / 0.643f};
	scene.Rows[0].Tint = {.05f, .05f, .05f};
	// High over the picture, between the sun and the water that mirrors it to the eye.
	scene.Rows[1].Frame.Position = meets + toSun * 20.0f;
	scene.Rows[1].HalfExtent = {7, 0.2f, 7};
	scene.Seen.CameraFrame = core::CFrame::LookAt(eye, meets);
	scene.Seen.Lighting.Direct = {.8f, .8f, .8f};
	scene.Seen.Lighting.Direction = toSun * -1.0f;
	scene::Environment &sky = scene.Seen.Lighting.EnvironmentState;
	sky.Skybox = scene::SkyboxSource::Compute;
	const ecs::Entity lake = scene.Add(scene::WaterShape::Rectangle, {60, 6, 60});
	scene.Store.GetMutable<scene::WaterWaves>(lake)->Model = scene::WaterWaveModel::Calm;
	scene.Store.GetMutable<scene::WaterAppearance>(lake)->Ripples = 0.0f;
	// What the sun's disc in the sky adds to the water, beside the middle, where the glitter
	// of the sunlight itself is.
	const auto disc = [&](bool shaded) {
		scene.Rows[1].CastShadow = shaded;
		double with[2];
		for (const bool sun : {false, true}) {
			sky.SkyCompute.SunSize = sun ? 0.025f : 1e-5f;
			scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
			const std::string name =
				std::string(shaded ? "shaded" : "lit") + (sun ? " with a sun" : " without");
			with[sun] = MeanOf(scene.Draw(name.c_str()), .55, .47, .58, .53).Sum();
		}
		return with[1] - with[0];
	};
	const double lit = disc(false), shaded = disc(true);
	INFO("the disc adds " << lit << " in the sun and " << shaded << " in the shade");
	CHECK(lit > 15.0);
	CHECK(std::fabs(shaded) < 0.2 * lit);
}

TEST_CASE("a lamp that is seen glints on the water before it", "[render][gpu][water][.]") {
	Scene scene;
	const Vector3 eye{0, 3, 6}, flame{0, 4, -20};
	const Vector3 meets{0, 0, eye.Z + (flame.Z - eye.Z) * eye.Y / (eye.Y + flame.Y)};
	scene.Rows[0].Tint = {.02f, .02f, .02f};
	scene.Rows[1].HalfExtent = {.8f, .3f, .2f};
	scene.Rows[1].Tint = {.02f, .02f, .02f};
	scene.Seen.CameraFrame = core::CFrame::LookAt(eye, meets);
	scene.Seen.Lighting.Direct = {};
	scene.Seen.Lighting.Ambient = scene.Seen.Lighting.OutdoorAmbient = {.02f, .02f, .02f};
	const ecs::Entity lake = scene.Add(scene::WaterShape::Rectangle, {60, 6, 60});
	scene.Store.GetMutable<scene::WaterWaves>(lake)->Model = scene::WaterWaveModel::Calm;
	SceneLight lamp;
	lamp.Position = flame;
	lamp.Range = 60;
	lamp.Colour = {60, 40, 15};
	// What the lamp adds round the place that mirrors it, with a board in the straight way from
	// the eye to the flame or over both. The way by the water passes under it in either place.
	const auto adds = [&](bool hidden) {
		const float share = 0.6f;
		scene.Rows[1].Frame.Position = eye + (flame - eye) * share + Vector3{0, hidden ? 0.0f : 3.0f, 0};
		double with[2];
		for (const bool lit : {false, true}) {
			scene.Seen.Lights = lit ? std::span<const SceneLight>(&lamp, 1) : std::span<const SceneLight>();
			scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
			const std::string name = std::string(hidden ? "hidden" : "seen") + (lit ? " lamp" : " dark");
			with[lit] = MeanOf(scene.Draw(name.c_str()), .47, .45, .53, .55).Sum();
		}
		return with[1] - with[0];
	};
	const double seen = adds(false), hidden = adds(true);
	INFO("the lamp adds " << seen << " where it is seen and " << hidden << " where it is hidden");
	CHECK(seen > 30.0);
	CHECK(hidden < 0.3 * seen);
}

TEST_CASE("water mirrors and bends nothing where that is refused", "[render][gpu][water][.]") {
	Scene scene;
	const ecs::Entity lake = scene.Add(scene::WaterShape::Rectangle, {60, 3, 60});
	auto &world = scene.Seen.Lighting.RenderFeatures;
	auto &camera = scene.Seen.Camera.RenderFeatures;
	constexpr uint32_t REFLECTIONS = scene::FeatureBit(scene::RenderFeature::Reflections);
	constexpr uint32_t REFRACTION = scene::FeatureBit(scene::RenderFeature::Refraction);
	// The water a board that hangs over it is mirrored in.
	const auto mirrored = [](const test::CapturedImage &image) { return MeanOf(image, .4, .57, .6, .66); };
	scene.Rows[1].CastShadow = false;
	scene.Rows[1].HalfExtent = {3, 1, 0.2f};
	const auto draw = [&](const char *name, bool board) {
		scene.Rows[1].Frame.Position = {0, board ? 2.5f : 500.0f, -10};
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		return scene.Draw(name);
	};
	const auto shows = [&](const char *name) {
		const Mean with = mirrored(draw(name, true)), without = mirrored(draw("no board", false));
		return std::fabs(with.Red - without.Red) + std::fabs(with.Blue - without.Blue);
	};
	const double usual = shows("board");
	world.Disable = REFLECTIONS;
	const double refused = shows("world refuses reflections");
	camera.Enable = REFLECTIONS;
	const double asked = shows("camera asks for them");
	world = camera = {};
	camera.Disable = REFLECTIONS;
	const double unseen = shows("camera refuses reflections");
	INFO("board in the water: " << usual << ", refused " << refused << ", asked " << asked << ", " << unseen);
	CHECK(usual > 3.0);
	CHECK(refused == 0.0);
	CHECK(asked == usual);
	CHECK(unseen == 0.0);

	// Refused, the post in the water stands as straight as in water that bends nothing.
	const auto post = [&](const char *name) {
		scene.Rows[1].HalfExtent = {0.6f, 4, 0.6f};
		scene.Rows[1].Frame.Position = {0, 0, -8};
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		return scene.Draw(name);
	};
	camera = {};
	const test::CapturedImage bent = post("post");
	camera.Disable = REFRACTION;
	const test::CapturedImage straight = post("camera refuses refraction");
	scene.Store.GetMutable<scene::WaterAppearance>(lake)->Refraction = 0.0f;
	camera = {};
	const test::CapturedImage none = post("water without refraction");
	CHECK(Apart(bent, straight) > 0.05);
	CHECK(Apart(straight, none) == 0.0);
}

TEST_CASE("a long river is sent and drawn by the pieces an eye is near", "[render][gpu][water][.]") {
	Scene scene;
	RenderCounterReader work(scene.Fixture.Render);
	scene.Rows[0].HalfExtent = {13000, 0.5f, 200};
	// Twelve kilometres along X, past both ends of what one eye sees.
	const ecs::Entity river = scene.Add(scene::WaterShape::River, {1, 1, 1});
	std::vector<ecs::Entity> points;
	for (int point = 0; point <= 40; point++) {
		points.push_back(scene.Store.CreateInstance(scene::WaterPointClass(), "Point"));
		scene.Store.GetMutable<scene::Transform>(points.back())->Frame.Position = {
			static_cast<float>(point) * 300.0f, 0.0f, 0.0f
		};
		scene.Store.GetMutable<scene::WaterPoint>(points.back())->Width = 12;
		REQUIRE(scene.Store.SetParent(points.back(), river));
	}
	const auto look = [&](float x) {
		scene.Seen.CameraFrame = core::CFrame::LookAt({x, 3, 16}, {x, 0, -8});
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
	};
	// The first frame with any water sends the indices of the lakes' grids too.
	uint64_t grids = sizeof(WaterSectionRow);
	for (const uint32_t side : WATER_GRID_SIDES)
		grids += uint64_t{side} * side * 6 * sizeof(uint32_t);
	const auto sent = [&] { return work[RenderCounter::WaterUploadBytes] - grids; };
	constexpr uint64_t WHOLE = 6000 * sizeof(WaterSectionRow);
	look(100);
	const test::CapturedImage spring = scene.Draw("spring");
	const uint64_t first = sent();
	CHECK(first > WHOLE / 4);
	CHECK(first < WHOLE / 2);
	CHECK(work[RenderCounter::WaterSurfaces] == 1);
	// What is off to the sides is not drawn, and what is drawn is fine only near by.
	const uint64_t triangles = work[RenderCounter::WaterTriangles];
	CHECK(triangles > 1000);
	CHECK(triangles < 40000);

	// The same water from the same place costs nothing to send.
	(void)scene.Draw("again");
	CHECK(sent() == first);
	look(11900);
	const test::CapturedImage mouth = scene.Draw("mouth");
	CHECK(sent() > first + WHOLE / 4);
	CHECK(Apart(spring, mouth) < 4.0);
	// Two eyes this far apart fill the room there was once. After that both are kept.
	look(100);
	const test::CapturedImage back = scene.Draw("back");
	CHECK(Apart(spring, back) < 1.0);
	const uint64_t both = sent();
	look(11900);
	(void)scene.Draw("mouth again");
	look(100);
	(void)scene.Draw("back again");
	CHECK(sent() == both);

	// The bed of the river shows between the banks and the floor beside them.
	const Mean middle = MeanOf(spring, .4, .55, .6, .6), beside = MeanOf(spring, .4, .9, .6, 1.0);
	CHECK(std::fabs(middle.Sum() - beside.Sum()) > 10.0);

	// One point moved: another river, sent again.
	scene.Store.GetMutable<scene::Transform>(points[1])->Frame.Position.Z = 2.0f;
	(void)scene.Draw("moved");
	CHECK(sent() > both);
	CHECK(work[RenderCounter::WaterSurfaces] == 7);
}

TEST_CASE("a shore foams as far as its waves and current wash", "[render][gpu][water][.]") {
	Scene scene;
	// A beach that rises one in five away from the eye and leaves the water at Z -8.
	scene.Rows[0].Frame = core::CFrame{Vector3{0, -0.5f, -8}} * core::CFrame::Angles(0.1974f, 0, 0);
	scene.Rows[0].Tint = {.2f, .2f, .2f};
	scene.Rows[1].Frame.Position = {0, 0, 500};
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, 3, 0}, {0, 0, -7});
	const ecs::Entity lake = scene.Add(scene::WaterShape::Rectangle, {60, 6, 60});
	auto *waves = scene.Store.GetMutable<scene::WaterWaves>(lake);
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(lake);
	const auto white = [&](const char *name) {
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		const test::CapturedImage image = scene.Draw(name);
		size_t count = 0;
		for (uint32_t y = 0; y < image.Height; y++)
			for (uint32_t x = 0; x < image.Width; x++) {
				const std::byte *pixel = image.Bytes.data() + y * image.RowStrideBytes + x * 4;
				count += std::to_integer<int>(pixel[0]) > 200 ? 1 : 0;
			}
		return count;
	};
	waves->Model = scene::WaterWaveModel::Calm;
	look->ShoreFoamDepth = 0.0f;
	const size_t none = white("no foam");
	look->ShoreFoamDepth = 0.35f;
	const size_t calm = white("calm");
	scene.Store.GetMutable<scene::WaterBody>(lake)->Flow = {2.0f, 0, 0};
	const size_t running = white("running");
	scene.Store.GetMutable<scene::WaterBody>(lake)->Flow = {};
	waves->Model = scene::WaterWaveModel::Swell;
	waves->Height = 0.1f;
	const size_t ripple = white("ripple");
	waves->Height = 0.3f;
	const size_t swell = white("swell");
	CAPTURE(none, calm, running, ripple, swell);
	CHECK(calm == none);
	CHECK(running > none + 100);
	CHECK(ripple > none);
	CHECK(swell > ripple * 2);
}

TEST_CASE("a creek that climbs past the eye goes on above its height", "[render][gpu][water][.]") {
	Scene scene;
	// A red bed that rises one in five away from the eye, and thick green water along it.
	scene.Rows[0].Frame = core::CFrame{Vector3{0, -0.5f, -8}} * core::CFrame::Angles(0.1974f, 0, 0);
	scene.Rows[0].Tint = {.9f, .05f, .02f};
	scene.Rows[1].Frame.Position = {0, 0, 500};
	const ecs::Entity creek = scene.Add(scene::WaterShape::River, {1, 1, 1});
	for (const float along : {10.0f, -20.0f, -50.0f, -80.0f}) {
		const ecs::Entity point = scene.Store.CreateInstance(scene::WaterPointClass(), "Point");
		scene.Store.GetMutable<scene::Transform>(point)->Frame.Position = {0, -0.2f * along - 1.0f, along};
		auto *shape = scene.Store.GetMutable<scene::WaterPoint>(point);
		shape->Width = 12;
		shape->Depth = 0.6f;
		REQUIRE(scene.Store.SetParent(point, creek));
	}
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(creek);
	look->Foam = 0;
	look->Turbidity = 1;
	look->Colour = {0.05f, 0.9f, 0.1f};
	// Level with the water 15 m off, which stands in the middle of the picture.
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, 1, 5}, {0, 1, -20});
	const test::CapturedImage image = scene.Draw("uphill");
	const Mean below = MeanOf(image, .45, .52, .55, .56), above = MeanOf(image, .45, .44, .55, .48);
	CAPTURE(below.Red, below.Green, above.Red, above.Green);
	CHECK(below.Green > below.Red);
	CHECK(above.Green > above.Red);
}

TEST_CASE("a river clouds evenly from the feet to a flat glance", "[render][gpu][water][.]") {
	Scene scene;
	// A pale bed one metre under wide, still, tinted water.
	scene.Rows[0].Frame.Position = {0, -1.5f, 0};
	scene.Rows[1].Frame.Position = {0, 0, 500};
	const ecs::Entity river = scene.Add(scene::WaterShape::River, {1, 1, 1});
	std::vector<ecs::Entity> points;
	for (const float along : {40.0f, 0.0f, -40.0f, -80.0f}) {
		const ecs::Entity point = scene.Store.CreateInstance(scene::WaterPointClass(), "Point");
		scene.Store.GetMutable<scene::Transform>(point)->Frame.Position = {0, 0, along};
		auto *shape = scene.Store.GetMutable<scene::WaterPoint>(point);
		shape->Width = 60;
		shape->Depth = 1;
		REQUIRE(scene.Store.SetParent(point, river));
		points.push_back(point);
	}
	scene.Store.GetMutable<scene::WaterWaves>(river)->Height = 0;
	auto *look = scene.Store.GetMutable<scene::WaterAppearance>(river);
	look->Foam = 0;
	look->Turbidity = 0.3f;
	look->Colour = {0.02f, 0.3f, 0.3f};
	// The net of sunlight on the bed is brighter in one row than in the next.
	look->Caustics = 0;
	// The straight line to the bed is seven metres long in the water 10.5 m off, and longer
	// beyond. The light that comes from there is bent and has at most one and a half to go.
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, 1.5f, 0}, {0, 0, -9});
	const test::CapturedImage image = scene.Draw("glance");
	double steepest = 0, before = -1;
	uint32_t where = 0;
	for (uint32_t row = HEIGHT * 2 / 5; row < HEIGHT * 4 / 5; row++) {
		const double red = MeanOf(image, .3, (row + .01) / HEIGHT, .7, (row + .99) / HEIGHT).Red;
		if (before >= 0 && std::fabs(red - before) > steepest) {
			steepest = std::fabs(red - before);
			where = row;
		}
		before = red;
	}
	CAPTURE(steepest, where);
	CHECK(steepest < 5.0);

	// Six metres of the same water do hide the bed.
	const double shallow = MeanOf(image, .3, .5, .7, .6).Red;
	scene.Rows[0].Frame.Position = {0, -6.5f, 0};
	for (const ecs::Entity point : points)
		scene.Store.GetMutable<scene::WaterPoint>(point)->Depth = 6;
	scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
	const double deep = MeanOf(scene.Draw("deep glance"), .3, .5, .7, .6).Red;
	CAPTURE(shallow, deep);
	CHECK(deep < shallow * 0.6);
}

TEST_CASE("water that knows where only sky is mirrors what it would by looking", "[render][gpu][water][.]") {
	Scene scene;
	const ecs::Entity lake = scene.Add(scene::WaterShape::Rectangle, {900, 3, 900});
	scene.Rows[1].CastShadow = false;
	WaterResources *water = nullptr;
	const auto both = [&](const std::string &name, Vector3 board, Vector3 eye, Vector3 to) {
		scene.Rows[1].Frame.Position = board;
		scene.Seen.CameraFrame = core::CFrame::LookAt(eye, to);
		const auto draw = [&](const std::string &file) {
			scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
			return scene.Draw(file.c_str());
		};
		const test::CapturedImage told = draw(name + " told");
		water = RendererAccess::State(scene.Fixture.Render)->Water.get();
		CHECK(water->SolidsKnown);
		SDL_GPUComputePipeline *const kept = std::exchange(water->CountSolids, nullptr);
		const test::CapturedImage looked = draw(name + " looked");
		CHECK_FALSE(water->SolidsKnown);
		water->CountSolids = kept;
		INFO(name);
		CHECK(told.Bytes == looked.Bytes);
	};
	// The floor under the water goes on to either side of the picture.
	scene.Rows[1].HalfExtent = {3, 1, 0.2f};
	both("a board ahead", {0, 2.5f, -10}, {0, 3, 6}, {0, 1, -10});
	both("a board aside", {9, 1.5f, -12}, {0, 3, 6}, {0, 1, -10});
	both("from high up", {4, 2, -20}, {0, 40, 30}, {0, 0, -40});
	both("a thin mast far off", {-30, 2, -200}, {0, 2, 6}, {0, 1, -40});
	both("over the eye", {0, 6, 4}, {0, 2, 6}, {0, 1.5f, -10});
	both("leaning", {-5, 3, -14}, {0, 5, 6}, {3, 2, -4});

	// The sea of a planet of 20 km, whose water is found behind each pixel from 1.5 km off.
	scene.Store.DestroyInstance(lake);
	const ecs::Entity planet =
		scene.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Planet");
	auto *ball = scene.Store.GetMutable<scene::TerrainPlanet>(planet);
	ball->Radius = 20'000;
	ball->Position = {0, -20'000, 0};
	ball->HasSea = true;
	REQUIRE(scene.Store.SetParent(planet, scene::TerrainInstanceOf(scene.Store)));
	both("a board in a sea", {0, 2.5f, -10}, {0, 3, 6}, {0, 1, -10});
	REQUIRE(!water->Worlds.empty());
	CHECK(water->Worlds.begin()->second.Round != nullptr);
	both("a mast in a sea", {-30, 2, -200}, {0, 2, 6}, {0, 1, -40});
	both("a sea from high up", {4, 2, -20}, {0, 60, 30}, {0, 0, -400});
	// The floor lies little deeper than the lowest wave, and the eye no higher than the highest.
	both("a board from among the waves", {3, 1.5f, -12}, {0, 0.9f, 6}, {0, 0.7f, -10});
}

TEST_CASE("a lake mirrors the fall behind it, and what a stone hides is no sky", "[render][gpu][water][.]") {
	Scene scene;
	scene.Add(scene::WaterShape::Rectangle, {60, 3, 60});
	const ecs::Entity river = scene.Add(scene::WaterShape::River, {1, 1, 1});
	for (const Vector3 &place :
		 {Vector3{0, 8.01f, -30}, Vector3{0, 8, -14}, Vector3{0, 0.1f, -13}, Vector3{0, 0.09f, -11}}) {
		const ecs::Entity point = scene.Store.CreateInstance(scene::WaterPointClass(), "Point");
		scene.Store.GetMutable<scene::Transform>(point)->Frame.Position = place;
		auto *shape = scene.Store.GetMutable<scene::WaterPoint>(point);
		shape->Width = 6;
		shape->Depth = 0.3f;
		REQUIRE(scene.Store.SetParent(point, river));
	}
	// Dark rock two metres behind it.
	scene.Rows[1].Frame.Position = {0, 4, -17};
	scene.Rows[1].HalfExtent = {40, 8, 1};
	scene.Rows[1].Tint = {.05f, .05f, .05f};
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, 2, 6}, {0, 2, -13});
	const auto draw = [&](const char *name, float foam) {
		scene.Store.GetMutable<scene::WaterAppearance>(river)->Foam = foam;
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		return scene.Draw(name);
	};
	// The water 7 m before the eye mirrors the fall 3.4 m over its foot.
	const auto below = [](const test::CapturedImage &image) { return MeanOf(image, .46, .7, .54, .8).Sum(); };
	const auto off = [](const test::CapturedImage &image) { return MeanOf(image, .1, .7, .18, .8).Sum(); };
	const test::CapturedImage white = draw("white fall", 1.0f), clear = draw("clear fall", 0.0f);
	const double streak = below(white) - below(clear), aside = off(white) - off(clear);
	scene.Seen.Camera.RenderFeatures.Disable = scene::FeatureBit(scene::RenderFeature::Reflections);
	const double refused = below(draw("white, unmirrored", 1.0f)) - below(draw("clear, unmirrored", 0.0f));
	CAPTURE(streak, aside, refused);
	CHECK(streak > 40.0);
	CHECK(std::fabs(aside) < 3.0);
	CHECK(std::fabs(refused) < 3.0);

	// A stone hangs over the water before a wall of its colour. What the water under it mirrors passes
	// the wall where the stone hides that, 11 m on and between two steps of the ray. It mirrors what
	// the water beside it does, and not the sky.
	scene.Seen.Camera.RenderFeatures = {};
	scene.Store.DestroyInstance(river);
	scene.Rows[0].Frame.Position = {0, 4, -28};
	scene.Rows[0].HalfExtent = {90, 40, 1};
	scene.Rows[0].Tint = {.05f, .05f, .05f};
	scene.Rows[1].Frame.Position = {0, 1.2f, -14.2f};
	scene.Rows[1].HalfExtent = {2, 0.8f, 0.5f};
	scene.Seen.CameraFrame = core::CFrame::LookAt({0, 1.7f, 2}, {0, 0.2f, -14.2f});
	scene.Seen.Camera.FieldOfViewRadians = 0.25f;
	scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
	const test::CapturedImage stone = scene.Draw("stone");
	const double beside = MeanOf(stone, .05, .47, .15, .53).Sum(),
				 under = MeanOf(stone, .3, .47, .7, .53).Sum();
	CAPTURE(beside, under);
	CHECK(std::fabs(under - beside) < 25.0);
}

TEST_CASE("two falls beside each other have streaks of their own", "[render][gpu][water][.]") {
	Scene scene;
	scene.Rows[0].Frame.Position = {0, -60, 0};
	// Dark rock behind both.
	scene.Rows[1].Frame.Position = {0, 4, -17};
	scene.Rows[1].HalfExtent = {80, 12, 1};
	scene.Rows[1].Tint = {.05f, .05f, .05f};
	constexpr float APART = 40.0f;
	for (const float x : {0.0f, APART}) {
		const ecs::Entity river = scene.Add(scene::WaterShape::River, {1, 1, 1});
		for (const Vector3 &place : {Vector3{x, 8.01f, -30}, Vector3{x, 8, -14}, Vector3{x, 0, -13}}) {
			const ecs::Entity point = scene.Store.CreateInstance(scene::WaterPointClass(), "Point");
			scene.Store.GetMutable<scene::Transform>(point)->Frame.Position = place;
			auto *shape = scene.Store.GetMutable<scene::WaterPoint>(point);
			shape->Width = 6;
			shape->Depth = 0.1f;
			REQUIRE(scene.Store.SetParent(point, river));
		}
	}
	const auto draw = [&](const char *name, float x) {
		scene.Seen.CameraFrame = core::CFrame::LookAt({x, 4, -4}, {x, 4, -13});
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		return scene.Draw(name);
	};
	const test::CapturedImage one = draw("one fall", 0.0f), again = draw("the same", 0.0f),
							  other = draw("its neighbour", APART);
	const double same = Apart(one, again), apart = Apart(one, other);
	CAPTURE(same, apart);
	CHECK(apart > 4.0);
	CHECK(apart > 8.0 * same);

	// Each strand is round: the sun from the left lights other sides of it than the sun from the right does.
	// The sheet as a whole is round too, so a column of pixels is held against the two beside it.
	const auto sunFrom = [&](const char *name, float x) {
		scene.Seen.Lighting.Ambient = scene.Seen.Lighting.OutdoorAmbient = {.05f, .05f, .05f};
		scene.Seen.Lighting.Direct = {.8f, .8f, .8f};
		scene.Seen.Lighting.Direction = Vector3{-x, -0.5f, -0.5f}.Unit();
		return draw(name, 0.0f);
	};
	const test::CapturedImage left = sunFrom("sun from the left", -1.0f),
							  right = sunFrom("sun from the right", 1.0f);
	const auto turns = [&](uint32_t column) {
		const double from = double(column) / WIDTH, to = double(column + 1) / WIDTH;
		return MeanOf(left, from, .5, to, .65).Blue - MeanOf(right, from, .5, to, .65).Blue;
	};
	double sides = 0.0;
	const uint32_t first = WIDTH * 35 / 100, last = WIDTH * 65 / 100;
	for (uint32_t column = first; column < last; column++)
		sides += std::fabs(turns(column) - 0.5 * (turns(column - 1) + turns(column + 1))) / (last - first);
	CAPTURE(sides);
	CHECK(sides > 5.0);
}

TEST_CASE(
	"a fall leaves its lip clear, whitens as it tears and foams at the foot", "[render][gpu][water][.]"
) {
	Scene scene;
	scene.Rows[0].Frame.Position = {0, -0.5f, 0};
	scene.Rows[0].HalfExtent = {200, 0.5f, 200};
	scene.Rows[0].Tint = {.25f, .25f, .25f};
	// The rock behind it, two metres from the water, bright red.
	scene.Rows[1].Frame.Position = {0, 4, -23};
	scene.Rows[1].HalfExtent = {12, 4, 1};
	scene.Rows[1].Tint = {.9f, .1f, .05f};
	const ecs::Entity river = scene.Add(scene::WaterShape::River, {1, 1, 1});
	std::vector<ecs::Entity> points;
	for (const Vector3 &place :
		 {Vector3{0, 9.01f, -40},
		  Vector3{0, 9, -20},
		  Vector3{0, 1, -19},
		  Vector3{0, 1, -9},
		  Vector3{0, 1, 60}}) {
		const ecs::Entity point = scene.Store.CreateInstance(scene::WaterPointClass(), "Point");
		scene.Store.GetMutable<scene::Transform>(point)->Frame.Position = place;
		auto *shape = scene.Store.GetMutable<scene::WaterPoint>(point);
		shape->Width = 10;
		shape->Depth = 0.4f;
		REQUIRE(scene.Store.SetParent(point, river));
		points.push_back(point);
	}
	const auto look = [&](const Vector3 &eye, const Vector3 &at, float foam, const char *name) {
		scene.Seen.CameraFrame = core::CFrame::LookAt(eye, at);
		scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		scene.Store.GetMutable<scene::WaterAppearance>(river)->Foam = foam;
		return scene.Draw(name);
	};
	// Level with the middle of the fall, 19 m off it, so a metre is a share of 0.048.
	const Vector3 eye{0, 5, 0}, middle{0, 5, -19};
	const test::CapturedImage fall = look(eye, middle, 1.0f, "fall"),
							  clear = look(eye, middle, 0.0f, "fall without foam");
	const auto whitened = [&](float y) {
		const double row = 0.5 - (y - 5.0) * 0.048;
		return MeanOf(fall, .42, row - .02, .58, row + .02).Blue -
			   MeanOf(clear, .42, row - .02, .58, row + .02).Blue;
	};
	const double lip = whitened(8.75f), half = whitened(5.0f), low = whitened(2.5f);
	CAPTURE(lip, half, low);
	CHECK(lip < half * 0.2);
	CHECK(half > 60.0);
	// Further down it is in strands, and thin between them.
	CHECK(low < half);
	CHECK(low > 30.0);
	// The rock shows between the strands, so the sheet is not one white.
	double least = 255, most = 0;
	for (int column = 0; column < 40; column++) {
		const double left = .40 + .005 * column;
		const double blue = MeanOf(fall, left, .58, left + .005, .62).Blue;
		least = std::min(least, blue);
		most = std::max(most, blue);
	}
	CAPTURE(least, most);
	CHECK(most > least + 25.0);
	// None of them ends in the air: low down there is some water in every part of the sheet.
	double thinnest = 255;
	for (int column = 0; column < 40; column++) {
		const double left = .40 + .005 * column;
		thinnest = std::min(
			thinnest,
			MeanOf(fall, left, .61, left + .005, .63).Blue - MeanOf(clear, left, .61, left + .005, .63).Blue
		);
	}
	CAPTURE(thinnest);
	CHECK(thinnest > 15.0);

	// A thin sheet is white from the edge on, where the rock of the lip stirs all of it.
	for (const ecs::Entity point : points)
		scene.Store.GetMutable<scene::WaterPoint>(point)->Depth = 0.08f;
	const test::CapturedImage film = look(eye, middle, 1.0f, "thin fall"),
							  bare = look(eye, middle, 0.0f, "thin fall without foam");
	// The first hand under the edge.
	const double thin = MeanOf(film, .42, .312, .58, .318).Blue - MeanOf(bare, .42, .312, .58, .318).Blue;
	CAPTURE(thin);
	CHECK(thin > lip + 30.0);
	for (const ecs::Entity point : points)
		scene.Store.GetMutable<scene::WaterPoint>(point)->Depth = 0.4f;

	// Rock right behind it, at the same height as the water in front of it, does not make a
	// thin film of the sheet.
	scene.Rows[1].Frame.Position = {0, 4, -20.8f};
	const test::CapturedImage close = look(eye, middle, 1.0f, "fall close to its rock");
	for (const float y : {6.5f, 5.0f, 3.5f}) {
		const double row = 0.5 - (y - 5.0) * 0.048;
		const double there = MeanOf(close, .42, row - .02, .58, row + .02).Blue,
					 before = MeanOf(fall, .42, row - .02, .58, row + .02).Blue;
		CAPTURE(y, there, before);
		CHECK(there > before * 0.8);
	}

	// From below the lip the bending water is seen from outside, against what lies far behind
	// it: neither the mirror a diver sees overhead nor as deep as the way to the far side.
	const scene::DrawInstance rock = scene.Rows[1];
	const float opening = scene.Seen.Camera.FieldOfViewRadians;
	scene.Rows[1].Frame.Position = {0, 0, -80};
	scene.Rows[1].HalfExtent = {90, 60, 1};
	scene.Rows[1].Tint = {.9f, .9f, .9f};
	scene.Seen.Camera.FieldOfViewRadians = 0.25f;
	const test::CapturedImage below = look({0, 6, -12}, {0, 8.6f, -19.8f}, 0.0f, "lip from below");
	const double behind = MeanOf(below, .3, .05, .7, .2).Sum();
	double darkest = 765;
	for (double row = .36; row < .55; row += .02)
		darkest = std::min(darkest, MeanOf(below, .3, row, .7, row + .02).Sum());
	CAPTURE(behind, darkest);
	CHECK(behind > 200.0);
	CHECK(darkest > behind * 0.6);
	scene.Rows[1] = rock;
	scene.Seen.Camera.FieldOfViewRadians = opening;

	// Straight down on the water: where the fall lands, where its foam floats off in strings,
	// and further on.
	const auto foamAt = [&](float z, const char *name) {
		const Vector3 above{0, 9, z}, below{0, 1, z - 0.5f};
		const test::CapturedImage with = look(above, below, 1.0f, name),
								  without = look(above, below, 0.0f, name);
		return MeanOf(with, .4, .4, .6, .6).Sum() - MeanOf(without, .4, .4, .6, .6).Sum();
	};
	const double foot = foamAt(-17.2f, "foot"), strings = foamAt(-15, "strings"),
				 further = foamAt(-3, "further"), gone = foamAt(40, "gone");
	CAPTURE(foot, strings, further, gone);
	CHECK(foot > strings + 40.0);
	CHECK(strings > further + 5.0);
	CHECK(further > gone);
	CHECK(std::fabs(gone) < 3.0);

	// From under the lip, against a wall far behind, the top edge of the water hangs lower in
	// the middle than at the banks: 0.21 m by the depth of 0.4 m, seen from 14 m.
	scene.Rows[1].Frame.Position = {0, 0, -80};
	scene.Rows[1].HalfExtent = {90, 60, 1};
	scene.Rows[1].Tint = {.9f, .9f, .9f};
	scene.Seen.Camera.FieldOfViewRadians = 0.42f;
	scene.Store.GetMutable<scene::WaterWaves>(river)->Height = 0;
	const test::CapturedImage hung = look({0, 5, -6}, {0, 8.6f, -20}, 1.0f, "top edge");
	scene.Store.DestroyInstance(river);
	scene.Seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
	const test::CapturedImage dry = scene.Draw("no water");
	// Rows of pixels from the top to the first that the water changed. Clear water changes few, so a
	// strip of columns is asked.
	const auto topOf = [&](double column) {
		const auto x = static_cast<uint32_t>(column * WIDTH);
		for (uint32_t y = 0; y < HEIGHT; y++) {
			for (uint32_t beside = x - 4; beside <= x + 4; beside++) {
				int apart = 0;
				for (uint32_t channel = 0; channel < 3; channel++)
					apart += std::abs(
						std::to_integer<int>(hung.Bytes[y * hung.RowStrideBytes + beside * 4 + channel]) -
						std::to_integer<int>(dry.Bytes[y * dry.RowStrideBytes + beside * 4 + channel])
					);
				if (apart > 9) return static_cast<double>(y);
			}
		}
		return static_cast<double>(HEIGHT);
	};
	// 29 pixels a metre there, so 4.9 from the middle to 4.5 m beside it.
	const double inMiddle = topOf(.5), atLeft = topOf(.5 - 4.5 / 10.9), atRight = topOf(.5 + 4.5 / 10.9);
	CAPTURE(inMiddle, atLeft, atRight);
	CHECK(inMiddle < HEIGHT * 0.8);
	CHECK(std::fabs(atLeft - atRight) <= 1.0);
	CHECK(inMiddle - 0.5 * (atLeft + atRight) > 3.0);
	CHECK(inMiddle - 0.5 * (atLeft + atRight) < 7.0);
}

TEST_CASE("each body of water has the wind over it", "[render][gpu][water][.]") {
	Scene scene;
	const auto pond = [&](float x, float heading) {
		const ecs::Entity body = scene.Add(scene::WaterShape::Rectangle, {24, 3, 24});
		scene.Store.GetMutable<scene::Transform>(body)->Frame.Position = {x, 0, 0};
		auto *waves = scene.Store.GetMutable<scene::WaterWaves>(body);
		waves->Model = scene::WaterWaveModel::WindSea;
		waves->WindSpeed = 8.0f;
		waves->Direction = heading;
		return body;
	};
	const ecs::Entity west = pond(-40, 0);
	pond(40, 90);
	const auto winds = [&] {
		REQUIRE(SyncWater(scene.Fixture.Render, scene.Store, WORLD) == 2);
		const auto &bodies = RendererAccess::State(scene.Fixture.Render)->Water->Find(WORLD)->Bodies;
		return std::array{glm::vec2{bodies[0].Row.Wind}, glm::vec2{bodies[1].Row.Wind}};
	};
	// Without weather, the wind each sea is authored with.
	const auto authored = winds();
	CHECK(glm::length(authored[0] - glm::vec2{8, 0}) < 0.001f);
	CHECK(glm::length(authored[1] - glm::vec2{0, 8}) < 0.001f);

	// Calm water has none without clouds, and under them half of what drives them. A sea keeps its own.
	scene.Store.GetMutable<scene::WaterWaves>(west)->Model = scene::WaterWaveModel::Calm;
	CHECK(glm::length(winds()[0]) == 0.0f);
	const ecs::Entity clouds =
		scene.Store.CreateInstance(ecs::Classes::Find(core::Name("CloudCompute")), "Clouds");
	REQUIRE(scene.Store.SetParent(
		clouds, scene::ServiceOf(scene.Store, ecs::Classes::Find(core::Name("Lighting")))
	));
	scene.Store.GetMutable<scene::Clouds>(clouds)->WindSpeed = 10.0f;
	scene.Store.GetMutable<scene::Clouds>(clouds)->WindDirection = {-3.0f, 4.0f};
	const auto under = winds();
	CHECK(glm::length(under[0] - glm::vec2{-3, 4}) < 0.001f);
	CHECK(glm::length(under[1] - glm::vec2{0, 8}) < 0.001f);
	scene.Store.Destroy(clouds);

	// A tornado between the two blows opposite ways over them.
	weather::RegisterWeatherRuntimeComponents();
	const ecs::Entity layer =
		scene.Store.CreateInstance(ecs::Classes::Find(core::Name("WeatherCompute")), "Weather");
	REQUIRE(scene.Store.SetParent(
		layer, scene::ServiceOf(scene.Store, ecs::Classes::Find(core::Name("Lighting")))
	));
	scene.Store.Set(layer, scene::WeatherClock{});
	const ecs::Entity tornado =
		scene.Store.CreateInstance(ecs::Classes::Find(core::Name("WeatherVortex")), "Tornado");
	REQUIRE(scene.Store.SetParent(tornado, layer));
	scene::WeatherVortex vortex;
	vortex.TranslationMetresPerSecond = {};
	scene.Store.Set(tornado, vortex);
	const auto blown = winds();
	INFO("west " << blown[0].x << ", " << blown[0].y << ", east " << blown[1].x << ", " << blown[1].y);
	CHECK(blown[0].y * blown[1].y < 0.0f);
	CHECK(std::fabs(blown[0].y - blown[1].y) > 20.0f);
}
