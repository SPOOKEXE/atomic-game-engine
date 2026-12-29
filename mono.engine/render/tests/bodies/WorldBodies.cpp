#include "../RenderFixture.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.worldbodies");

namespace {
	constexpr GpuBodyWorld COLLIDER_WORLD{9, {}};

	glm::vec3 Glm(const core::Vector3 &v) {
		return {v.X, v.Y, v.Z};
	}

	// A field with nothing of its own to stand on: what leaves its box is gone.
	GpuBodyFieldView
	OpenField(ecs::Entity source, core::Vector3 centre, core::Vector3 half, uint32_t bodies) {
		GpuBodyFieldView view;
		view.Source = source;
		view.DefinitionRevision = 1;
		view.Frame = core::CFrame(centre);
		view.Gravity = {0.0f, -9.81f, 0.0f};
		view.Field.MaxBodies = bodies;
		view.Field.HalfExtent = half;
		view.Field.SolidBounds = false;
		return view;
	}

	void
	AskBurst(GpuBodyFieldView &view, uint32_t count, core::Vector3 at, core::Vector3 region, uint8_t shape) {
		scene::GpuBodyCommand command;
		command.Count = count;
		command.Sequence = view.Field.NextCommand++;
		command.Seed = 5 + command.Sequence;
		command.Shape = shape;
		command.Frame = core::CFrame(at);
		command.Region = region;
		view.Field.Commands.push_back(command);
		++view.DefinitionRevision;
	}

	GpuBodyObstacle Obstacle(uint32_t id, scene::ShapeKind shape, core::CFrame frame, core::Vector3 extent) {
		GpuBodyObstacle row;
		row.Source = ecs::Entity{id};
		row.Shape = shape;
		row.Frame = frame;
		row.Extent = extent;
		return row;
	}

	std::vector<glm::vec3> BoxCorners(const core::CFrame &frame, glm::vec3 half) {
		std::vector<glm::vec3> corners;
		for (uint32_t corner = 0; corner < 8; ++corner)
			corners.push_back(Glm(frame.PointToWorldSpace(
				{corner & 1 ? half.x : -half.x, corner & 2 ? half.y : -half.y, corner & 4 ? half.z : -half.z}
			)));
		return corners;
	}

	std::vector<glm::vec3> BoxAxes(const core::CFrame &frame) {
		return {
			Glm(frame.VectorToWorldSpace(core::Vector3::XAxis)),
			Glm(frame.VectorToWorldSpace(core::Vector3::YAxis)),
			Glm(frame.VectorToWorldSpace(core::Vector3::ZAxis))
		};
	}

	// How far two convex solids are into each other, by separating axes: their
	// faces' normals and the crossings of their edges. Negative when apart.
	float Overlap(
		const std::vector<glm::vec3> &a,
		const std::vector<glm::vec3> &b,
		const std::vector<glm::vec3> &faces,
		const std::vector<glm::vec3> &edgesA,
		const std::vector<glm::vec3> &edgesB
	) {
		std::vector<glm::vec3> axes = faces;
		for (const glm::vec3 &one : edgesA)
			for (const glm::vec3 &two : edgesB)
				axes.push_back(glm::cross(one, two));
		float least = 1e9f;
		for (glm::vec3 axis : axes) {
			if (glm::length(axis) < 1e-4f) continue;
			axis = glm::normalize(axis);
			float lowA = 1e9f, highA = -1e9f, lowB = 1e9f, highB = -1e9f;
			for (const glm::vec3 &p : a) {
				lowA = std::min(lowA, glm::dot(p, axis));
				highA = std::max(highA, glm::dot(p, axis));
			}
			for (const glm::vec3 &p : b) {
				lowB = std::min(lowB, glm::dot(p, axis));
				highB = std::max(highB, glm::dot(p, axis));
			}
			least = std::min(least, std::min(highA - lowB, highB - lowA));
		}
		return least;
	}

	void Step(
		Renderer &renderer,
		std::span<const GpuBodyFieldView> views,
		const GpuBodyObstacles &obstacles,
		uint32_t steps = 1
	) {
		REQUIRE(
			StepGpuBodies(renderer, COLLIDER_WORLD, views, float(steps) * GPU_BODY_STEP_SECONDS, &obstacles)
		);
	}
}

TEST_CASE(
	"device boxes rest on the world's boxes, balls and hulls, and fall when the floor goes",
	"[render][bodies][gpu]"
) {
	test::FixtureDevice device;
	device.Initialise();
	constexpr float HALF = 0.2f;
	GpuBodyFieldView view = OpenField(ecs::Entity{4}, {0.0f, 0.0f, 0.0f}, {4.0f, 8.0f, 4.0f}, 256);
	view.Field.Shapes[0].Kind = scene::GpuBodyShapeKind::Box;
	view.Field.Shapes[0].HalfExtent = {HALF, HALF, HALF};
	AskBurst(view, 200, {0.0f, -1.0f, 0.0f}, {3.5f, 2.0f, 3.5f}, 0);

	// A floor, a ball half sunk in it, a ramp and a squat pyramid.
	const core::CFrame floor(core::Vector3(0.0f, -6.0f, 0.0f));
	const core::Vector3 floorHalf{4.0f, 0.5f, 4.0f};
	const glm::vec3 ballCentre{1.5f, -5.5f, 1.8f};
	const float ballRadius = 0.9f;
	const core::CFrame ramp(
		core::Vector3(-2.0f, -5.0f, 0.0f), glm::angleAxis(glm::radians(25.0f), glm::vec3(0.0f, 0.0f, 1.0f))
	);
	const glm::vec3 rampHalf{1.5f, 0.2f, 1.8f};
	const core::CFrame pyramidFrame(core::Vector3(1.5f, -5.5f, -2.0f));
	auto pyramid = std::make_shared<GpuBodyGeometry>();
	pyramid->Points = {
		{-1.2f, 0.0f, -1.2f}, {1.2f, 0.0f, -1.2f}, {-1.2f, 0.0f, 1.2f}, {1.2f, 0.0f, 1.2f}, {0.0f, 0.8f, 0.0f}
	};

	GpuBodyObstacles obstacles;
	obstacles.Rows = {
		Obstacle(1, scene::ShapeKind::Box, floor, floorHalf),
		Obstacle(
			2,
			scene::ShapeKind::Sphere,
			core::CFrame(core::Vector3(ballCentre.x, ballCentre.y, ballCentre.z)),
			{ballRadius, ballRadius, ballRadius}
		),
		Obstacle(3, scene::ShapeKind::Box, ramp, {rampHalf.x, rampHalf.y, rampHalf.z}),
		Obstacle(4, scene::ShapeKind::Hull, pyramidFrame, {2.4f, 0.8f, 2.4f}),
	};
	obstacles.Rows[3].Geometry = pyramid;
	// Walls, so what bounces off the slopes stays in the field.
	for (uint32_t side = 0; side < 4; ++side) {
		const float sign = side % 2 == 0 ? 1.0f : -1.0f;
		const bool alongX = side < 2;
		obstacles.Rows.push_back(Obstacle(
			5 + side,
			scene::ShapeKind::Box,
			core::CFrame(
				alongX ? core::Vector3(3.9f * sign, -4.0f, 0.0f) : core::Vector3(0.0f, -4.0f, 3.9f * sign)
			),
			alongX ? core::Vector3(0.1f, 2.0f, 4.0f) : core::Vector3(4.0f, 2.0f, 0.1f)
		));
	}
	obstacles.Revision = 1;
	for (uint32_t step = 0; step < 600; ++step)
		Step(device.Render, {&view, 1}, obstacles);

	const std::vector<GpuBodyPose> bodies = ReadGpuBodies(device.Render, COLLIDER_WORLD, view.Source);
	const GpuBodyReport report = GpuBodyReportOf(device.Render, COLLIDER_WORLD, view.Source);
	CHECK(report.Obstacles == 8);
	CHECK(report.LostWorld == 0);
	CHECK(report.LostContacts == 0);
	CHECK(report.Left == 0);
	REQUIRE(bodies.size() == 200);

	std::vector<glm::vec3> pyramidPoints, pyramidFaces, pyramidEdges;
	for (const core::Vector3 &point : pyramid->Points)
		pyramidPoints.push_back(Glm(pyramidFrame.PointToWorldSpace(point)));
	pyramidFaces.push_back({0.0f, -1.0f, 0.0f});
	constexpr std::array<std::pair<int, int>, 4> SIDES{{{0, 1}, {1, 3}, {3, 2}, {2, 0}}};
	for (const auto &[one, two] : SIDES) {
		pyramidEdges.push_back(pyramidPoints[two] - pyramidPoints[one]);
		pyramidEdges.push_back(pyramidPoints[4] - pyramidPoints[one]);
		pyramidFaces.push_back(
			glm::cross(pyramidPoints[two] - pyramidPoints[one], pyramidPoints[4] - pyramidPoints[one])
		);
	}
	float deepest = -1e9f;
	size_t asleep = 0, onFloor = 0;
	float fastest = 0.0f;
	for (const GpuBodyPose &body : bodies) {
		const std::vector<glm::vec3> corners = BoxCorners(body.Frame, glm::vec3(HALF));
		const std::vector<glm::vec3> axes = BoxAxes(body.Frame);
		// The floor's top.
		float lowest = 1e9f;
		for (const glm::vec3 &corner : corners)
			lowest = std::min(lowest, corner.y);
		deepest = std::max(deepest, -5.5f - lowest);
		onFloor += lowest < -5.45f ? 1 : 0;
		// The ball: the box's point nearest its centre.
		const glm::vec3 local =
			Glm(body.Frame.PointToObjectSpace({ballCentre.x, ballCentre.y, ballCentre.z}));
		const glm::vec3 nearest = glm::clamp(local, glm::vec3(-HALF), glm::vec3(HALF));
		deepest = std::max(deepest, ballRadius - glm::length(local - nearest));
		// The ramp and the pyramid.
		std::vector<glm::vec3> faces = axes;
		const std::vector<glm::vec3> rampAxes = BoxAxes(ramp);
		faces.insert(faces.end(), rampAxes.begin(), rampAxes.end());
		deepest = std::max(deepest, Overlap(corners, BoxCorners(ramp, rampHalf), faces, axes, rampAxes));
		faces = axes;
		faces.insert(faces.end(), pyramidFaces.begin(), pyramidFaces.end());
		deepest = std::max(deepest, Overlap(corners, pyramidPoints, faces, axes, pyramidEdges));
		asleep += body.Asleep ? 1 : 0;
		fastest = std::max(fastest, body.Velocity.Magnitude());
	}
	CHECK(deepest < 0.03f);
	CHECK(fastest < 0.3f);
	CHECK(asleep > 170);
	CHECK(onFloor > 60);

	// Without the floor, what lay on it falls out of the field; what lay on the
	// rest stays.
	obstacles.Rows.erase(obstacles.Rows.begin());
	++obstacles.Revision;
	for (uint32_t step = 0; step < 120; ++step)
		Step(device.Render, {&view, 1}, obstacles);
	const size_t left = ReadGpuBodies(device.Render, COLLIDER_WORLD, view.Source).size();
	CHECK(left <= bodies.size() - onFloor);
	CHECK(left > 20);
	REQUIRE(StepGpuBodies(device.Render, COLLIDER_WORLD, {}, 0.0f));
}

TEST_CASE(
	"device balls and capsules rolling over the seams of nearly flat ground never sink into it",
	"[render][bodies][gpu]"
) {
	test::FixtureDevice device;
	device.Initialise();
	constexpr float RADIUS = 0.2f, HALF = 0.5f, CORE = HALF - RADIUS;
	// Swells in a shallow dish. Where two triangles bend away from each other it
	// is by less than three degrees, too little to be an edge anything catches on.
	constexpr int CELLS = 24;
	constexpr float CELL = 0.5f;
	const auto height = [](float x, float z) {
		return -2.0f + 0.02f * (x * x + z * z) + 0.03f * (std::sin(1.7f * x) + std::sin(1.9f * z));
	};
	auto ground = std::make_shared<GpuBodyGeometry>();
	for (int j = 0; j <= CELLS; ++j)
		for (int i = 0; i <= CELLS; ++i) {
			const float x = CELL * float(i - CELLS / 2), z = CELL * float(j - CELLS / 2);
			ground->Points.push_back({x, height(x, z), z});
		}
	for (int j = 0; j < CELLS; ++j)
		for (int i = 0; i < CELLS; ++i) {
			const uint32_t a = j * (CELLS + 1) + i, b = a + 1, c = a + CELLS + 1, d = c + 1;
			ground->Indices.insert(ground->Indices.end(), {a, c, b, b, c, d});
		}
	GpuBodyFieldView view = OpenField(ecs::Entity{7}, {0.0f, 0.0f, 0.0f}, {6.0f, 3.0f, 6.0f}, 256);
	view.Field.Shapes[0].Kind = scene::GpuBodyShapeKind::Sphere;
	view.Field.Shapes[0].HalfExtent = {RADIUS, RADIUS, RADIUS};
	view.Field.Shapes[1].Kind = scene::GpuBodyShapeKind::Capsule;
	view.Field.Shapes[1].HalfExtent = {RADIUS, HALF, RADIUS};
	AskBurst(view, 80, {0.0f, -0.6f, 0.0f}, {4.5f, 0.3f, 4.5f}, 0);
	AskBurst(view, 40, {0.0f, 0.8f, 0.0f}, {4.5f, 0.3f, 4.5f}, 1);
	GpuBodyObstacles obstacles;
	obstacles.Rows = {Obstacle(1, scene::ShapeKind::Mesh, core::CFrame(), {12.0f, 2.0f, 12.0f})};
	obstacles.Rows[0].Geometry = ground;
	obstacles.Revision = 1;

	// How far a ball, or the end of a capsule, is into the triangle under it.
	const auto sunk = [&](core::Vector3 at) {
		const float u = std::clamp(at.X / CELL + CELLS / 2, 0.0f, CELLS - 0.001f);
		const float v = std::clamp(at.Z / CELL + CELLS / 2, 0.0f, CELLS - 0.001f);
		const int i = int(u), j = int(v);
		const float s = u - float(i), t = v - float(j);
		const auto corner = [&](int di, int dj) { return ground->Points[(j + dj) * (CELLS + 1) + i + di]; };
		const bool near = s + t <= 1.0f;
		const core::Vector3 a = near ? corner(0, 0) : corner(1, 1), b = corner(1, 0), c = corner(0, 1);
		core::Vector3 up = (b - a).Cross(c - a).Unit();
		if (up.Y < 0.0f) up = up * -1.0f;
		return RADIUS - up.Dot(at - a);
	};
	float deepest = -1.0f;
	// Eight seconds, two steps in a frame as at 30 frames a second, and a look after each frame.
	for (uint32_t frame = 0; frame < 240; ++frame) {
		Step(device.Render, {&view, 1}, obstacles, 2);
		for (const GpuBodyPose &body : ReadGpuBodies(device.Render, COLLIDER_WORLD, view.Source))
			for (const float end : {-1.0f, 1.0f})
				deepest = std::max(
					deepest,
					sunk(body.Frame.PointToWorldSpace({0.0f, body.Shape == 1 ? end * CORE : 0.0f, 0.0f}))
				);
	}
	CHECK(GpuBodyReportOf(device.Render, COLLIDER_WORLD, view.Source).Left == 0);
	CHECK(GpuBodyReportOf(device.Render, COLLIDER_WORLD, view.Source).Alive == 120);
	CHECK(deepest < 0.005f);
	REQUIRE(StepGpuBodies(device.Render, COLLIDER_WORLD, {}, 0.0f));
}

TEST_CASE("device bodies settle in a mesh bowl and ride a moving platform", "[render][bodies][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	constexpr float RADIUS = 0.2f;

	// A bowl of triangles with ripples in it, open to the sky.
	const auto height = [](float x, float z) {
		return -5.0f + 0.06f * (x * x + z * z) + 0.15f * std::sin(1.3f * x) * std::cos(1.1f * z);
	};
	auto bowl = std::make_shared<GpuBodyGeometry>();
	constexpr int CELLS = 24;
	for (int j = 0; j <= CELLS; ++j)
		for (int i = 0; i <= CELLS; ++i) {
			const float x = -6.0f + 12.0f * float(i) / CELLS, z = -6.0f + 12.0f * float(j) / CELLS;
			bowl->Points.push_back({x, height(x, z), z});
		}
	for (int j = 0; j < CELLS; ++j)
		for (int i = 0; i < CELLS; ++i) {
			const uint32_t a = j * (CELLS + 1) + i, b = a + 1, c = a + CELLS + 1, d = c + 1;
			bowl->Indices.insert(bowl->Indices.end(), {a, c, b, b, c, d});
		}
	// Between the bowl's corners it is flat, so the ripples are what the mesh says.
	const auto surface = [&](float x, float z) {
		const float u = (x + 6.0f) / 12.0f * CELLS, v = (z + 6.0f) / 12.0f * CELLS;
		const int i = std::clamp(int(u), 0, CELLS - 1), j = std::clamp(int(v), 0, CELLS - 1);
		const float s = u - float(i), t = v - float(j);
		const auto at = [&](int di, int dj) { return bowl->Points[(j + dj) * (CELLS + 1) + i + di].Y; };
		return s + t <= 1.0f
				   ? at(0, 0) + s * (at(1, 0) - at(0, 0)) + t * (at(0, 1) - at(0, 0))
				   : at(1, 1) + (1.0f - s) * (at(0, 1) - at(1, 1)) + (1.0f - t) * (at(1, 0) - at(1, 1));
	};

	GpuBodyFieldView inBowl = OpenField(ecs::Entity{5}, {0.0f, 0.0f, 0.0f}, {4.0f, 8.0f, 4.0f}, 256);
	inBowl.Field.Shapes[0].Kind = scene::GpuBodyShapeKind::Sphere;
	inBowl.Field.Shapes[0].HalfExtent = {RADIUS, RADIUS, RADIUS};
	inBowl.Field.Shapes[1].Kind = scene::GpuBodyShapeKind::Box;
	inBowl.Field.Shapes[1].HalfExtent = {RADIUS, RADIUS, RADIUS};
	AskBurst(inBowl, 80, {0.0f, -2.0f, 0.0f}, {2.5f, 1.0f, 2.5f}, 0);
	AskBurst(inBowl, 80, {0.0f, 0.0f, 0.0f}, {2.5f, 1.0f, 2.5f}, 1);

	// Twenty metres off, a platform sliding along x under a heap of boxes.
	const core::Vector3 away{20.0f, 0.0f, 0.0f};
	GpuBodyFieldView onPlatform = OpenField(ecs::Entity{6}, away, {4.0f, 8.0f, 4.0f}, 64);
	onPlatform.Field.Shapes[0].Kind = scene::GpuBodyShapeKind::Box;
	onPlatform.Field.Shapes[0].HalfExtent = {RADIUS, RADIUS, RADIUS};
	AskBurst(onPlatform, 9, away + core::Vector3{-1.5f, -3.7f, 0.0f}, {0.9f, 0.1f, 0.9f}, 0);
	const float speed = 0.5f;
	const core::Vector3 platformHalf{1.6f, 0.25f, 1.6f};

	GpuBodyObstacles obstacles;
	obstacles.Rows = {
		Obstacle(1, scene::ShapeKind::Mesh, core::CFrame(), {12.0f, 2.0f, 12.0f}),
		Obstacle(
			2, scene::ShapeKind::Box, core::CFrame(away + core::Vector3{-1.5f, -4.5f, 0.0f}), platformHalf
		),
	};
	obstacles.Rows[0].Geometry = bowl;
	obstacles.Rows[1].Linear = {speed, 0.0f, 0.0f};
	const std::array<GpuBodyFieldView, 2> views{inBowl, onPlatform};
	constexpr uint32_t STEPS = 360;
	uint32_t touching = 0;
	for (uint32_t step = 0; step < STEPS; ++step) {
		obstacles.Rows[1].Frame = core::CFrame(
			away + core::Vector3{-1.5f + speed * GPU_BODY_STEP_SECONDS * float(step), -4.5f, 0.0f}
		);
		++obstacles.Revision;
		Step(device.Render, views, obstacles);
		touching =
			std::max(touching, GpuBodyReportOf(device.Render, COLLIDER_WORLD, inBowl.Source).WorldPairs);
	}

	const std::vector<GpuBodyPose> settled = ReadGpuBodies(device.Render, COLLIDER_WORLD, inBowl.Source);
	const GpuBodyReport bowlReport = GpuBodyReportOf(device.Render, COLLIDER_WORLD, inBowl.Source);
	CHECK(bowlReport.Obstacles == 2);
	CHECK(touching > 0);
	CHECK(bowlReport.LostWorld == 0);
	CHECK(bowlReport.Left == 0);
	REQUIRE(settled.size() == 160);
	float deepest = -1e9f, fastest = 0.0f;
	size_t asleep = 0;
	for (const GpuBodyPose &body : settled) {
		if (body.Shape == 0) {
			const core::Vector3 at = body.Frame.Position;
			deepest = std::max(deepest, RADIUS - (at.Y - surface(at.X, at.Z)));
		} else
			for (const glm::vec3 &corner : BoxCorners(body.Frame, glm::vec3(RADIUS)))
				deepest = std::max(deepest, surface(corner.x, corner.z) - corner.y);
		fastest = std::max(fastest, body.Velocity.Magnitude());
		asleep += body.Asleep ? 1 : 0;
	}
	CHECK(deepest < 0.03f);
	CHECK(fastest < 0.3f);
	CHECK(asleep > 140);

	// Riders keep up with the platform and stay on it.
	const std::vector<GpuBodyPose> riders = ReadGpuBodies(device.Render, COLLIDER_WORLD, onPlatform.Source);
	CHECK(GpuBodyReportOf(device.Render, COLLIDER_WORLD, onPlatform.Source).Left == 0);
	REQUIRE(riders.size() == 9);
	const float platformX = -1.5f + speed * GPU_BODY_STEP_SECONDS * float(STEPS - 1);
	const float top = -4.5f + platformHalf.Y;
	for (const GpuBodyPose &body : riders) {
		const core::Vector3 at = body.Frame.Position;
		float lowest = 1e9f;
		for (const glm::vec3 &corner : BoxCorners(body.Frame, glm::vec3(RADIUS)))
			lowest = std::min(lowest, corner.y);
		CHECK(lowest > top - 0.03f);
		CHECK(std::abs(at.X - platformX) < platformHalf.X);
		CHECK(std::abs(body.Velocity.X - speed) < 0.1f);
	}
	REQUIRE(StepGpuBodies(device.Render, COLLIDER_WORLD, {}, 0.0f));
}

TEST_CASE(
	"a world hands its fields the solid colliders inside them, and how fast they move", "[render][bodies]"
) {
	scene::RegisterSceneClasses();
	ecs::Store store("body-colliders");
	const ecs::Entity field = store.CreateInstance(ecs::Classes::Find(core::Name("GpuBodyField")), "Rubble");
	store.Set(field, scene::Transform{core::CFrame()});
	auto definition = *store.Get<scene::GpuBodyField>(field);
	definition.HalfExtent = {8.0f, 8.0f, 8.0f};
	store.Set(field, definition);
	const auto collider = [&](const char *name, core::Vector3 at, scene::ShapeKind shape, bool trigger) {
		const ecs::Entity made = store.Create(name);
		store.Set(made, scene::Transform{core::CFrame(at)});
		scene::Collider held;
		held.Extent = {2.0f, 0.5f, 2.0f};
		held.Shape = shape;
		held.Trigger = trigger;
		store.Set(made, held);
		return made;
	};
	const ecs::Entity floor = collider("Floor", {0.0f, -6.0f, 0.0f}, scene::ShapeKind::Box, false);
	collider("Far", {100.0f, 0.0f, 0.0f}, scene::ShapeKind::Box, false);
	collider("Ghost", {0.0f, 0.0f, 0.0f}, scene::ShapeKind::Box, true);
	const ecs::Entity ball = collider("Ball", {0.0f, 8.5f, 0.0f}, scene::ShapeKind::Sphere, false);
	const ecs::Entity lift = collider("Lift", {2.0f, 0.0f, 0.0f}, scene::ShapeKind::Box, false);

	std::vector<GpuBodyFieldView> fields;
	CollectGpuBodyFields(store, fields);
	GpuBodyObstacles obstacles;
	CollectGpuBodyObstacles(store, fields, obstacles);
	// The far part and the trigger are left out; the ball reaches in from above.
	REQUIRE(obstacles.Rows.size() == 3);
	CHECK(obstacles.Rows[0].Source == floor);
	CHECK(obstacles.Rows[1].Source == ball);
	CHECK(obstacles.Rows[1].Shape == scene::ShapeKind::Sphere);
	CHECK(obstacles.Rows[2].Source == lift);
	CHECK(obstacles.Rows[2].Linear == core::Vector3{});
	const uint64_t first = obstacles.Revision;

	// Nothing ticked: nothing is read again.
	CollectGpuBodyObstacles(store, fields, obstacles);
	CHECK(obstacles.Revision == first);

	// A script slides the lift a tenth of a metre in one tick of a sixtieth.
	store.AdvanceTick(1.0f / 60.0f);
	store.Set(lift, scene::Transform{core::CFrame(core::Vector3{2.1f, 0.0f, 0.0f})});
	CollectGpuBodyObstacles(store, fields, obstacles);
	CHECK(obstacles.Revision != first);
	REQUIRE(obstacles.Rows.size() == 3);
	CHECK(obstacles.Rows[2].Linear.X == Catch::Approx(6.0f).margin(0.01));
	CHECK(obstacles.Rows[0].Linear == core::Vector3{});

	// It stops.
	store.AdvanceTick(1.0f / 60.0f);
	CollectGpuBodyObstacles(store, fields, obstacles);
	CHECK(obstacles.Rows[2].Linear == core::Vector3{});

	// A field that keeps out of the world, told so a write later, hands it
	// nothing.
	definition.CollideWithWorld = false;
	store.Set(field, definition);
	CollectGpuBodyFields(store, fields);
	CollectGpuBodyObstacles(store, fields, obstacles);
	REQUIRE(fields.size() == 1);
	CHECK_FALSE(fields[0].Field.CollideWithWorld);
	CHECK(obstacles.Rows.empty());
}

TEST_CASE("bodies meet a mesh as it is now, after it was written over", "[render][bodies]") {
	scene::RegisterSceneClasses();
	ecs::Store store("body-edited-mesh");
	const ecs::Entity field = store.CreateInstance(ecs::Classes::Find(core::Name("GpuBodyField")), "Rubble");
	store.Set(field, scene::Transform{core::CFrame()});
	auto definition = *store.Get<scene::GpuBodyField>(field);
	definition.HalfExtent = {8.0f, 8.0f, 8.0f};
	store.Set(field, definition);

	// A sheet of two triangles at a height, with the same counts whatever it is.
	const core::Name name("sheet");
	const auto lay = [&](float height) {
		const std::array<core::Vector3, 4> points{
			core::Vector3{-2.0f, height, -2.0f},
			core::Vector3{2.0f, height, -2.0f},
			core::Vector3{-2.0f, height, 2.0f},
			core::Vector3{2.0f, height, 2.0f},
		};
		constexpr std::array<uint32_t, 6> INDICES{0, 2, 1, 1, 2, 3};
		scene::BakeCollisionShapes(*store.ResourceMutable<scene::CollisionShapes>(), name, points, INDICES);
	};
	store.SetResource(scene::CollisionShapes{});
	lay(0.0f);
	const auto sheet = [&](const char *called, scene::ShapeKind shape) {
		const ecs::Entity made = store.Create(called);
		store.Set(made, scene::Transform{core::CFrame()});
		scene::Collider held;
		held.Extent = {2.0f, 2.0f, 2.0f};
		held.Shape = shape;
		held.Geometry = name;
		store.Set(made, held);
	};
	sheet("One", scene::ShapeKind::Mesh);
	sheet("Two", scene::ShapeKind::Mesh);

	std::vector<GpuBodyFieldView> fields;
	CollectGpuBodyFields(store, fields);
	GpuBodyObstacles obstacles;
	CollectGpuBodyObstacles(store, fields, obstacles);
	REQUIRE(obstacles.Rows.size() == 2);
	REQUIRE(obstacles.Rows[0].Geometry != nullptr);
	CHECK(obstacles.Rows[0].Geometry == obstacles.Rows[1].Geometry);
	CHECK(obstacles.Rows[0].Geometry->Points.front().Y == 0.0f);
	const auto first = obstacles.Rows[0].Geometry;

	// A tick that leaves it alone copies nothing.
	store.AdvanceTick(1.0f / 60.0f);
	CollectGpuBodyObstacles(store, fields, obstacles);
	CHECK(obstacles.Rows[0].Geometry == first);
	const uint64_t before = obstacles.Revision;

	store.AdvanceTick(1.0f / 60.0f);
	lay(1.5f);
	CollectGpuBodyObstacles(store, fields, obstacles);
	CHECK(obstacles.Revision != before);
	REQUIRE(obstacles.Rows.size() == 2);
	for (const GpuBodyObstacle &row : obstacles.Rows)
		CHECK(row.Geometry->Points.front().Y == 1.5f);
}
