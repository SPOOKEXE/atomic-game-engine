#include "../RenderFixture.hpp"
#include "BodyTwin.hpp"

#include <engine/core/Random.hpp>
#include <engine/render/bodies/GpuCasts.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.bodycasts");

namespace {
	constexpr GpuBodyWorld CAST_WORLD{13, {}};

	GpuBodyObstacle Collider(uint32_t id, scene::ShapeKind shape, core::CFrame frame, core::Vector3 extent) {
		GpuBodyObstacle row;
		row.Source = ecs::Entity{id};
		row.Shape = shape;
		row.Frame = frame;
		row.Extent = extent;
		return row;
	}

	core::CFrame Turned(core::Vector3 at, float angle, glm::vec3 about) {
		return core::CFrame(at, glm::angleAxis(angle, glm::normalize(about)));
	}

	// Waits, which only a test may do.
	GpuCastBatch AwaitCasts(Renderer &renderer, GpuCastTicket ticket) {
		REQUIRE(ticket.IsValid());
		GpuCastBatch batch;
		GpuCastStatus status = GpuCastStatus::Pending;
		for (int tries = 0; tries < 10'000 && status == GpuCastStatus::Pending; ++tries) {
			status = CollectGpuCasts(renderer, ticket, batch);
			if (status == GpuCastStatus::Pending) SDL_Delay(1);
		}
		REQUIRE(status == GpuCastStatus::Ready);
		return batch;
	}

	core::Vector3 Between(uint32_t index, uint32_t lane, core::Vector3 low, core::Vector3 high) {
		return {
			core::Random::Range(index, lane, low.X, high.X),
			core::Random::Range(index, lane + 1, low.Y, high.Y),
			core::Random::Range(index, lane + 2, low.Z, high.Z)
		};
	}
}

TEST_CASE("casts at device bodies and colliders find what physics finds", "[render][bodies][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	// A field off the origin and turned, so a frame taken the wrong way round
	// shows.
	GpuBodyFieldView view;
	view.Source = ecs::Entity{6};
	view.DefinitionRevision = 1;
	view.Frame = Turned({10.0f, 2.0f, -6.0f}, 0.7f, {0.0f, 1.0f, 0.0f});
	view.Gravity = {0.0f, -9.81f, 0.0f};
	view.Field.MaxBodies = 1024;
	view.Field.HalfExtent = {8.0f, 8.0f, 8.0f};
	using Kind = scene::GpuBodyShapeKind;
	const auto shape = [&](size_t slot, Kind kind, core::Vector3 half) {
		view.Field.Shapes[slot].Kind = kind;
		view.Field.Shapes[slot].HalfExtent = half;
		view.Field.Shapes[slot].MinimumScale = 0.3f;
	};
	shape(0, Kind::Sphere, {0.4f, 0.4f, 0.4f});
	shape(1, Kind::Box, {0.4f, 0.2f, 0.3f});
	shape(2, Kind::Capsule, {0.2f, 0.6f, 0.2f});
	shape(3, Kind::Hull, {0.4f, 0.4f, 0.4f});
	view.Field.Shapes[3].Points = {
		{0.4f, 0, 0}, {-0.3f, 0.1f, 0}, {0, 0.4f, 0.1f}, {0.1f, -0.3f, 0}, {0, 0, 0.4f}, {0, 0.1f, -0.3f}
	};
	scene::GpuBodyCommand burst;
	burst.Count = 500;
	burst.Sequence = view.Field.NextCommand++;
	burst.Seed = 77;
	burst.Frame = view.Frame;
	burst.Region = {6.0f, 4.0f, 6.0f};
	view.Field.Commands.push_back(burst);

	const core::Vector3 middle = view.Frame.Position;
	auto hull = std::make_shared<GpuBodyGeometry>();
	hull->Points = {{-1, 0, -1}, {1, 0, -1}, {-1, 0, 1}, {1, 0, 1}, {0, 1.4f, 0}};
	auto ground = std::make_shared<GpuBodyGeometry>();
	// Coarse, since a shape cast in physics weighs at most 64 triangles at once.
	constexpr uint32_t CELLS = 12;
	constexpr float EDGE = 2.0f;
	for (uint32_t z = 0; z <= CELLS; ++z)
		for (uint32_t x = 0; x <= CELLS; ++x)
			ground->Points.push_back(
				{EDGE * float(x) - 12.0f,
				 0.6f * std::sin(1.6f * float(x)) * std::cos(1.2f * float(z)),
				 EDGE * float(z) - 12.0f}
			);
	for (uint32_t z = 0; z < CELLS; ++z)
		for (uint32_t x = 0; x < CELLS; ++x) {
			const uint32_t a = z * (CELLS + 1) + x, b = a + CELLS + 1;
			for (const uint32_t corner : {a, b, a + 1, a + 1, b, b + 1})
				ground->Indices.push_back(corner);
		}
	using Solid = scene::ShapeKind;
	GpuBodyObstacles obstacles;
	obstacles.Rows = {
		Collider(
			1, Solid::Box, Turned(middle + core::Vector3{4, -4, 0}, 0.5f, {1, 2, 3}), {1.5f, 0.4f, 2.0f}
		),
		Collider(2, Solid::Sphere, core::CFrame(middle + core::Vector3{-4, -3, 2}), {1.2f, 1.2f, 1.2f}),
		Collider(
			3, Solid::Capsule, Turned(middle + core::Vector3{0, -3, 5}, 1.1f, {1, 0, 1}), {0.5f, 1.5f, 0.5f}
		),
		Collider(4, Solid::Hull, Turned(middle + core::Vector3{0, -5, -4}, 0.4f, {0, 1, 1}), {1, 1, 1}),
		Collider(5, Solid::Mesh, core::CFrame(middle + core::Vector3{0, -6.5f, 0}), {12, 1, 12}),
	};
	obstacles.Rows[3].Geometry = hull;
	obstacles.Rows[4].Geometry = ground;
	obstacles.Revision = 1;

	// Rays, then balls as wide as a pebble and wider than any body, from inside
	// the field and outside, some starting in something.
	std::vector<GpuCast> casts;
	for (uint32_t index = 0; index < 6000; ++index) {
		const float far = index % 3 == 0 ? 20.0f : 8.0f;
		const core::Vector3 from = middle + Between(index, 1, {-far, -6.0f, -far}, {far, 9.0f, far});
		const core::Vector3 to = middle + Between(index, 5, {-7, -6, -7}, {7, 6, 7});
		const float radius =
			index < 3000 ? 0.0f : core::Random::Range(index, 9, 0.02f, index % 2 == 0 ? 0.3f : 1.5f);
		casts.push_back({from, (to - from) * core::Random::Range(index, 11, 0.3f, 3.0f), radius});
	}

	// Once with the bodies in the air and moving, once with others down and asleep.
	// The device adds up a body's contacts in whatever order they were found, so a
	// pile comes to rest a little differently every time. Neither round has one,
	// which makes both the same in every run.
	for (const bool down : {false, true}) {
		const uint32_t steps = down ? 300 : 20;
		INFO((down ? "bodies down" : "bodies in the air"));
		if (down) {
			// One layer onto a flat floor, each body clear of the next.
			view.Source = ecs::Entity{7};
			view.Field.HalfExtent = {20.0f, 8.0f, 20.0f};
			burst.Count = 400;
			burst.Sequence = view.Field.NextCommand++;
			burst.Frame = Turned(middle + core::Vector3{0, -2, 0}, 0.7f, {0.0f, 1.0f, 0.0f});
			burst.Region = {18.0f, 1.0f, 18.0f};
			view.Field.Commands = {burst};
			obstacles.Rows = {
				Collider(6, Solid::Box, core::CFrame(middle + core::Vector3{0, -5, 0}), {40, 1, 40})
			};
			obstacles.Revision = 2;
		}
		for (uint32_t step = 0; step < steps; ++step)
			REQUIRE(StepGpuBodies(device.Render, CAST_WORLD, {&view, 1}, GPU_BODY_STEP_SECONDS, &obstacles));
		const GpuCastTicket ticket = QueueGpuCasts(device.Render, CAST_WORLD, view.Source, casts);
		const std::vector<GpuBodyPose> poses = ReadGpuBodies(device.Render, CAST_WORLD, view.Source);
		const GpuCastBatch batch = AwaitCasts(device.Render, ticket);
		REQUIRE(batch.Hits.size() == casts.size());
		CHECK(poses.size() > 300);
		const auto asleep = std::ranges::count(poses, true, &GpuBodyPose::Asleep);
		CHECK((down ? asleep > 300 : asleep == 0));

		test::BodyTwin twin(view, poses, obstacles.Rows);
		// What physics says a cast of another radius meets, or nothing.
		const auto ask = [&](const GpuCast &cast, float radius) -> std::optional<physics::ColliderHit> {
			const float length = cast.Motion.Magnitude();
			if (radius <= 0.0f)
				return physics::Raycast(twin.Store, {cast.From, cast.Motion / length}, length);
			scene::Collider ball;
			ball.Shape = Solid::Sphere;
			ball.Extent = {radius, radius, radius};
			return physics::ShapeCast(twin.Store, ball, core::CFrame(cast.From), cast.Motion);
		};
		size_t bodies = 0, colliders = 0, misses = 0, starts = 0, balls = 0, tied = 0, normals = 0;
		for (size_t index = 0; index < casts.size(); ++index) {
			const GpuCast &cast = casts[index];
			const GpuCastHit &hit = batch.Hits[index];
			INFO(
				"cast " << index << " of radius " << cast.Radius << " found " << hit.Found << " at "
						<< hit.Distance
			);
			REQUIRE(hit.Complete);
			const float length = cast.Motion.Magnitude(), distance = hit.Found ? hit.Distance : length;
			if (cast.Radius > 0.0f) {
				// A fatter ball never goes further, so the answer lies between a
				// thinner one's and a fatter's. Physics moves a ball up in strides and
				// now and then a graze is a centimetre late or lost, so two fatter
				// ones are asked and the nearer taken.
				const auto reach = [&](float radius) {
					const auto found = ask(cast, radius);
					return found.has_value() ? found->Distance : length;
				};
				REQUIRE(distance <= reach(cast.Radius - 0.002f) + 0.01f);
				REQUIRE(
					distance >= std::min(reach(cast.Radius + 0.002f), reach(cast.Radius + 0.003f)) - 0.01f
				);
				++balls;
				starts += hit.Found && hit.Distance == 0.0f ? 1 : 0;
				continue;
			}
			const std::optional<physics::ColliderHit> expected = ask(cast, 0.0f);
			REQUIRE(
				distance == Catch::Approx(expected.has_value() ? expected->Distance : length).margin(1e-3)
			);
			if (!hit.Found || !expected.has_value()) {
				++misses;
				continue;
			}
			// Started in something, perhaps in several things.
			if (hit.Distance == 0.0f) {
				++starts;
				continue;
			}
			const auto body = twin.Bodies.find(expected->Owner.Id);
			const bool ofBody = body != twin.Bodies.end();
			if (ofBody ? hit.Partner != GpuBodyPartner::Body || hit.Body != body->second
					   : hit.Partner != GpuBodyPartner::Collider ||
							 hit.Collider != twin.Colliders.at(expected->Owner.Id)) {
				++tied;
				continue;
			}
			++(ofBody ? bodies : colliders);
			CHECK((hit.Position - expected->Position).Magnitude() < 2e-3f);
			// On an edge the two may name either face.
			normals += hit.Normal.Dot(expected->Normal) < 0.999f ? 1 : 0;
		}
		CHECK(balls == 3000);
		CHECK(tied < 6);
		CHECK(normals < 10);
		CHECK(bodies > (down ? 100 : 1000));
		CHECK(colliders > 200);
		CHECK(misses > 300);
		CHECK(starts > 100);
	}

	// What a caller may leave out.
	GpuCastOptions options;
	options.Bodies = false;
	for (const GpuCastHit &hit :
		 AwaitCasts(device.Render, QueueGpuCasts(device.Render, CAST_WORLD, view.Source, casts, options))
			 .Hits)
		if (hit.Found) REQUIRE(hit.Partner == GpuBodyPartner::Collider);
	options = {};
	options.Layers = 2;
	for (const GpuCastHit &hit :
		 AwaitCasts(device.Render, QueueGpuCasts(device.Render, CAST_WORLD, view.Source, casts, options))
			 .Hits)
		REQUIRE_FALSE(hit.Found);

	// Nothing unsound is queued, and only so many batches.
	const GpuCast good = casts[0];
	const float endless = std::numeric_limits<float>::infinity();
	const GpuCast bad[]{
		{good.From, {}, 0.0f},
		{good.From, {endless, 0, 0}, 0.0f},
		{{NAN, 0, 0}, good.Motion, 0.0f},
		{good.From, good.Motion, -1.0f},
		{good.From, good.Motion, MAXIMUM_GPU_CAST_RADIUS * 2.0f}
	};
	for (const GpuCast &cast : bad)
		CHECK_FALSE(QueueGpuCasts(device.Render, CAST_WORLD, view.Source, {&cast, 1}).IsValid());
	CHECK_FALSE(QueueGpuCasts(device.Render, CAST_WORLD, view.Source, {}).IsValid());
	CHECK_FALSE(QueueGpuCasts(device.Render, CAST_WORLD, ecs::Entity{99}, {&good, 1}).IsValid());
	std::vector<GpuCastTicket> tickets;
	for (size_t batch = 0; batch < MAXIMUM_GPU_CAST_BATCHES; ++batch)
		tickets.push_back(QueueGpuCasts(device.Render, CAST_WORLD, view.Source, {&good, 1}));
	CHECK(tickets.back().IsValid());
	CHECK_FALSE(QueueGpuCasts(device.Render, CAST_WORLD, view.Source, {&good, 1}).IsValid());
	DropGpuCasts(device.Render, tickets[0]);
	GpuCastBatch none;
	CHECK(CollectGpuCasts(device.Render, tickets[0], none) == GpuCastStatus::Unknown);
	CHECK(QueueGpuCasts(device.Render, CAST_WORLD, view.Source, {&good, 1}).IsValid());
}
