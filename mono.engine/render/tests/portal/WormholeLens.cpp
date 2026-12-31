// The wormhole pass's device-free half: the cube face convention the capture
// renders with and the shader samples with, and the per-view budget.

#include "portal/WormholeLens.hpp"

#include <engine/render/View.hpp>
#include <engine/render/portal/PortalImageDemand.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cmath>
#include <optional>
#include <vector>

TEST_SUITE_ID("engine.render.wormholelens")

using namespace engine;
using namespace engine::render;

TEST_CASE("a cube face renders a direction where the strip samples it", "[render][wormhole]") {
	const core::CFrame mouth(
		core::Vector3{3.0f, -2.0f, 5.0f}, glm::angleAxis(0.7f, glm::normalize(glm::vec3(1, 2, 3)))
	);
	const glm::mat3 rotation = glm::mat3_cast(mouth.Rotation());
	for (size_t index = 0; index < CUBE_FACES; ++index) {
		const CubeFace face = CubeFace(index);
		const CubeFaceBasis basis = FaceBasis(face);
		INFO("face " << index);
		CHECK(glm::length(glm::cross(basis.Right, basis.Up) + basis.Forward) < 1e-6f);
		const glm::vec3 local = glm::normalize(basis.Forward + 0.5f * basis.Right + 0.25f * basis.Up);
		const CubeStripCoordinate strip = StripCoordinate(local);
		CHECK(strip.Face == face);
		CHECK(strip.Uv.x == Catch::Approx(0.75f).margin(1e-5f));
		CHECK(strip.Uv.y == Catch::Approx(0.375f).margin(1e-5f));
		// The face camera puts that world direction at the same place: row 0
		// is the top, which is clip +y.
		const glm::vec3 world =
			glm::vec3(mouth.Position.X, mouth.Position.Y, mouth.Position.Z) + rotation * local;
		const glm::vec4 clip = CubeFaceViewProjection(mouth, face, 0.05f, 100.0f) * glm::vec4(world, 1.0f);
		REQUIRE(clip.w > 0.0f);
		CHECK(clip.x / clip.w == Catch::Approx(strip.Uv.x * 2.0f - 1.0f).margin(1e-4f));
		CHECK(clip.y / clip.w == Catch::Approx(1.0f - strip.Uv.y * 2.0f).margin(1e-4f));
	}
}

TEST_CASE("the wormhole budget keeps the nearest pairs and fits their cubes", "[render][wormhole]") {
	scene::Camera camera;
	camera.FieldOfViewRadians = 1.2f;
	camera.NearPlane = 0.1f;
	camera.FarPlane = 1000.0f;
	const core::CFrame eyeFrame = core::CFrame::LookAt({0, 0, 0}, {0, 0, -1});
	const glm::mat4 viewProjection = scene::ResolveCamera(eyeFrame, camera, 16.0f / 9.0f).ViewProjection;

	std::array<scene::WormholeState, 6> pairs{};
	const std::array<float, 6> distances{60.0f, 8.0f, 20.0f, 30.0f, 45.0f, -40.0f};
	for (size_t index = 0; index < pairs.size(); ++index) {
		pairs[index].FrameA = core::CFrame{core::Vector3{0.0f, 0.0f, -distances[index]}};
		// Mouth B far behind the eye, so only mouth A is on screen.
		pairs[index].FrameB = core::CFrame{core::Vector3{0.0f, 0.0f, 500.0f + float(index)}};
		pairs[index].EntityA = 2 * index + 1;
		pairs[index].EntityB = 2 * index + 2;
	}
	std::array<WormholePairPlan, MAX_LIVE_WORMHOLE_PAIRS> plans{};
	const size_t live = PlanWormholes(
		{.Pairs = pairs,
		 .ViewProjection = viewProjection,
		 .Eye = {0, 0, 0},
		 .Width = 1920,
		 .Height = 1080,
		 .Held = {}},
		plans
	);
	REQUIRE(live == MAX_LIVE_WORMHOLE_PAIRS);
	CHECK(plans[0].Pair == 1);
	CHECK(plans[1].Pair == 2);
	CHECK(plans[2].Pair == 3);
	CHECK(plans[3].Pair == 4);
	uint64_t texels = 0;
	for (size_t index = 0; index < live; ++index) {
		texels += 12ull * plans[index].Face * plans[index].Face;
		CHECK(plans[index].Face >= MIN_WORMHOLE_FACE);
		CHECK(plans[index].Face <= MAX_WORMHOLE_FACE);
		CHECK(plans[index].Mouths[0].Visible);
		CHECK_FALSE(plans[index].Mouths[1].Visible);
		if (index > 0) CHECK(plans[index].Face <= plans[index - 1].Face);
	}
	CHECK(texels <= WORMHOLE_PIXEL_BUDGET);

	// Inside a lens, the mouth covers the whole image and takes the largest face, and its two
	// cubes are drawn in turn.
	const std::array inside{pairs[1]};
	const size_t near = PlanWormholes(
		{.Pairs = inside,
		 .ViewProjection = viewProjection,
		 .Eye = {0.0f, 0.0f, -7.0f},
		 .Width = 1920,
		 .Height = 1080,
		 .Held = {}},
		plans
	);
	REQUIRE(near == 1);
	CHECK(plans[0].Mouths[0].EyeInside);
	CHECK(plans[0].Mouths[0].Rect.Width == 1920);
	CHECK(plans[0].Mouths[0].Rect.Height == 1080);
	CHECK(plans[0].Face == INSIDE_WORMHOLE_FACE);
	CHECK(plans[0].RefreshInterval == 2);

	// Other pairs in view keep the budget, and leave the one the eye is inside alone.
	const size_t both = PlanWormholes(
		{.Pairs = pairs,
		 .ViewProjection = viewProjection,
		 .Eye = {0.0f, 0.0f, -7.0f},
		 .Width = 1920,
		 .Height = 1080,
		 .Held = {}},
		plans
	);
	REQUIRE(both > 1);
	CHECK(plans[0].Face == INSIDE_WORMHOLE_FACE);
	texels = 0;
	for (size_t index = 1; index < both; ++index) {
		CHECK(plans[index].Face <= MAX_WORMHOLE_FACE);
		texels += 12ull * plans[index].Face * plans[index].Face;
	}
	CHECK(texels <= WORMHOLE_PIXEL_BUDGET);

	// A held face does not stay that large once the eye is out.
	const std::array<uint32_t, 1> held{INSIDE_WORMHOLE_FACE};
	REQUIRE(
		PlanWormholes(
			{.Pairs = inside,
			 .ViewProjection = viewProjection,
			 .Eye = {0, 0, 0},
			 .Width = 1920,
			 .Height = 1080,
			 .Held = held},
			plans
		) == 1
	);
	CHECK(plans[0].Face <= MAX_WORMHOLE_FACE);
}

TEST_CASE("doorways side by side share the cube budget and stay as sharp as the view", "[render][wormhole]") {
	// NonEuclidean's house: four 5 m doorways in a row, seen from 16 m.
	scene::Camera camera;
	camera.FieldOfViewRadians = glm::radians(70.0f);
	camera.NearPlane = 0.1f;
	camera.FarPlane = 1000.0f;
	const core::CFrame eyeFrame = core::CFrame::LookAt({0, 5, 16}, {0, 4, 0});
	const glm::mat4 viewProjection = scene::ResolveCamera(eyeFrame, camera, 16.0f / 9.0f).ViewProjection;
	std::array<scene::WormholeState, 4> pairs{};
	for (size_t index = 0; index < pairs.size(); ++index) {
		scene::WormholeState &pair = pairs[index];
		pair.Shape = scene::WormholeShape::Box;
		pair.Size = {2.5f, 4.0f, 0.05f};
		pair.Depth = 0.25f;
		pair.Softness = 0.25f;
		pair.FrameA = core::CFrame{core::Vector3{(float(index) - 1.5f) * 6.5f, 4.0f, 0.4f}};
		pair.FrameB = core::CFrame{core::Vector3{(float(index) - 1.5f) * 30.0f, 4.0f, -500.0f}};
		pair.EntityA = 2 * index + 1;
		pair.EntityB = 2 * index + 2;
	}
	std::array<WormholePairPlan, MAX_LIVE_WORMHOLE_PAIRS> plans{};
	const size_t live = PlanWormholes(
		{.Pairs = pairs,
		 .ViewProjection = viewProjection,
		 .Eye = {0, 5, 16},
		 .Width = 960,
		 .Height = 540,
		 .Held = {}},
		plans
	);
	REQUIRE(live == 4);
	uint64_t texels = 0;
	for (size_t index = 0; index < live; ++index) {
		INFO("pair " << plans[index].Pair);
		// Every doorway at one distance gets one face size; a 16 texel face
		// (what the farthest got when the nearest kept theirs whole) smears
		// a 160 pixel doorway into blocks.
		CHECK(plans[index].Face == plans[0].Face);
		CHECK(plans[index].Face >= 256);
		texels += 12ull * plans[index].Face * plans[index].Face;
	}
	CHECK(texels <= WORMHOLE_PIXEL_BUDGET);

	// A flat doorway is not seen in its cubes, so it leaves the budget alone.
	for (scene::WormholeState &pair : pairs)
		pair.Depth = 0.001f;
	const size_t flat = PlanWormholes(
		{.Pairs = pairs,
		 .ViewProjection = viewProjection,
		 .Eye = {0, 5, 16},
		 .Width = 960,
		 .Height = 540,
		 .Held = {}},
		plans
	);
	REQUIRE(flat == 4);
	for (size_t index = 0; index < flat; ++index)
		CHECK(plans[index].Face == MIN_WORMHOLE_FACE);
}

TEST_CASE("wormhole cubes refresh less often with distance", "[render][wormhole]") {
	CHECK(RefreshIntervalFor(0.5f) == 1);
	CHECK(RefreshIntervalFor(6.0f) == 2);
	CHECK(RefreshIntervalFor(40.0f) == 4);
}

TEST_CASE(
	"a far world is asked for exactly the cube faces a local capture would draw", "[render][wormhole]"
) {
	const core::CFrame mouth(
		core::Vector3{-4.0f, 1.0f, 9.0f}, glm::angleAxis(1.1f, glm::normalize(glm::vec3(-2, 1, 4)))
	);
	for (uint8_t face = 0; face < CUBE_FACE_COUNT; ++face) {
		INFO("face " << int(face));
		View camera;
		camera.CameraFrame = WormholeCubeFaceFrame(mouth, face);
		camera.Camera.FieldOfViewRadians = 3.14159265358979323846f * 0.5f;
		camera.Camera.NearPlane = 0.05f;
		camera.Camera.FarPlane = 100.0f;
		const glm::mat4 requested =
			scene::ResolveCamera(camera.CameraFrame, camera.Camera, 1.0f).ViewProjection;
		const glm::mat4 captured = CubeFaceViewProjection(mouth, CubeFace(face), 0.05f, 100.0f);
		for (int column = 0; column < 4; ++column)
			for (int row = 0; row < 4; ++row)
				CHECK(requested[column][row] == Catch::Approx(captured[column][row]).margin(1e-5f));
		// The image runtime takes it as an ordinary eye demand.
		PortalImageDemandSettings settings;
		settings.Width = settings.Height = settings.MaximumExtent = 128;
		settings.RecursionDepth = 0;
		PortalImageDemand demand;
		CHECK(
			BuildPortalEyeDemand(core::Name("wormhole-face"), camera, settings, demand) ==
			PortalDemandStatus::Ready
		);
		CHECK(demand.Request.Width == 128);
		CHECK(demand.Request.Height == 128);
	}
}

TEST_CASE(
	"a throat rider is drawn shrunk toward the mouth on its side, limbs with it", "[render][wormhole]"
) {
	scene::WormholeState pair;
	pair.FrameA = core::CFrame{core::Vector3{10.0f, 0.0f, 0.0f}};
	pair.FrameB = core::CFrame{core::Vector3{-50.0f, 0.0f, 0.0f}};
	pair.Size = {1.0f, 1.0f, 1.0f};
	pair.Depth = 0.25f;
	std::array<scene::DrawInstance, 3> rows{};
	rows[0].Source = 7;
	rows[0].Rig = 70;
	rows[0].Frame.Position = {10.5f, 0.0f, 0.0f};
	rows[0].HalfExtent = {0.2f, 0.2f, 0.2f};
	rows[1] = rows[0];
	rows[1].Source = 8;
	rows[2].Source = 9;
	rows[2].Frame.Position = {12.0f, 0.0f, 0.0f};
	std::array<scene::WormholeRiderState, 1> riders{};
	riders[0].Entity = 7;
	riders[0].Position[3] = -0.125f;
	std::array<glm::vec4, MAX_WORMHOLE_RIDER_SPHERES> spheres{};
	const auto placed = PlaceWormholeRiders(rows, std::span(&pair, 1), riders, spheres);
	REQUIRE(placed == 2);
	for (size_t index = 0; index < 2; ++index) {
		CHECK(rows[index].Frame.Position.X == Catch::Approx(10.25f));
		CHECK(rows[index].HalfExtent.X == Catch::Approx(0.1f));
	}
	CHECK(spheres[0].x == Catch::Approx(10.25f));
	CHECK(spheres[0].w == Catch::Approx(0.1f * std::sqrt(3.0f)));
	CHECK(rows[2].Frame.Position.X == 12.0f);

	// On side B the same depth shrinks toward mouth B instead.
	rows[0].Frame.Position = {-49.5f, 0.0f, 0.0f};
	rows[0].HalfExtent = {0.2f, 0.2f, 0.2f};
	riders[0].Position[3] = 0.125f;
	(void)PlaceWormholeRiders(std::span(rows).first(1), std::span(&pair, 1), riders, spheres);
	CHECK(rows[0].Frame.Position.X == Catch::Approx(-49.75f));

	// Rows on their way through a flat doorway to another world can stand on
	// either side of it, and nothing there shrinks them.
	pair.Shape = scene::WormholeShape::Box;
	pair.Size = {2.5f, 3.5f, 0.05f};
	pair.Depth = 0.001f;
	pair.Softness = 0.001f;
	pair.RemoteSide = 1;
	rows[0].Frame.Position = {10.5f, 0.0f, 0.0f};
	riders[0].Position[3] = 0.0004f;
	CHECK(PlaceWormholeRiders(std::span(rows).first(1), std::span(&pair, 1), riders, spheres) == 0);
	CHECK(rows[0].Frame.Position.X == 10.5f);
}

TEST_CASE("a rider whose root has no row still takes the limbs that name it", "[render][wormhole]") {
	// A character's root part is invisible, so only its limbs are drawn, and
	// each limb's rig is the root entity that rides the throat.
	scene::WormholeState pair;
	pair.FrameA = core::CFrame{core::Vector3{10.0f, 0.0f, 0.0f}};
	pair.FrameB = core::CFrame{core::Vector3{-50.0f, 0.0f, 0.0f}};
	pair.Size = {1.0f, 1.0f, 1.0f};
	pair.Depth = 0.25f;
	std::array<scene::DrawInstance, 2> rows{};
	rows[0].Source = 8;
	rows[0].Rig = 7;
	rows[0].Frame.Position = {10.5f, 0.0f, 0.0f};
	rows[0].HalfExtent = {0.2f, 0.2f, 0.2f};
	rows[1] = rows[0];
	rows[1].Source = 9;
	std::array<scene::WormholeRiderState, 1> riders{};
	riders[0].Entity = 7;
	riders[0].Position[3] = -0.125f;
	std::array<glm::vec4, MAX_WORMHOLE_RIDER_SPHERES> spheres{};
	REQUIRE(PlaceWormholeRiders(rows, std::span(&pair, 1), riders, spheres) == 2);
	CHECK(rows[0].Frame.Position.X == Catch::Approx(10.25f));
	CHECK(rows[1].HalfExtent.X == Catch::Approx(0.1f));
	CHECK(InRiderBody(rows[0], 7, 0));
	CHECK_FALSE(InRiderBody(rows[0], 0, 0));
}

namespace {
	// The Tunnels skip doorway: mouth A at z = 14 facing +Z, mouth B at z = -14
	// turned so a walk south through A comes out of B still heading south.
	scene::WormholeState SkipDoorway() {
		scene::WormholeState pair;
		const core::CFrame turn = core::CFrame::Angles(0.0f, 3.14159265f, 0.0f);
		pair.FrameA = core::CFrame{core::Vector3{-20.0f, 4.0f, 14.0f}} * turn;
		pair.FrameB = core::CFrame{core::Vector3{-20.0f, 4.0f, -14.0f}} * turn;
		pair.Shape = scene::WormholeShape::Box;
		pair.Size = {3.0f, 4.0f, 0.05f};
		pair.Depth = 0.001f;
		pair.Softness = 0.001f;
		return pair;
	}
}

TEST_CASE("a doorway shows its partner's surroundings straight through", "[render][wormhole]") {
	const scene::WormholeState pair = SkipDoorway();
	// A step past mouth B is a step past mouth A, seen from the north.
	const glm::vec4 seen = ThroughDoorway(pair, 1) * glm::vec4(-20.0f, 3.0f, -15.0f, 1.0f);
	CHECK(seen.x == Catch::Approx(-20.0f).margin(1e-4));
	CHECK(seen.y == Catch::Approx(3.0f).margin(1e-4));
	CHECK(seen.z == Catch::Approx(13.0f).margin(1e-4));
	const glm::vec4 back = ThroughDoorway(pair, 0) * seen;
	CHECK(back.z == Catch::Approx(-15.0f).margin(1e-4));
}

TEST_CASE("only a doorway that bends nothing is drawn as a hole", "[render][wormhole]") {
	const scene::WormholeState pair = SkipDoorway();
	CHECK(IsFlatDoorway(pair));
	const auto with = [&](auto &&change) {
		scene::WormholeState other = pair;
		change(other);
		return IsFlatDoorway(other);
	};
	CHECK_FALSE(with([](auto &other) { other.Shape = scene::WormholeShape::Sphere; }));
	CHECK_FALSE(with([](auto &other) { other.Depth = 0.5f; }));
	CHECK_FALSE(with([](auto &other) { other.Squash = 0.5f; }));
	// A far world's surroundings are not here to draw again.
	CHECK_FALSE(with([](auto &other) { other.RemoteSide = 1; }));
	// Softness is capped by the depth, so a soft rim alone bends nothing.
	CHECK(with([](auto &other) { other.Softness = 5.0f; }));
}

TEST_CASE(
	"the view through a flat doorway keeps its pixels and cuts at the far mouth", "[render][wormhole]"
) {
	// The partner is turned and far off, and the eye is off to one side.
	scene::WormholeState pair = SkipDoorway();
	pair.FrameA = core::CFrame{core::Vector3{4.0f, 3.0f, -2.0f}};
	pair.FrameB = core::CFrame{core::Vector3{900.0f, 3.0f, 40.0f}} * core::CFrame::Angles(0.0f, 1.1f, 0.0f);
	const core::CFrame camera = core::CFrame::LookAt({6.0f, 4.0f, 3.0f}, {4.0f, 3.0f, -2.0f});
	scene::Camera lens;
	lens.FieldOfViewRadians = 1.2f;
	lens.NearPlane = 0.1f;
	lens.FarPlane = 1000.0f;
	const scene::CameraMatrices matrices = scene::ResolveCamera(camera, lens, 1.0f);
	const DoorwayView view = ViewThroughDoorway(pair, 0, camera, matrices.Projection, 512, 512);
	REQUIRE(view.Rect.Width > 0);

	// What stands at `local` beyond mouth A's plane, were there no doorway, and
	// its place beside mouth B.
	const auto directly = [&](core::Vector3 local) {
		const core::Vector3 at = pair.FrameA.PointToWorldSpace(local);
		return matrices.ViewProjection * glm::vec4(at.X, at.Y, at.Z, 1.0f);
	};
	const auto through = [&](const glm::mat4 &viewProjection, core::Vector3 local) {
		const core::Vector3 at = pair.FrameB.PointToWorldSpace(local);
		return viewProjection * glm::vec4(at.X, at.Y, at.Z, 1.0f);
	};
	for (const core::Vector3 local : {core::Vector3{0.5f, -1.0f, -0.01f}, {-3.0f, 2.0f, -40.0f}}) {
		const glm::vec4 want = directly(local);
		const glm::vec4 seen = through(view.Clipped, local);
		CHECK(seen.x / seen.w == Catch::Approx(want.x / want.w).margin(1e-3));
		CHECK(seen.y / seen.w == Catch::Approx(want.y / want.w).margin(1e-3));
		CHECK(seen.z >= 0.0f);
		CHECK(seen.z <= seen.w);
	}
	// The wall's near half at mouth B is in front of the plane: cut away, though
	// the unclipped view has it.
	CHECK(through(view.Clipped, {0.5f, 0.0f, 0.5f}).z < 0.0f);
	CHECK(through(view.ViewProjection, {0.5f, 0.0f, 0.5f}).z > 0.0f);

	// Level with the plane there is no room to clip in, and nothing diverges.
	const DoorwayView level = ViewThroughDoorway(
		pair, 0, core::CFrame{core::Vector3{4.0f, 3.0f, -2.0f}}, matrices.Projection, 512, 512
	);
	CHECK(level.Clipped == level.ViewProjection);
	// Off screen, nothing is drawn.
	const core::CFrame away = core::CFrame::LookAt({6.0f, 4.0f, 8.0f}, {8.0f, 4.0f, 80.0f});
	CHECK(ViewThroughDoorway(pair, 0, away, matrices.Projection, 512, 512).Rect.Width == 0);
}

TEST_CASE("a character leaving a doorway keeps the limbs still behind it", "[render][wormhole]") {
	// The plane at z = 0, beyond it toward -z.
	const glm::vec4 plane{0.0f, 0.0f, -1.0f, 0.0f};
	std::array<scene::DrawInstance, 6> rows{};
	const auto place = [&](size_t index, uint64_t rig, float z) {
		rows[index].Rig = rig;
		rows[index].Frame.Position = {0.0f, 0.0f, z};
		rows[index].HalfExtent = {0.1f, 0.1f, 0.1f};
	};
	place(0, 7, -0.3f); // through already, though its height is more than that
	rows[0].HalfExtent.Y = 2.0f;
	place(1, 7, 0.0f); // across the plane
	place(2, 7, 1.0f); // trailing
	place(3, 8, 1.0f); // someone standing on the eye's side, hidden by the plane
	place(4, 0, 0.0f); // a part, which has its own twin
	place(5, 7, 1.0f); // trailing, but never marked
	const std::array<uint32_t, 6> order{0, 1, 2, 3, 4, 5};
	std::vector<uint8_t> marked{1, 1, 1, 1, 1, 0};
	CHECK(KeepTrailingLimbs(rows, order, plane, marked) == 2);
	CHECK(marked == std::vector<uint8_t>{0, 1, 1, 0, 0, 0});
}

TEST_CASE("a part halfway through a doorway has one twin at the other mouth", "[render][wormhole]") {
	const scene::WormholeState pair = SkipDoorway();
	std::vector<scene::DrawInstance> rows(6);
	for (size_t index = 0; index < rows.size(); ++index)
		rows[index].Source = 10 + index;
	// Off centre in mouth A, longer than the doorway is wide.
	rows[0].Frame.Position = {-19.0f, 3.0f, 15.0f};
	rows[0].HalfExtent = {1.0f, 0.5f, 12.0f};
	// Short of the mouth, a post flush with the opening's side, a wall bigger
	// than the opening, a film lying in it, and a character's limb.
	rows[1].Frame.Position = {-20.0f, 3.0f, 17.0f};
	rows[1].HalfExtent = {1.0f, 1.0f, 1.0f};
	rows[2].Frame.Position = {-16.5f, 4.0f, 14.0f};
	rows[2].HalfExtent = {0.5f, 4.0f, 0.5f};
	rows[3].Frame.Position = {-20.0f, 4.0f, 14.0f};
	rows[3].HalfExtent = {8.0f, 8.0f, 0.5f};
	rows[4].Frame.Position = {-20.0f, 4.0f, 14.0f};
	rows[4].HalfExtent = {2.0f, 2.0f, 0.01f};
	rows[5] = rows[0];
	rows[5].Source = 15;
	rows[5].Rig = 7;

	std::vector<scene::DrawInstance> twins;
	AppendDoorwayTwins(rows, std::span(&pair, 1), {}, twins);
	REQUIRE(twins.size() == 1);
	CHECK(twins[0].Source == 10);
	CHECK(twins[0].Variant != 0);
	CHECK(twins[0].Frame.Position.X == Catch::Approx(-19.0f).margin(1e-4));
	CHECK(twins[0].Frame.Position.Z == Catch::Approx(-13.0f).margin(1e-4));

	// Both leave their mouth's cube for the layer drawn through the doorway.
	const std::array<scene::DrawInstance, 2> drawn{rows[0], twins[0]};
	const std::array<uint32_t, 2> order{0, 1};
	const DoorwaySlots slots{.Opaque = 2, .FirstBlended = 2, .Blended = 0};
	std::vector<uint8_t> atA, atB;
	CHECK(MarkDoorwayBodies(drawn, order, slots, pair, 0, atA) == 1);
	CHECK(atA == std::vector<uint8_t>{1, 0});
	CHECK(MarkDoorwayBodies(drawn, order, slots, pair, 1, atB) == 1);
	CHECK(atB == std::vector<uint8_t>{0, 1});

	// A throat rider is drawn once, and a far world's rows are not here.
	scene::WormholeRiderState rider;
	rider.Entity = 10;
	twins.clear();
	AppendDoorwayTwins(rows, std::span(&pair, 1), std::span(&rider, 1), twins);
	CHECK(twins.empty());
	scene::WormholeState remote = pair;
	remote.RemoteSide = 1;
	AppendDoorwayTwins(rows, std::span(&remote, 1), {}, twins);
	CHECK(twins.empty());
}

TEST_CASE("a doorway's cube leaves out the bodies standing in it", "[render][wormhole]") {
	const scene::WormholeState pair = SkipDoorway();
	std::array<scene::DrawInstance, 8> rows{};
	// Two limbs of a character a stud past mouth B, and a third limb of it out
	// of reach that goes with them.
	rows[0].Rig = 7;
	rows[0].Frame.Position = {-20.0f, 3.0f, -15.0f};
	rows[0].HalfExtent = {1.0f, 1.0f, 0.5f};
	rows[1] = rows[0];
	rows[2] = rows[0];
	rows[2].Frame.Position = {-20.0f, 3.0f, -40.0f};
	// The floor through the doorway is bigger than the doorway: it stays.
	rows[3].Frame.Position = {-20.0f, -0.5f, 0.0f};
	rows[3].HalfExtent = {4.0f, 0.5f, 16.0f};
	// So does a wall slab right past mouth B: scenery is no rig's, and the
	// cube's parallax needs it.
	rows[4].Frame.Position = {-16.0f, 3.0f, -14.5f};
	rows[4].HalfExtent = {0.05f, 3.0f, 0.25f};
	// Blended: a glass pane past mouth B bigger than the doorway goes, and a
	// see-through limb of the character goes with its body wherever it is.
	// Glass out of reach stays.
	rows[5].Frame.Position = {-20.0f, 3.0f, -15.5f};
	rows[5].HalfExtent = {6.0f, 6.0f, 0.05f};
	rows[6] = rows[2];
	rows[7].Frame.Position = {-20.0f, 3.0f, -60.0f};
	rows[7].HalfExtent = {1.0f, 1.0f, 0.05f};
	// Five opaque slots, then the blended run.
	const std::array<uint32_t, 8> order{0, 1, 2, 3, 4, 5, 6, 7};
	const DoorwaySlots slots{.Opaque = 5, .FirstBlended = 5, .Blended = 3};
	std::vector<uint8_t> marked;
	CHECK(MarkDoorwayBodies(rows, order, slots, pair, 1, marked) == 5);
	CHECK(marked == std::vector<uint8_t>{1, 1, 1, 0, 0, 1, 1, 0});
	// Nothing of it stands beside mouth A.
	std::vector<uint8_t> atA;
	CHECK(MarkDoorwayBodies(rows, order, slots, pair, 0, atA) == 0);
	// A sphere mouth bends what it shows, so it keeps its cube whole.
	scene::WormholeState sphere = pair;
	sphere.Shape = scene::WormholeShape::Sphere;
	sphere.Size = {3.0f, 3.0f, 3.0f};
	std::vector<uint8_t> round;
	CHECK(MarkDoorwayBodies(rows, order, slots, sphere, 1, round) == 0);
}

TEST_CASE("an eye past the middle of a throat is turned the way it will look outside", "[render][wormhole]") {
	const auto kind = GENERATE(scene::WormholeShape::Sphere, scene::WormholeShape::Box);
	const uint8_t entry = GENERATE(uint8_t(0), uint8_t(1));
	const uint8_t other = 1 - entry;
	CAPTURE(int(kind), int(entry));
	const wormhole::WormholeShape shape = wormhole::Sanitized(
		{.Kind = static_cast<wormhole::ShapeKind>(kind),
		 .Size = {2.0, 2.0, 2.0},
		 .Depth = 0.6,
		 .Softness = 0.4}
	);
	scene::WormholeState pair;
	pair.Shape = kind;
	pair.FrameA =
		core::CFrame(core::Vector3{10, 2, -4}, glm::angleAxis(0.9f, glm::normalize(glm::vec3(1, 2, 0))));
	pair.FrameB =
		core::CFrame(core::Vector3{-90, 3, 7}, glm::angleAxis(-1.7f, glm::normalize(glm::vec3(0, 1, 1))));
	const auto toChart = [&](uint8_t side) {
		return glm::mat3(WorldToChart(side == 1 ? pair.FrameB : pair.FrameA, side == 1, shape.Kind));
	};

	const wormhole::Double3 heading = wormhole::Double3{0.12, -0.08, -1.0}.Unit();
	auto rider = wormhole::EnterRider(
		shape, entry == 0 ? wormhole::MouthSide::A : wormhole::MouthSide::B, {0.1, 0.05, 2.3}, heading
	);
	REQUIRE(rider);
	rider->Speed = 1.0;
	wormhole::RiderAxes axes;
	wormhole::TransportAxes(shape, rider->State, axes);
	const glm::vec3 enteredWay =
		glm::transpose(toChart(entry)) * glm::vec3(float(heading.X), float(heading.Y), float(heading.Z));

	size_t before = 0, past = 0;
	std::optional<glm::quat> last;
	wormhole::RiderStep step;
	for (int frame = 0; frame < 4000 && !step.Left; ++frame) {
		scene::WormholeEyeState eye;
		eye.Inside = true;
		eye.EntrySide = entry;
		const wormhole::Double4 &at = rider->State.Position;
		const std::array<double, 4> place{at.X, at.Y, at.Z, at.W};
		for (size_t part = 0; part < 4; ++part)
			eye.Position[part] = float(place[part]);
		for (size_t axis = 0; axis < 3; ++axis) {
			const wormhole::Double4 &along = axes.Axes[axis];
			const std::array<double, 4> parts{along.X, along.Y, along.Z, along.W};
			for (size_t part = 0; part < 4; ++part)
				eye.Axes[4 * axis + part] = float(parts[part]);
		}
		// Where a ray of the world starts on the surface.
		const auto starts = [&](const scene::WormholeEyeState &from, const glm::vec3 &ray) {
			const glm::vec3 chart = toChart(from.EntrySide) * ray;
			glm::vec4 start(0.0f);
			for (int axis = 0; axis < 3; ++axis)
				for (int part = 0; part < 4; ++part)
					start[part] += chart[axis] * from.Axes[4 * axis + part];
			return start;
		};
		const scene::WormholeEyeState entered = eye;
		const auto turn = TurnToOwnSide(pair, eye);
		CAPTURE(at.W);
		if ((at.W < 0.0) == (entry == 0)) {
			CHECK_FALSE(turn);
			CHECK(eye.EntrySide == entry);
			++before;
		} else {
			REQUIRE(turn);
			CHECK(eye.EntrySide == other);
			for (const glm::vec3 ray : {glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)})
				CHECK(glm::distance(starts(entered, ray), starts(eye, *turn * ray)) < 1e-4f);
			// It turns no more once it is right, and never by a jump.
			CHECK_FALSE(TurnToOwnSide(pair, eye));
			if (last) CHECK(std::abs(glm::dot(*last, *turn)) > std::cos(0.5f * 0.05f));
			last = turn;
			++past;
		}
		step = wormhole::AdvanceOrientedRider(shape, *rider, axes, 0.01, wormhole::RiderSettings(shape));
		REQUIRE_FALSE(step.Lost);
	}
	REQUIRE(step.Left);
	REQUIRE(before > 10);
	REQUIRE(past > 10);
	// It leaves looking along its way, as it came in.
	const wormhole::Double3 left = step.Velocity.Unit();
	const glm::vec3 leftWay =
		glm::transpose(toChart(other)) * glm::vec3(float(left.X), float(left.Y), float(left.Z));
	CHECK(glm::dot(*last * enteredWay, leftWay) > 0.995f);

	// Another world's surroundings are not in this one.
	scene::WormholeEyeState far;
	far.Inside = true;
	far.EntrySide = entry;
	far.Position[3] = entry == 0 ? 0.5f : -0.5f;
	far.Axes[0] = far.Axes[5] = far.Axes[10] = 1.0f;
	pair.RemoteSide = other;
	CHECK_FALSE(TurnToOwnSide(pair, far));
}

TEST_CASE("the cubes of a ball are seen from where the view's rays leave it", "[render][wormhole]") {
	const wormhole::WormholeShape shape{
		.Kind = wormhole::ShapeKind::Sphere, .Size = {2.0, 2.0, 2.0}, .Depth = 0.5, .Softness = 0.5
	};
	const double lens = wormhole::DefaultLensRadius(shape);
	const auto table = wormhole::BakeLensTable(shape, lens, 128, 128);
	REQUIRE(table);
	scene::WormholeState pair;
	pair.Shape = scene::WormholeShape::Sphere;
	pair.FrameA = core::CFrame({10.0f, 2.0f, -4.0f});
	pair.FrameB = core::CFrame(
		core::Vector3{-90.0f, 3.0f, 7.0f}, glm::angleAxis(0.6f, glm::normalize(glm::vec3(0.0f, 1.0f, 0.0f)))
	);
	const auto standsAt = [&](const core::CFrame &camera) {
		return CubeStands({.Pair = &pair, .Table = &*table, .Camera = camera, .Half = {0.9f, 0.5f}});
	};
	const float edge = float(lens);
	for (const size_t side : {size_t(0), size_t(1)}) {
		CAPTURE(side);
		const core::CFrame &mouth = side == 0 ? pair.FrameA : pair.FrameB;
		// A camera looks along its -Z: these look at the middle from the mouth's +Z.
		const auto before = [&](float away) { return mouth * core::CFrame({0.2f, 0.1f, away}); };
		CHECK(standsAt(before(edge * 3.0f)) == std::array<glm::vec3, 2>{});

		// The lines a view has on the other side pass far nearer to its place than to the middle.
		const float close = edge * 0.95f;
		const core::CFrame camera = before(close);
		const auto stands = standsAt(camera);
		const glm::mat4 toChart = WorldToChart(mouth, side == 1, shape.Kind);
		const auto turned = wormhole::ChartReflection(shape.Kind);
		const glm::dvec3 reflection(turned.X, turned.Y, turned.Z);
		double fromStand = 0.0, fromMiddle = 0.0;
		size_t through = 0;
		for (int column = -4; column <= 4; ++column) {
			const glm::vec4 origin =
				toChart * glm::vec4(camera.Position.X, camera.Position.Y, camera.Position.Z, 1.0f);
			const glm::vec3 way = glm::normalize(
				glm::mat3(toChart) * glm::mat3_cast(camera.Rotation()) *
				glm::vec3(0.1f * float(column), 0.05f, -1.0f)
			);
			const wormhole::MarchExit exit = wormhole::LookupLens(
				*table,
				{side == 1 ? wormhole::MouthSide::B : wormhole::MouthSide::A,
				 {origin.x, origin.y, origin.z},
				 {way.x, way.y, way.z}}
			);
			if (exit.Lost || (exit.Side == wormhole::MouthSide::B) == (side == 1)) continue;
			const glm::dvec3 axes = side == 0 ? reflection : glm::dvec3(1.0);
			const glm::dvec3 point = axes * glm::dvec3(exit.Position.X, exit.Position.Y, exit.Position.Z);
			const glm::dvec3 along = axes * glm::dvec3(exit.Direction.X, exit.Direction.Y, exit.Direction.Z);
			fromStand += glm::length(glm::cross(point - glm::dvec3(stands[1 - side]), along));
			fromMiddle += glm::length(glm::cross(point, along));
			++through;
		}
		REQUIRE(through >= 5);
		CAPTURE(fromStand / double(through), fromMiddle / double(through));
		CHECK(fromStand < fromMiddle * 0.5);

		// Looking away from the ball, from its edge, all is seen straight, from the eye itself.
		const core::CFrame out =
			mouth *
			core::CFrame(core::Vector3{0.0f, 0.0f, close}, glm::angleAxis(3.14159f, glm::vec3(0, 1, 0)));
		const glm::vec3 own = standsAt(out)[side];
		CAPTURE(own.x, own.y, own.z);
		CHECK(glm::distance(own, glm::vec3(0.0f, 0.0f, close)) < 1e-3f);

		// It goes with an eye that comes nearer, and never leaps.
		auto last = standsAt(before(edge * 3.0f));
		for (float away = edge * 3.0f; away > edge * 0.7f; away -= 0.02f) {
			const auto now = standsAt(before(away));
			CAPTURE(away);
			for (const size_t cube : {size_t(0), size_t(1)}) {
				CHECK(glm::distance(now[cube], last[cube]) < 0.15f);
				CHECK(glm::length(now[cube]) <= edge * 1.001f);
			}
			last = now;
		}
	}
}

TEST_CASE(
	"a sign beyond a ball is drawn where the ray that comes to it points", "[render][wormhole][signs]"
) {
	const wormhole::WormholeShape shape{
		.Kind = wormhole::ShapeKind::Sphere, .Size = {2.0, 2.0, 2.0}, .Depth = 0.5, .Softness = 0.5
	};
	const double lens = wormhole::DefaultLensRadius(shape);
	const auto table = wormhole::BakeLensTable(shape, lens, 128, 128);
	REQUIRE(table);
	scene::WormholeState pair;
	pair.Shape = scene::WormholeShape::Sphere;
	pair.Size = {2.0f, 2.0f, 2.0f};
	pair.Depth = pair.Softness = 0.5f;
	pair.FrameA = core::CFrame({10.0f, 2.0f, -4.0f});
	pair.FrameB = core::CFrame(
		core::Vector3{-90.0f, 3.0f, 7.0f}, glm::angleAxis(0.6f, glm::normalize(glm::vec3(0.1f, 1.0f, 0.0f)))
	);
	const float pixels = 500.0f;
	for (const size_t side : {size_t(0), size_t(1)}) {
		const core::CFrame &mouth = side == 0 ? pair.FrameA : pair.FrameB;
		const core::CFrame &partner = side == 0 ? pair.FrameB : pair.FrameA;
		const glm::mat4 toChart = WorldToChart(mouth, side == 1, shape.Kind);
		const glm::mat4 toFar = WorldToChart(partner, side == 0, shape.Kind);
		// From afar, inside the lens and on the curved part.
		for (const float away : {float(lens) * 4.0f, float(lens) * 0.9f, 2.2f}) {
			const core::Vector3 eye = (mouth * core::CFrame({0.3f, 0.4f, away})).Position;
			const BallLook look = LookIntoBall(pair, side, *table, eye, pixels);
			std::optional<BillboardImage> last;
			size_t shown = 0;
			for (int step = 0; step <= 140; ++step) {
				const float turn = glm::radians(float(step) - 70.0f);
				CAPTURE(side, away, step);
				const core::Vector3 sign =
					(partner * core::CFrame({12.0f * std::sin(turn), 2.5f, -12.0f * std::cos(turn)}))
						.Position;
				const auto image = SignThroughBall(look, sign, 1.0f);
				if (!image) {
					last.reset();
					continue;
				}
				++shown;
				// The ray there leaves the other mouth on a line through the sign.
				const core::Vector3 way = image->Origin - eye;
				CHECK(
					way.Magnitude() ==
					Catch::Approx((eye - mouth.Position).Magnitude() + (sign - partner.Position).Magnitude())
						.epsilon(1e-4)
				);
				const glm::dvec3 from = glm::vec3(toChart * glm::vec4(eye.X, eye.Y, eye.Z, 1.0f));
				const glm::dvec3 aim = glm::normalize(glm::mat3(toChart) * glm::vec3(way.X, way.Y, way.Z));
				const wormhole::MarchExit exit = wormhole::LookupLens(
					*table,
					{side == 1 ? wormhole::MouthSide::B : wormhole::MouthSide::A,
					 {from.x, from.y, from.z},
					 {aim.x, aim.y, aim.z}}
				);
				REQUIRE_FALSE(exit.Lost);
				CHECK((exit.Side == wormhole::MouthSide::B) == (side == 0));
				const glm::dvec3 left(exit.Position.X, exit.Position.Y, exit.Position.Z);
				const glm::dvec3 along(exit.Direction.X, exit.Direction.Y, exit.Direction.Z);
				const glm::dvec3 at = glm::vec3(toFar * glm::vec4(sign.X, sign.Y, sign.Z, 1.0f));
				CHECK(glm::length(glm::cross(at - left, along)) < 0.15);
				CHECK(glm::dot(at - left, along) > 0.0);
				CHECK(image->Scale > 0.0f);
				CHECK(image->Scale < 1.5f);
				// A sign that walks round the mouth never leaps nor changes its size at once.
				if (last) {
					CHECK((image->Origin - last->Origin).Magnitude() < 0.5f + 0.03f * way.Magnitude());
					CHECK(image->Scale / last->Scale == Catch::Approx(1.0f).margin(0.06f));
				}
				last = image;
			}
			CHECK(shown > 100);
			// One too small to see is not looked for.
			CHECK_FALSE(SignThroughBall(look, (partner * core::CFrame({0, 0, -4000.0f})).Position, 1.0f));
		}
	}
}

TEST_CASE("a sign is drawn among the mouths by which of them it stands before", "[render][wormhole][signs]") {
	const std::array ball{MouthInWay{.Centre = {0, 0, 0}, .Axis = {0, 0, 1}, .Radius = 4.0f, .Ball = true}};
	const core::Vector3 eye{0, 0, 20};
	const std::optional<size_t> last = 1, none;
	CHECK(PlaceAmongMouths(ball, eye, {0, 0, 5.0f}, 0.5f) == last);
	// One in the sphere is hidden with the body it is over.
	CHECK(PlaceAmongMouths(ball, eye, {0, 0, 3.0f}, 0.5f) == none);
	CHECK(PlaceAmongMouths(ball, eye, {0, 0, -6.0f}, 0.5f) == none);
	// Beside the ball none is before it, and one that only reaches over its edge is by its middle.
	CHECK(PlaceAmongMouths(ball, eye, {15.0f, 0, 5.0f}, 0.5f) == none);
	CHECK(PlaceAmongMouths(ball, eye, {4.2f, 0, 1.0f}, 1.0f) == last);
	// One the eye is in hides every sign.
	CHECK(PlaceAmongMouths(ball, {0, 0, 3.0f}, {0, 0, 2.0f}, 0.5f) == none);

	CHECK(HiddenByBall(ball[0], eye, {0, 0, 3.0f}) == std::optional(true));
	CHECK(HiddenByBall(ball[0], eye, {0, 0, 5.0f}) == std::optional(false));
	CHECK_FALSE(HiddenByBall(ball[0], eye, {15.0f, 0, 0}));
	CHECK_FALSE(HiddenByBall(ball[0], eye, {0, 0, 30.0f}));

	// Between a far ball and a near one that it reaches over, a sign goes over the one and under the other.
	const std::array both{
		MouthInWay{.Centre = {0, 0, -60}, .Axis = {0, 0, 1}, .Radius = 4.0f, .Ball = true},
		MouthInWay{.Centre = {3.0f, 0, 5}, .Axis = {0, 0, 1}, .Radius = 2.0f, .Ball = true}
	};
	CHECK(PlaceAmongMouths(both, eye, {0.5f, 0, -3.0f}, 2.0f) == std::optional<size_t>(1));
	CHECK(PlaceAmongMouths(both, eye, {0.5f, 0, 12.0f}, 2.0f) == std::optional<size_t>(2));
	CHECK(PlaceAmongMouths(both, eye, {0.5f, 0, -80.0f}, 9.0f) == none);
}
