#include "../RenderFixture.hpp"
#include "bodies/BodyShapes.hpp"

#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_gpu.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.devicebodies");

namespace {
	constexpr GpuBodyWorld BODY_WORLD{7, {}};

	scene::GpuBodyShape BodyShapeOf(scene::GpuBodyShapeKind kind, core::Vector3 half) {
		scene::GpuBodyShape shape;
		shape.Kind = kind;
		shape.HalfExtent = half;
		return shape;
	}

	// A field with walls, so a heap needs nothing else to rest on.
	GpuBodyFieldView WalledField(uint32_t bodies, core::Vector3 half) {
		GpuBodyFieldView view;
		view.Source = ecs::Entity{3};
		view.DefinitionRevision = 1;
		view.Gravity = {0.0f, -9.81f, 0.0f};
		view.Field.MaxBodies = bodies;
		view.Field.HalfExtent = half;
		view.Field.SolidBounds = true;
		return view;
	}

	void
	AskBurst(GpuBodyFieldView &view, uint32_t count, core::Vector3 at, core::Vector3 region, uint8_t shape) {
		scene::GpuBodyCommand command;
		command.Count = count;
		command.Sequence = view.Field.NextCommand++;
		command.Seed = 11 + command.Sequence;
		command.Shape = shape;
		command.Frame = core::CFrame(at);
		command.Region = region;
		view.Field.Commands.push_back(command);
		++view.DefinitionRevision;
	}

	// How far two equal cubes are into each other, negative when apart.
	float CubeOverlap(const GpuBodyPose &a, const GpuBodyPose &b, float half) {
		const auto axes = [](const GpuBodyPose &pose) { return glm::mat3_cast(pose.Frame.Rotation()); };
		const glm::mat3 one = axes(a), two = axes(b);
		const core::Vector3 between = b.Frame.Position - a.Frame.Position;
		const glm::vec3 apart(between.X, between.Y, between.Z);
		float least = 1e9f;
		const auto test = [&](glm::vec3 axis) {
			const float length = glm::length(axis);
			if (length < 1e-3f) return;
			axis /= length;
			float reach = 0.0f;
			for (int at = 0; at < 3; ++at)
				reach += half * (std::abs(glm::dot(one[at], axis)) + std::abs(glm::dot(two[at], axis)));
			least = std::min(least, reach - std::abs(glm::dot(apart, axis)));
		};
		for (int i = 0; i < 3; ++i) {
			test(one[i]);
			test(two[i]);
			for (int j = 0; j < 3; ++j)
				test(glm::cross(one[i], two[j]));
		}
		return least;
	}

	// A frame waits for the device by its own fences and these steps have none. On a
	// slow driver they would queue up until it can map no more memory, so the device
	// catches up every so often.
	void RunSteps(
		Renderer &renderer,
		std::span<const GpuBodyFieldView> fields,
		uint32_t steps,
		float seconds = GPU_BODY_STEP_SECONDS
	) {
		for (uint32_t step = 0; step < steps; ++step) {
			REQUIRE(StepGpuBodies(renderer, BODY_WORLD, fields, seconds));
			if (step % 30 == 29)
				REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(renderer.Backend().Device)));
		}
	}

	void RunSteps(Renderer &renderer, const GpuBodyFieldView &view, uint32_t steps) {
		RunSteps(renderer, std::span(&view, 1), steps);
	}
}

TEST_CASE("a body shape's row holds its mass, its inertia and a closed hull", "[render][bodies]") {
	const BodyShapeRow ball =
		BodyShapeRowOf(BodyShapeOf(scene::GpuBodyShapeKind::Sphere, {0.5f, 0.5f, 0.5f}));
	CHECK(ball.Inertia.w == Catch::Approx(1000.0f * 4.0f / 3.0f * 3.14159265f * 0.125f));
	CHECK(ball.Inertia.x == Catch::Approx(0.1f));
	CHECK(ball.PointCount == 0);

	const BodyShapeRow box = BodyShapeRowOf(BodyShapeOf(scene::GpuBodyShapeKind::Box, {0.5f, 1.0f, 2.0f}));
	CHECK(box.Inertia.w == Catch::Approx(8000.0f));
	CHECK(box.PointCount == 8);
	CHECK(box.FaceCount == 6);
	CHECK(box.EdgeCount == 12);
	CHECK(box.Size.w == Catch::Approx(std::sqrt(5.25f)));
	// The three principal values in some order.
	std::array<float, 3> values{box.Inertia.x, box.Inertia.y, box.Inertia.z};
	std::ranges::sort(values);
	CHECK(values[0] == Catch::Approx((1.0f + 4.0f) / 12.0f));
	CHECK(values[1] == Catch::Approx((1.0f + 16.0f) / 12.0f));
	CHECK(values[2] == Catch::Approx((4.0f + 16.0f) / 12.0f));

	scene::GpuBodyShape wedge = BodyShapeOf(scene::GpuBodyShapeKind::Hull, {1.0f, 1.0f, 1.0f});
	wedge.Points = {{0, 0, 0}, {2, 0, 0}, {0, 1, 0}, {0, 0, 3}, {2, 0, 3}, {0, 1, 3}};
	const BodyShapeRow hull = BodyShapeRowOf(wedge);
	CHECK(hull.Inertia.w == Catch::Approx(3000.0f));
	CHECK(hull.Centre.x == Catch::Approx(2.0f / 3.0f));
	CHECK(hull.Centre.y == Catch::Approx(1.0f / 3.0f));
	CHECK(hull.Centre.z == Catch::Approx(1.5f));
	// Every corner is on or behind every face, and each face has corners on it.
	for (const BodyShapeRow &row : {box, hull}) {
		CHECK(row.PointCount - row.EdgeCount + row.FaceCount == 2);
		for (uint32_t face = 0; face < row.FaceCount; ++face) {
			uint32_t on = 0;
			for (uint32_t point = 0; point < row.PointCount; ++point) {
				const float height =
					glm::dot(glm::vec3(row.Planes[face]), glm::vec3(row.Points[point])) - row.Planes[face].w;
				CHECK(height < 1e-4f);
				on += height > -1e-4f ? 1 : 0;
			}
			CHECK(on == row.Faces[face] >> 16);
		}
	}
}

TEST_CASE("device bodies fall, pile up in their walls and go to sleep", "[render][bodies][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	using Kind = scene::GpuBodyShapeKind;
	const struct {
		const char *Name;
		scene::GpuBodyShape Shape;
		// How near a wall a centre can be.
		float Least;
		bool Full;
	} cases[] = {
		{"spheres", BodyShapeOf(Kind::Sphere, {0.25f, 0.25f, 0.25f}), 0.25f, false},
		{"boxes", BodyShapeOf(Kind::Box, {0.25f, 0.25f, 0.25f}), 0.25f, false},
		{"boxes in full floats", BodyShapeOf(Kind::Box, {0.25f, 0.25f, 0.25f}), 0.25f, true},
		{"capsules", BodyShapeOf(Kind::Capsule, {0.15f, 0.4f, 0.15f}), 0.15f, false},
	};
	// All in one world and in the same place: a field knows nothing of another's bodies.
	std::vector<GpuBodyFieldView> fields;
	for (const auto &wanted : cases) {
		GpuBodyFieldView &view = fields.emplace_back(WalledField(1024, {2.0f, 16.0f, 2.0f}));
		view.Source = ecs::Entity{uint32_t(20 + fields.size())};
		view.Field.Shapes[0] = wanted.Shape;
		view.Field.FullPrecision = wanted.Full;
		AskBurst(view, 512, {0.0f, -12.0f, 0.0f}, {1.8f, 3.0f, 1.8f}, 0);
	}
	// How many sleep and how many still move, some of which may roll about on top.
	constexpr size_t SLEEPERS = 480, MOVERS = 5;
	const auto count = [](const std::vector<GpuBodyPose> &bodies) {
		const auto asleep =
			std::ranges::count_if(bodies, [](const GpuBodyPose &body) { return body.Asleep; });
		const auto moving = std::ranges::count_if(bodies, [](const GpuBodyPose &body) {
			return body.Velocity.Magnitude() > 0.3f;
		});
		return std::array{size_t(asleep), size_t(moving)};
	};
	// Most are down after five seconds, and up to fifteen are given for enough of them to sleep.
	// Two steps go in a frame, as at 30 frames a second.
	const auto rests = [&](const GpuBodyFieldView &view) {
		const auto [asleep, moving] = count(ReadGpuBodies(device.Render, BODY_WORLD, view.Source));
		return asleep > SLEEPERS && moving <= MOVERS;
	};
	for (int second = 0; second < 15; ++second) {
		RunSteps(device.Render, fields, 30, 2.0f * GPU_BODY_STEP_SECONDS);
		if (second > 3 && std::ranges::all_of(fields, rests)) break;
	}
	for (size_t field = 0; field < fields.size(); ++field) {
		const auto &wanted = cases[field];
		const GpuBodyFieldView &view = fields[field];
		INFO(wanted.Name);
		const std::vector<GpuBodyPose> bodies = ReadGpuBodies(device.Render, BODY_WORLD, view.Source);
		const GpuBodyReport report = GpuBodyReportOf(device.Render, BODY_WORLD, view.Source);
		REQUIRE(bodies.size() == 512);
		CHECK(report.StateBytes == (wanted.Full ? 64 : 32));
		CHECK(report.LostPairs + report.LostContacts + report.LostCells + report.Left == 0);
		float widest = 0.0f;
		const auto [asleep, moving] = count(bodies);
		std::vector<float> overlaps, heights;
		for (size_t one = 0; one < bodies.size(); ++one) {
			const GpuBodyPose &body = bodies[one];
			const core::Vector3 at = body.Frame.Position;
			heights.push_back(at.Y + 16.0f - wanted.Least);
			widest = std::max({widest, std::abs(at.X), std::abs(at.Z)});
			for (size_t two = one + 1; two < bodies.size(); ++two) {
				// Cubes further apart than their corners reach share nothing.
				if ((at - bodies[two].Frame.Position).MagnitudeSquared() > 0.75f) continue;
				const float overlap =
					wanted.Shape.Kind == Kind::Box
						? CubeOverlap(body, bodies[two], 0.25f)
						: 2.0f * wanted.Least - (at - bodies[two].Frame.Position).Magnitude();
				if (overlap > 0.0f) overlaps.push_back(overlap);
			}
		}
		// Nine metres of them press the lowest into the floor. No two runs pile up
		// alike, so one body may be pressed harder than the rest.
		std::ranges::sort(heights);
		CHECK(heights[heights.size() / 100] > -0.05f);
		CHECK(heights[0] > -0.1f);
		CHECK(widest < 2.0f - wanted.Least + 0.05f);
		CHECK(moving <= MOVERS);
		CHECK(asleep > SLEEPERS);
		// Two capsules' centres say nothing about their ends.
		if (wanted.Shape.Kind != Kind::Capsule) {
			REQUIRE(overlaps.size() > 100);
			std::ranges::sort(overlaps);
			CHECK(overlaps[overlaps.size() / 2] < 0.01f);
			CHECK(overlaps[overlaps.size() * 95 / 100] < 0.04f);
		}
	}
}

TEST_CASE("a column of device boxes stands", "[render][bodies][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	GpuBodyFieldView view = WalledField(64, {8.0f, 16.0f, 8.0f});
	view.Field.Shapes[0] = BodyShapeOf(scene::GpuBodyShapeKind::Box, {0.25f, 0.25f, 0.25f});
	for (uint32_t box = 0; box < 10; ++box)
		AskBurst(view, 1, {0.02f * float(box % 2), -15.7f + 0.55f * float(box), 0.0f}, {0.2f, 0.2f, 0.2f}, 0);
	// The same column in full floats, in a field of its own, comes to rest
	// within 6 mm of the packed one, the top of a 5 m column furthest.
	GpuBodyFieldView full = view;
	full.Source = ecs::Entity{8};
	full.Field.FullPrecision = true;
	for (uint32_t step = 0; step < 240; ++step)
		REQUIRE(StepGpuBodies(device.Render, BODY_WORLD, std::array{view, full}, GPU_BODY_STEP_SECONDS));
	const std::vector<GpuBodyPose> bodies = ReadGpuBodies(device.Render, BODY_WORLD, view.Source);
	const std::vector<GpuBodyPose> floats = ReadGpuBodies(device.Render, BODY_WORLD, full.Source);
	CHECK(GpuBodyReportOf(device.Render, BODY_WORLD, view.Source).StateBytes == 32);
	CHECK(GpuBodyReportOf(device.Render, BODY_WORLD, full.Source).StateBytes == 64);
	REQUIRE(bodies.size() == 10);
	REQUIRE(floats.size() == 10);
	for (uint32_t box = 0; box < 10; ++box) {
		CHECK(bodies[box].Frame.Position.Y == Catch::Approx(-15.75f + 0.5f * float(box)).margin(0.01));
		CHECK(std::abs(bodies[box].Frame.Position.X) < 0.05f);
		CHECK(bodies[box].Asleep);
		CHECK((bodies[box].Frame.Position - floats[box].Frame.Position).Magnitude() < 0.006f);
		CHECK(std::abs(glm::dot(bodies[box].Frame.Rotation(), floats[box].Frame.Rotation())) > 0.99999f);
	}
	REQUIRE(StepGpuBodies(device.Render, BODY_WORLD, std::array{view}, 0.0f));

	// Taking the bottom away wakes the rest, which land half a metre lower.
	view.Field.Shapes[1] = view.Field.Shapes[0];
	scene::GpuBodyCommand push;
	push.Kind = scene::GpuBodyCommandKind::Impulse;
	push.Sequence = view.Field.NextCommand++;
	push.Frame = core::CFrame(core::Vector3(-1.0f, -15.75f, 0.0f));
	push.Region = {1.2f, 0.0f, 0.0f};
	push.Velocity = {60.0f, 0.0f, 0.0f};
	view.Field.Commands.push_back(push);
	++view.DefinitionRevision;
	RunSteps(device.Render, view, 240);
	const std::vector<GpuBodyPose> after = ReadGpuBodies(device.Render, BODY_WORLD, view.Source);
	REQUIRE(after.size() == 10);
	CHECK(after[0].Frame.Position.X > 0.5f);
	for (uint32_t box = 1; box < 10; ++box)
		CHECK(after[box].Frame.Position.Y < bodies[box].Frame.Position.Y - 0.3f);
}

TEST_CASE("a device field keeps to its limits and forgets what it is told to", "[render][bodies][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	const auto alive = [&](const GpuBodyFieldView &view) {
		return ReadGpuBodies(device.Render, BODY_WORLD, view.Source).size();
	};
	GpuBodyFieldView view = WalledField(100, {4.0f, 8.0f, 4.0f});
	view.Field.Shapes[0] = BodyShapeOf(scene::GpuBodyShapeKind::Sphere, {0.2f, 0.2f, 0.2f});
	AskBurst(view, 60, {}, {3.0f, 3.0f, 3.0f}, 0);
	RunSteps(device.Render, view, 2);
	CHECK(alive(view) == 60);
	// The oldest make room, and a burst for more than the field keeps to it.
	AskBurst(view, 70, {}, {3.0f, 3.0f, 3.0f}, 0);
	RunSteps(device.Render, view, 4);
	CHECK(alive(view) == 100);
	AskBurst(view, 5000, {}, {3.0f, 3.0f, 3.0f}, 0);
	RunSteps(device.Render, view, 4);
	CHECK(alive(view) == 100);

	view.Field.ClearedBefore = view.Field.NextCommand;
	++view.DefinitionRevision;
	RunSteps(device.Render, view, 2);
	CHECK(alive(view) == 0);

	// Bodies with a lifetime go when it ends, and without walls the rest leave.
	AskBurst(view, 20, {}, {3.0f, 1.0f, 3.0f}, 0);
	view.Field.Commands.back().Lifetime = 0.5f;
	RunSteps(device.Render, view, 20);
	CHECK(alive(view) == 20);
	RunSteps(device.Render, view, 20);
	CHECK(alive(view) == 0);
	view.Field.SolidBounds = false;
	AskBurst(view, 20, {}, {3.0f, 1.0f, 3.0f}, 0);
	RunSteps(device.Render, view, 120);
	CHECK(alive(view) == 0);
	RunSteps(device.Render, view, 1);
	CHECK(GpuBodyReportOf(device.Render, BODY_WORLD, view.Source).Left == 20);

	// Slow frames drop time rather than falling behind.
	REQUIRE(StepGpuBodies(device.Render, BODY_WORLD, {&view, 1}, 0.5f));
	CHECK(GpuBodyReportOf(device.Render, BODY_WORLD, view.Source).DroppedSeconds > 0.4);

	// A definition out of range is refused and the last good one kept.
	view.Field.Iterations = 1000;
	++view.DefinitionRevision;
	CHECK_FALSE(StepGpuBodies(device.Render, BODY_WORLD, {&view, 1}, GPU_BODY_STEP_SECONDS));
}
