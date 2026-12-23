// Projected decals on smooth ground: they stay on it whatever detail it is drawn at.

#include "GroundWorld.hpp"

#include <engine/effects/ProjectedDecals.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.terraindecals");

namespace {
	float DecalHills(uint64_t, double x, double z) {
		return float(
			0.8 * std::sin(x / 60.0) * std::cos(z / 50.0) + 0.1 * std::sin(x / 9.0) * std::cos(z / 11.0)
		);
	}
	bool DecalRed(int r, int g, int b) {
		return r > 2 * g + 20 && r > 2 * b + 20;
	}
}

// Far ground has wide cells and lies some way off its true place, more than a shallow
// decal is deep. The lens gets longer with the distance, so a decal that stays whole
// covers as many pixels from everywhere.
TEST_CASE("a decal stays whole on ground of every detail", "[render][terrain][gpu]") {
	GroundWorld world(256, 256);
	scene::RegisterTerrainGenerator(core::Name("terrain_decals.Hills"), DecalHills);
	world.Recipe().Generator = core::Name("terrain_decals.Hills");
	world.Recipe().Enabled = true;
	world.Recipe().VerticalExtent = 20.0f;
	world.Seen.Camera.FarPlane = 8000.0f;
	world.AddLayer("Ground", {.Colour = {0.3f, 0.3f, 0.3f}, .Index = 0});
	// A dug bowl and a cliff.
	REQUIRE(
		scene::EditTerrain(
			world.Store,
			{.Kind = scene::TerrainEditKind::Subtract, .Centre = {40, 12, 100}, .Extent = {12, 12, 12}}
		)
	);
	REQUIRE(
		scene::EditTerrain(
			world.Store,
			{.Shape = scene::TerrainBrushShape::Box, .Centre = {-120, 20, 0}, .Extent = {30, 25, 30}}
		)
	);
	const auto hit = [&](const std::array<double, 3> &from, const core::Vector3 &way) {
		std::array<double, 3> spot{};
		REQUIRE(scene::TerrainHit(scene::TerrainSnapshotOf(world.Store), from, way.Unit(), 400.0, spot));
		return core::Vector3{float(spot[0]), float(spot[1]), float(spot[2])};
	};
	effects::DecalInstance paint;
	paint.Shape = effects::DecalShape::Ellipse;
	paint.Colour = {0.9f, 0.02f, 0.02f};
	paint.Emission = {0, 0, 0};
	effects::DecalFrame decals;
	world.Seen.Decals = &decals;
	core::Vector3 middle, towards;
	const auto place = [&](const core::Vector3 &at, const core::Vector3 &out, const core::Vector3 &size) {
		middle = at;
		towards = (out + core::Vector3{0.05f, 0.35f, 0.1f}).Unit();
		paint.Frame = core::CFrame::LookAt(at, at + out + core::Vector3{0.001f, 0.0f, 0.0f});
		paint.HalfExtent = size * 0.5f;
		decals.Instances = {paint};
		++decals.Revision;
	};
	const auto seen = [&](float away, const char *name) {
		world.Seen.CameraFrame = core::CFrame::LookAt(middle + towards * away, middle);
		world.Seen.Camera.NearPlane = away * 0.05f;
		world.Seen.Camera.FieldOfViewRadians = 2.0f * std::atan(paint.HalfExtent.X * 1.6f / away);
		return Count(
			world.Take((std::string(name) + "-" + std::to_string(int(away)) + ".bmp").c_str()), DecalRed
		);
	};
	const auto stays = [&](const char *name, std::initializer_list<float> distances) {
		seen(20.0f, name);
		world.Settle();
		const size_t near = seen(20.0f, name);
		INFO(name << " near " << near);
		CHECK(near > 18'000);
		for (const float away : distances) {
			seen(away, name);
			world.Settle();
			const size_t far = seen(away, name);
			INFO("at " << away << " " << far);
			CHECK(std::abs(double(far) / double(near) - 1.0) < 0.12);
		}
		return near;
	};
	const core::Vector3 down{0.0f, -1.0f, 0.0f};
	const core::Vector3 slope = hit({25, 200, 10}, down);
	place(slope, core::Vector3{-0.12f, 1.0f, 0.0f}.Unit(), {2.0f, 2.0f, 1.0f});
	(void)stays("decal-slope", {250.0f, 2000.0f});
	place(hit({40, 200, 100}, down), {0.0f, 1.0f, 0.0f}, {8.0f, 8.0f, 3.0f});
	(void)stays("decal-dug", {250.0f, 2000.0f});
	place(hit({-120, 32, 100}, {0.0f, 0.0f, -1.0f}), {0.0f, 0.0f, 1.0f}, {8.0f, 8.0f, 2.0f});
	const size_t near = stays("decal-cliff", {250.0f, 1000.0f});

	// Walking away over the first two changes of detail, with new ground taking the
	// place of old at any moment, nothing of it blinks.
	double least = 1e9, most = 0.0;
	for (float away = 110.0f; away < 420.0f; away += 10.0f) {
		const double share = double(seen(away, "decal-walk")) / double(near);
		least = std::min(least, share), most = std::max(most, share);
	}
	INFO("from " << least << " to " << most << " of the near one");
	CHECK(least > 0.94);
	CHECK(most < 1.06);

	// A mark so wide that three details meet under it has no seam: all of the ground
	// under it is painted.
	place({600.0f, 0.0f, 600.0f}, {0.0f, 1.0f, 0.0f}, {440.0f, 440.0f, 64.0f});
	world.Seen.CameraFrame = core::CFrame::LookAt({600.0f, 130.0f, 370.0f}, {600.0f, 0.0f, 560.0f});
	world.Seen.Camera.NearPlane = 1.0f;
	world.Seen.Camera.FieldOfViewRadians = 1.3f;
	world.Settle();
	const std::vector<uint8_t> pixels = world.Take("decal-seams.bmp");
	const auto painted = [&](const core::Vector3 &at) -> std::optional<bool> {
		const core::Vector3 from = world.Seen.CameraFrame.PointToObjectSpace(at);
		const float reach = std::tan(world.Seen.Camera.FieldOfViewRadians * 0.5f) * -from.Z;
		if (reach <= 0.0f) return std::nullopt;
		const float x = (from.X / reach * 0.5f + 0.5f) * 256.0f, y = (0.5f - from.Y / reach * 0.5f) * 256.0f;
		if (x < 0.0f || y < 0.0f || x >= 256.0f || y >= 256.0f) return std::nullopt;
		const uint8_t *const pixel = pixels.data() + (size_t(y) * 256 + size_t(x)) * 4;
		return DecalRed(pixel[0], pixel[1], pixel[2]);
	};
	size_t looked = 0, bare = 0;
	for (int x = -200; x <= 200; x += 5)
		for (int z = -200; z <= 200; z += 5) {
			if (x * x + z * z > 200 * 200) continue;
			const double east = 600.0 + x, north = 600.0 + z;
			const auto shown = painted({float(east), DecalHills(0, east, north) * 20.0f, float(north)});
			looked += shown ? 1 : 0;
			bare += shown && !*shown ? 1 : 0;
		}
	CHECK(looked > 3'000);
	// A place just over a hilltop has the ground behind it in its pixel.
	CHECK(bare < 5);
}

// Smooth ground is in no draw list, so what a decal may paint has to be told to it apart.
TEST_CASE("a decal asks smooth ground for its tag and its name like any part", "[render][terrain][gpu]") {
	GroundWorld world(240, 240);
	REQUIRE(
		scene::EditTerrain(
			world.Store, {.Shape = scene::TerrainBrushShape::Box, .Centre = {0, -8, 0}, .Extent = {90, 8, 90}}
		)
	);
	world.AddLayer("Ground", {.Colour = {0.3f, 0.3f, 0.3f}, .Index = 0});
	const uint64_t ground = scene::TerrainInstanceOf(world.Store).Id;
	// A crate half under the decal, and a mirror behind it that shows both again.
	std::array<scene::DrawInstance, 2> rows;
	rows[0].Source = 5;
	rows[0].Frame.Position = {1.5f, 0.5f, 0.0f};
	rows[0].HalfExtent = {0.75f, 0.5f, 0.75f};
	rows[0].Tint = {0.3f, 0.3f, 0.3f};
	scene::SurfacePane pane;
	pane.Centre = {0.0f, 3.0f, -5.0f};
	pane.Normal = {0.0f, 0.0f, 1.0f};
	pane.First = {5.0f, 0.0f, 0.0f};
	pane.Second = {0.0f, 3.0f, 0.0f};
	rows[1].Source = 6;
	rows[1].Frame.Position = {0.0f, 3.0f, -5.05f};
	rows[1].HalfExtent = {5.0f, 3.0f, 0.05f};
	rows[1].Surface = 0;
	world.Seen.Instances = rows;
	world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 9.0f, 9.0f}, {0.0f, 1.5f, -2.0f});
	const auto eye = scene::ReflectCamera(pane, world.Seen.CameraFrame, {});
	REQUIRE(eye.Renders);
	SurfaceView surface;
	surface.Frame = eye.Frame;
	surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
	surface.PaneCentre = pane.Centre;
	surface.PaneNormal = pane.Normal;
	surface.PaneFirst = pane.First;
	surface.PaneSecond = pane.Second;
	surface.Width = 480;
	surface.Height = 288;
	world.Seen.Surfaces = {&surface, 1};

	effects::DecalInstance paint;
	paint.Frame = core::CFrame::LookAt({0.0f, 0.5f, 0.0f}, {0.0f, 1.5f, 0.001f});
	paint.HalfExtent = {3.0f, 3.0f, 1.5f};
	paint.Colour = {0.9f, 0.02f, 0.02f};
	paint.Emission = {0, 0, 0};
	effects::DecalFrame decals;
	world.Seen.Decals = &decals;
	uint64_t revision = 0;
	// Whether the ground and the crate are painted, seen straight and in the mirror.
	const auto painted = [&](const char *name) {
		decals.Instances = {paint};
		decals.Revision = ++revision;
		world.Settle();
		const std::vector<uint8_t> pixels = world.Take(name);
		const auto red = [&](const core::Vector3 &from, const core::CFrame &frame, bool mirrored) {
			core::Vector3 at = from;
			// Where the ray to the point behind the glass meets it is where it shows.
			if (mirrored) at.Z = 2.0f * pane.Centre.Z - at.Z;
			const core::Vector3 seen = frame.PointToObjectSpace(at);
			const float reach = std::tan(world.Seen.Camera.FieldOfViewRadians * 0.5f) * -seen.Z;
			const int x = int((seen.X / reach * 0.5f + 0.5f) * 240.0f);
			const int y = int((0.5f - seen.Y / reach * 0.5f) * 240.0f);
			REQUIRE((x >= 0 && y >= 0 && x < 240 && y < 240));
			const uint8_t *const pixel = pixels.data() + (size_t(y) * 240 + size_t(x)) * 4;
			return DecalRed(pixel[0], pixel[1], pixel[2]);
		};
		const core::Vector3 floor{-1.5f, 0.0f, 0.0f}, crate{1.5f, 1.0f, 0.0f};
		const core::CFrame &frame = world.Seen.CameraFrame;
		const std::array shown{
			red(floor, frame, false),
			red(crate, frame, false),
			red(floor, frame, true),
			red(crate, frame, true)
		};
		// What is painted is the same in the glass.
		CHECK(shown[0] == shown[2]);
		CHECK(shown[1] == shown[3]);
		return std::array{shown[0], shown[1]};
	};
	CHECK(painted("ground-asked-none.bmp") == std::array{true, true});
	paint.Receivers = effects::DecalReceivers::ParentOnly;
	paint.Owner = ground;
	CHECK(painted("ground-asked-own.bmp") == std::array{true, false});
	paint.Owner = 5;
	CHECK(painted("ground-asked-crate.bmp") == std::array{false, true});
	paint.Receivers = effects::DecalReceivers::Scenery;
	paint.Owner = 0;

	const core::Name soil("terrain_decals.soil");
	REQUIRE(scene::AddTag(world.Store, scene::TerrainInstanceOf(world.Store), soil));
	const uint64_t bits = world.Store.Resource<scene::TagTable>()->Find(soil);
	REQUIRE(bits != 0);
	paint.ReceiverTags = bits;
	CHECK(painted("ground-asked-tag.bmp") == std::array{true, false});
	paint.ReceiverTags = 0;
	paint.IgnoreTags = bits;
	CHECK(painted("ground-asked-not.bmp") == std::array{false, true});
}
