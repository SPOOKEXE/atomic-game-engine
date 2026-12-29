// An ocean on a small coast, drawn: a beach the waves run up, a wall they stand
// against and the open sea past the box, all in one scene that is made once.

#include "../RenderFixture.hpp"
#include "water/WaterGpu.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/Shores.hpp>
#include <engine/water/WaterStep.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.water-over-shore")
TEST_DEPENDS("engine.water.shores")
TEST_DEPENDS("engine.render.water")

namespace {
	using namespace engine;
	using namespace engine::render;
	using core::Vector3;

	constexpr uint32_t WIDTH = 320, HEIGHT = 180;
	constexpr float TICK = 1.0f / 60.0f;
	// Metres the beach climbs for each along X, and where it is level with the still water.
	constexpr float CLIMB = 0.1f, WATERLINE = 10.0f;

	// A share of the picture, from its top left corner.
	struct Patch {
		double Left, Top, Right, Bottom;
	};

	// How far two pictures are apart over `patch`, in bytes a channel.
	double Apart(const test::CapturedImage &a, const test::CapturedImage &b, const Patch &patch) {
		double total = 0, count = 0;
		for (auto y = static_cast<uint32_t>(patch.Top * HEIGHT); y < patch.Bottom * HEIGHT; y++)
			for (auto x = static_cast<uint32_t>(patch.Left * WIDTH); x < patch.Right * WIDTH; x++)
				for (uint32_t channel = 0; channel < 3; channel++) {
					const uint32_t at = x * 4 + channel;
					total += std::abs(
						std::to_integer<int>(a.Bytes[y * a.RowStrideBytes + at]) -
						std::to_integer<int>(b.Bytes[y * b.RowStrideBytes + at])
					);
					count++;
				}
		return total / count;
	}

	// How light a picture is over `patch`, in bytes a channel: a tenth of its pixels are
	// darker than the first number, half of them than the second, and a tenth is lighter
	// than the third.
	std::array<double, 3> Light(const test::CapturedImage &image, const Patch &patch) {
		std::vector<double> pixels;
		for (auto y = static_cast<uint32_t>(patch.Top * HEIGHT); y < patch.Bottom * HEIGHT; y++)
			for (auto x = static_cast<uint32_t>(patch.Left * WIDTH); x < patch.Right * WIDTH; x++) {
				double pixel = 0;
				for (uint32_t channel = 0; channel < 3; channel++)
					pixel += std::to_integer<int>(image.Bytes[y * image.RowStrideBytes + x * 4 + channel]);
				pixels.push_back(pixel / 3.0);
			}
		std::ranges::sort(pixels);
		return {pixels[pixels.size() / 10], pixels[pixels.size() / 2], pixels[pixels.size() * 9 / 10]};
	}
}

TEST_CASE("the sea runs up a drawn beach and leaves it dry", "[render][gpu][water][shore][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	constexpr uint64_t BEGINS = 368;
	const core::Name world("water-shore-world"), passes("water-shore-pipeline");
	REQUIRE(fixture.Render.SetPipeline(passes, pipeline));

	scene::RegisterSceneClasses();
	physics::RegisterPhysicsComponents();
	water::RegisterWaterTypes();
	ecs::Store store{"water-shore"};
	ecs::Scheduler systems;
	const ecs::Entity workspace = scene::InstallServices(store);
	physics::PreparePhysicsWorld(store, 4.0f);
	physics::RegisterPhysicsSystems(systems);
	water::RegisterWaterSystem(systems);

	// The beach is one tilted slab and the wall stands on it. Both are drawn as they collide.
	const float tilt = std::atan(CLIMB);
	const std::array<Vector3, 2> sizes{Vector3{90.0f, 2.0f, 70.0f}, Vector3{8.0f, 16.0f, 12.0f}};
	std::array<core::CFrame, 2> frames;
	frames[0] = core::CFrame::Angles(0.0f, 0.0f, tilt);
	frames[0].Position = Vector3{WATERLINE, 0.0f, 0.0f} - frames[0].UpVector();
	frames[1] = core::CFrame{{0.0f, 0.0f, -24.0f}};
	std::array<scene::DrawInstance, 2> rows;
	for (size_t index = 0; index < rows.size(); index++) {
		REQUIRE(store.SetParent(
			scene::MakePart(store, {.Frame = frames[index], .Size = sizes[index], .Simulated = false}),
			workspace
		));
		rows[index].Source = index + 1;
		rows[index].Frame = frames[index];
		rows[index].HalfExtent = sizes[index] * 0.5f;
		// Dark enough for foam to be lighter than it is dry.
		rows[index].Tint = index == 0 ? core::Color3{.3f, .26f, .18f} : core::Color3{.5f, .3f, .3f};
	}
	const ecs::Entity sea = store.CreateInstance(scene::WaterBodyClass(), "Sea");
	REQUIRE(store.SetParent(sea, workspace));
	auto *body = store.GetMutable<scene::WaterBody>(sea);
	body->Shape = scene::WaterShape::Ocean;
	body->Size = {110.0f, 6.0f, 90.0f};
	store.GetMutable<scene::WaterCells>(sea)->CellSize = 1.0f;
	auto *waves = store.GetMutable<scene::WaterWaves>(sea);
	waves->Height = 0.8f;
	waves->Length = 26.0f;
	waves->Direction = 0.0f;

	SceneTarget target{WIDTH, HEIGHT};
	OverlayImage overlay;
	View seen;
	seen.World = 734;
	seen.WorldName = world;
	seen.Target = &target;
	seen.Pipeline = passes;
	seen.Instances = rows;
	seen.Camera.NearPlane = .1f;
	seen.Camera.FarPlane = 900;
	seen.Camera.FieldOfViewRadians = 1.0f;
	seen.OverrideLighting = true;
	seen.Lighting.Ambient = {.35f, .35f, .35f};
	seen.Lighting.OutdoorAmbient = seen.Lighting.Ambient;
	size_t shot = 0;
	uint32_t dispatches = 0;
	// Down on the beach: the sea to the left, sand to the right.
	const core::CFrame above =
		core::CFrame::LookAt({WATERLINE, 24.0f, 0.0f}, {WATERLINE, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
	const auto draw = [&](const core::CFrame &eye, const char *name) {
		seen.CameraFrame = eye;
		seen.Damage = {.Scene = true, .Objects = true, .Environment = true};
		SyncWater(fixture.Render, store, world);
		const auto drawn = fixture.Render.Render(std::span(&seen, 1), overlay, nullptr, false);
		REQUIRE(drawn.Submitted);
		dispatches = drawn.ComputeDispatches;
		REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)));
		fixture.Render.PumpCompute();
		auto image = test::CaptureSlot(fixture.Render, seen.Slot, WIDTH, HEIGHT);
		if (const char *folder = std::getenv("MONO_WATER_IMAGES"))
			test::WriteImagePreview(
				std::filesystem::path(folder) / (std::to_string(shot++) + "-" + name + ".ppm"), image.View()
			);
		return image;
	};
	// Places on the beach by their metres of X, as `above` sees them.
	const auto strip = [&](float from, float to) {
		const auto across = [](float x) {
			// 24 metres up with a lens of one radian, on ground that comes nearer.
			const float half = std::tan(0.5f) * (24.0f - CLIMB * (x - WATERLINE)) * WIDTH / HEIGHT;
			return 0.5 + 0.5 * static_cast<double>((x - WATERLINE) / half);
		};
		return Patch{across(from), 0.3, across(to), 0.7};
	};

	for (int tick = 0; tick < 60; tick++)
		systems.Tick(store, TICK);
	const test::CapturedImage flat = draw(above, "without a shore");
	// The server step finds the ground and bakes the map.
	water::ShoreView shore;
	body = store.GetMutable<scene::WaterBody>(sea);
	body->ShoreWaves = true;
	for (int tick = 0; tick < 1800 && (shore.Map == nullptr || shore.Share < 1.0f); tick++) {
		systems.Tick(store, TICK);
		shore = water::ShoreOf(store, sea);
	}
	REQUIRE(shore.Map != nullptr);
	REQUIRE(shore.Share == 1.0f);
	// From one moment of the waves, however long the map took: low waves come first, after
	// which the foam has time to go. High ones follow.
	while (store.Time().Tick < BEGINS)
		systems.Tick(store, TICK);
	REQUIRE(store.Time().Tick == BEGINS);

	// Its images arrive one a frame. After that a clock that stands still draws the same.
	test::CapturedImage last = draw(above, "arriving");
	int frames_ = 1;
	while (WaterMoving(fixture.Render, world) && frames_ < 20) {
		last = draw(above, "arriving");
		frames_++;
	}
	INFO("frames until the map was there: " << frames_);
	CHECK(frames_ > 2);
	CHECK(frames_ < 8);
	CHECK(Apart(last, draw(above, "still"), {0, 0, 1, 1}) == 0.0);
	// What the waves left is carried on with the clock and not with the frames.
	const uint32_t resting = dispatches;
	systems.Tick(store, TICK);
	draw(above, "a tick on");
	CHECK(dispatches == resting + 1);
	// The clock of a replica steps back when word of its server is late. What the waves left
	// stays, and goes on once the clock is past where it was.
	const auto drawAt = [&](float alpha) {
		store.SetFrame(0.0f, alpha);
		draw(above, "a clock that steps back");
		return dispatches - resting;
	};
	CHECK(drawAt(0.9f) == 1);
	CHECK(drawAt(0.2f) == 0);
	CHECK(drawAt(0.5f) == 0);
	CHECK(drawAt(1.0f) == 1);
	store.SetFrame(0.0f, 0.0f);

	// Only where waves reach is worked on: every piece is listed once, theirs first.
	std::vector<uint32_t> pieces;
	constexpr uint32_t ACROSS = 440, ALONG = 360;
	ShoreReach reach = EmptyReachOf(*shore.Map);
	REQUIRE(reach.Width == ACROSS);
	REQUIRE(reach.Height == ALONG);
	for (size_t heading = 0; heading < shore.Map->Ways.size(); heading++)
		MarkReach(*shore.Map, heading, reach);
	const size_t reached = ShorePiecesOf(shore, reach, nullptr, pieces);
	const auto placeOf = [&](float x, float z) {
		const auto column = static_cast<uint32_t>((x + 55.0f) * 4.0f) / SHORE_PIECE;
		const auto row = static_cast<uint32_t>((z + 45.0f) * 4.0f) / SHORE_PIECE;
		return static_cast<size_t>(std::ranges::find(pieces, row << 16u | column) - pieces.begin());
	};
	INFO("pieces that waves reach: " << reached << " of " << pieces.size());
	CHECK(pieces.size() == ACROSS / SHORE_PIECE * (ALONG / SHORE_PIECE));
	CHECK(placeOf(WATERLINE, 0.0f) < reached);
	CHECK(placeOf(40.0f, 0.0f) >= reached);
	CHECK(placeOf(40.0f, 0.0f) < pieces.size());
	// Where up the beach the last piece ends that is worked on, well over the highest wave.
	float lastReached = WATERLINE;
	while (lastReached < 40.0f && placeOf(lastReached, 0.0f) < reached)
		lastReached += 0.5f;
	std::ranges::sort(pieces);
	CHECK(std::ranges::adjacent_find(pieces) == pieces.end());

	// Twenty six seconds, low waves and high ones, and the sand without any sea.
	std::vector<test::CapturedImage> beach;
	for (int step = 0; step < 60; step++) {
		for (int tick = 0; tick < 26; tick++)
			systems.Tick(store, TICK);
		beach.push_back(draw(above, "beach"));
	}
	store.GetMutable<scene::WaterBody>(sea)->Enabled = false;
	const test::CapturedImage sand = draw(above, "sand");
	store.GetMutable<scene::WaterBody>(sea)->Enabled = true;
	// How far any two pictures are apart there, and the picture nearest to bare sand is from it.
	const auto moved = [&](const Patch &patch) {
		double most = 0.0, least = 1e9;
		for (const test::CapturedImage &image : beach) {
			most = std::max(most, Apart(image, beach.front(), patch));
			least = std::min(least, Apart(image, sand, patch));
		}
		return std::array{most, least};
	};
	const auto under = moved(strip(2.0f, 5.0f)), washed = moved(strip(10.8f, 12.2f)),
			   dry = moved(strip(18.0f, 21.0f));
	INFO(
		"most change and least distance from bare sand: under water "
		<< under[0] << " " << under[1] << ", washed " << washed[0] << " " << washed[1] << ", dry " << dry[0]
		<< " " << dry[1]
	);
	CHECK(under[1] > 5.0);
	// The sheet comes and goes on sand that is wet all the time.
	CHECK(washed[0] > 3.0);
	CHECK(washed[1] > 3.0);
	CHECK(dry[0] == 0.0);
	CHECK(dry[1] == 0.0);
	// The wet sand between the strings of foam is darker than dry sand, and where the foam
	// is thick it is lighter.
	const Patch wash = strip(10.8f, 12.2f);
	const double bare = Light(sand, wash)[1];
	double wetted = 1e9, foamed = 0.0, bared = 1e9;
	size_t strung = 0;
	for (const test::CapturedImage &image : beach) {
		wetted = std::min(wetted, Light(image, wash)[0]);
		foamed = std::max(foamed, Light(image, wash)[1]);
		const double brightest = Light(image, strip(11.0f, 12.0f))[2];
		bared = std::min(bared, brightest);
		strung += brightest > 1.05 * bare ? 1 : 0;
	}
	INFO(
		"light of the washed sand: dry " << bare << ", wet " << wetted << ", under foam " << foamed
										 << ", its brightest tenth at the least " << bared
										 << ", pictures with strings " << strung
	);
	CHECK(wetted < 0.85 * bare);
	CHECK(foamed > 1.15 * bare);
	// Strings of it stay on the sand for seconds after the wave went, and the ground pass alone
	// draws those. Then they are gone, before the next wave comes.
	CHECK(strung > beach.size() / 2);
	CHECK(bared < 0.9 * bare);

	// Toward a low sun, sand that a wave has just left mirrors it, and more than dry sand
	// does. `ShoreShine` takes that away and leaves dark wet sand.
	const auto lights = seen.Lighting;
	seen.Lighting.Direction = Vector3{0.96f, -0.28f, 0.0f};
	seen.Lighting.Direct = {.5f, .45f, .4f};
	seen.Lighting.Ambient = seen.Lighting.OutdoorAmbient = {.05f, .05f, .05f};
	// Dry sand is rough.
	rows[0].SpecularFactor = 0.0f;
	// The middle of the picture is the upper edge of the wash, with the sun over it.
	const core::CFrame sunward = core::CFrame::LookAt({17.0f, 2.2f, 0.0f}, {12.4f, 0.24f, 0.0f});
	const Patch damp{0.45, 0.45, 0.55, 0.5};
	const auto shines = [&](float shine) {
		store.GetMutable<scene::WaterAppearance>(sea)->ShoreShine = shine;
		systems.Tick(store, TICK);
		return Light(draw(sunward, shine > 0.0f ? "shines" : "dull"), damp)[1];
	};
	double shining = 0.0, dull = 1e9;
	for (int step = 0; step < 10; step++) {
		for (int tick = 0; tick < 30; tick++)
			systems.Tick(store, TICK);
		const double with = shines(1.0f), without = shines(0.0f);
		if (with - without > shining - dull || dull > 1e8) {
			shining = with;
			dull = without;
		}
	}
	store.GetMutable<scene::WaterAppearance>(sea)->ShoreShine = 1.0f;
	store.GetMutable<scene::WaterBody>(sea)->Enabled = false;
	const double parched = Light(draw(sunward, "toward the sun, dry"), damp)[1];
	store.GetMutable<scene::WaterBody>(sea)->Enabled = true;
	seen.Lighting = lights;
	rows[0].SpecularFactor = scene::DrawInstance{}.SpecularFactor;
	INFO("damp sand toward the sun: shining " << shining << ", dull " << dull << ", dry " << parched);
	CHECK(shining > 1.3 * dull);
	CHECK(shining > parched);

	// A box that goes along with a viewer moves over the beach. What the waves left moves in the
	// images and is not begun anew, and the picture runs on as from any tick to the next.
	store.GetMutable<scene::WaterBody>(sea)->ShoreFollowsViewer = true;
	const auto settles = [&] {
		for (int tick = 0; tick < 1800; tick++) {
			systems.Tick(store, TICK);
			shore = water::ShoreOf(store, sea);
			if (tick > 2 && shore.Map != nullptr && shore.Share == 1.0f) return true;
		}
		return false;
	};
	systems.Tick(store, TICK);
	water::SetShoreOnlookers(store, std::array{Vector3{WATERLINE, 3.0f, 0.0f}});
	REQUIRE(settles());
	for (int frame = 0; frame < 120; frame++) {
		systems.Tick(store, TICK);
		last = draw(above, "followed");
	}
	const water::ShoreView stood = shore;
	water::SetShoreOnlookers(store, std::array{Vector3{WATERLINE, 3.0f, 14.0f}});
	double usual = 0.0, most = 0.0;
	uint32_t busiest = 0;
	int since = 0;
	for (int frame = 0; frame < 1800 && since < 30; frame++) {
		systems.Tick(store, TICK);
		shore = water::ShoreOf(store, sea);
		const test::CapturedImage next = draw(above, "followed");
		const double change = Apart(last, next, strip(2.0f, 14.0f));
		since += shore.Map != stood.Map ? 1 : 0;
		(since > 0 ? most : usual) = std::max(since > 0 ? most : usual, change);
		if (since > 0) busiest = std::max(busiest, dispatches);
		last = next;
	}
	INFO(
		"most the picture changed in a tick: " << usual << " before the box moved, " << most
											   << " after; dispatches " << busiest
	);
	REQUIRE(since == 30);
	CHECK(shore.Last == stood.Map);
	CHECK(shore.LastShift.Z < 0.0f);
	CHECK(most < 1.5 * usual + 0.2);
	// One to move them, two to clear what no wave reaches and one to go on.
	CHECK(busiest <= resting + 4);

	// Past the box the sea is the one there was, to the byte.
	const core::CFrame outward = core::CFrame::LookAt({-70.0f, 6.0f, 0.0f}, {-200.0f, -8.0f, 0.0f});
	for (int tick = 0; tick < 2; tick++)
		systems.Tick(store, TICK);
	const test::CapturedImage open = draw(outward, "open sea");
	// Nobody sees the shore from here, so nothing is done for it.
	CHECK(dispatches <= resting);
	store.GetMutable<scene::WaterBody>(sea)->ShoreWaves = false;
	const test::CapturedImage before = draw(outward, "open sea before");
	CHECK(Apart(open, before, {0, 0, 1, 1}) < 0.02);
	CHECK(Apart(flat, beach.front(), strip(2.0f, 14.0f)) > 2.0);

	// A shore that appears takes over from the open sea within a second. The sand over its waves
	// was dry before, and is dry right after: it is not left wet by a sea without a beach.
	body = store.GetMutable<scene::WaterBody>(sea);
	body->ShoreFollowsViewer = false;
	systems.Tick(store, TICK);
	store.GetMutable<scene::WaterBody>(sea)->ShoreWaves = true;
	shore = {};
	int fading = 0;
	for (int tick = 0; tick < 1800 && (shore.Map == nullptr || shore.Share < 1.0f); tick++) {
		systems.Tick(store, TICK);
		shore = water::ShoreOf(store, sea);
		if (shore.Map == nullptr) continue;
		last = draw(above, "appearing");
		fading++;
	}
	REQUIRE(shore.Share == 1.0f);
	CHECK(fading > 30);
	systems.Tick(store, TICK);
	last = draw(above, "appeared");
	// Where the picture ends, if they go on past that.
	REQUIRE(lastReached > 20.0f);
	const double left = Apart(last, sand, strip(18.0f, std::min(lastReached, 30.0f) - 1.0f));
	INFO("worked on up to x = " << lastReached << ", and the dry sand is " << left << " from dry");
	CHECK(left < 0.5);
}
