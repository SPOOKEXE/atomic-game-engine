#include "../RenderFixture.hpp"
#include "bodies/BodyShapes.hpp"

#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.bodyevents");

namespace {
	constexpr GpuBodyWorld EVENT_WORLD{11, {}};
	using Kind = scene::GpuBodyShapeKind;

	glm::vec3 Glm(const core::Vector3 &v) {
		return {v.X, v.Y, v.Z};
	}

	GpuBodyFieldView EventField(uint32_t bodies, core::Vector3 half) {
		GpuBodyFieldView view;
		view.Source = ecs::Entity{5};
		view.DefinitionRevision = 1;
		view.Gravity = {0.0f, -9.81f, 0.0f};
		view.Field.MaxBodies = bodies;
		view.Field.HalfExtent = half;
		view.Field.SolidBounds = true;
		view.Field.FullPrecision = true;
		return view;
	}

	scene::GpuBodyShape Listener(Kind kind, core::Vector3 half) {
		scene::GpuBodyShape shape;
		shape.Kind = kind;
		shape.HalfExtent = half;
		shape.Events = scene::gpu_body_event::ALL;
		return shape;
	}

	scene::GpuBodyCommand &Ask(GpuBodyFieldView &view, uint32_t count, core::Vector3 at, uint8_t shape) {
		scene::GpuBodyCommand command;
		command.Count = count;
		command.Sequence = view.Field.NextCommand++;
		command.Seed = 23 + command.Sequence;
		command.Shape = shape;
		command.Frame = core::CFrame(at);
		view.Field.Commands.push_back(command);
		++view.DefinitionRevision;
		return view.Field.Commands.back();
	}

	// Steps a field once at a time and hands over what each step said.
	struct Listening {
		Renderer &Render;
		uint64_t Seen = 0;
		// Where the bodies are after the last step.
		std::vector<GpuBodyPose> Bodies{};

		std::vector<GpuBodyPose> Poses(const GpuBodyFieldView &view) {
			return ReadGpuBodies(Render, EVENT_WORLD, view.Source);
		}
		std::vector<GpuBodyEvent>
		Step(const GpuBodyFieldView &view, const GpuBodyObstacles *obstacles = nullptr) {
			REQUIRE(StepGpuBodies(Render, EVENT_WORLD, {&view, 1}, GPU_BODY_STEP_SECONDS, obstacles));
			// Waiting for the bodies waits for the events before them too.
			Bodies = Poses(view);
			std::vector<GpuBodyEvent> fresh;
			for (const GpuBodyEvent &event : GpuBodyEventsOf(Render, EVENT_WORLD, view.Source))
				if (event.Sequence > Seen) fresh.push_back(event);
			if (!fresh.empty()) Seen = fresh.back().Sequence;
			return fresh;
		}
	};

	// Two bodies by slot, low first, or a body and the side of the box it is at.
	using Pair = std::pair<uint32_t, uint32_t>;
	constexpr uint32_t WALL = 1u << 31;

	Pair PairOf(const GpuBodyEvent &event) {
		if (event.Partner == GpuBodyPartner::Body)
			return {std::min(event.Body, event.OtherBody), std::max(event.Body, event.OtherBody)};
		const glm::vec3 n = Glm(event.Normal);
		const uint32_t axis = std::abs(n.x) > 0.5f ? 0 : std::abs(n.y) > 0.5f ? 1 : 2;
		return {event.Body, WALL | axis * 2 | (n[int(axis)] > 0.0f ? 1u : 0u)};
	}

	// The core of a ball or a capsule, and its radius. All of it lies within `Reach` of the middle.
	struct Round {
		glm::vec3 From, To, Middle;
		float Radius, Reach;
	};

	Round RoundOf(const GpuBodyPose &pose, const BodyShapeRow &row) {
		const glm::vec3 at = Glm(pose.Frame.Position);
		const glm::vec3 half = pose.Frame.Rotation() * glm::vec3(0.0f, row.Size.y * pose.Scale, 0.0f);
		const float radius = row.Size.x * pose.Scale;
		return {at - half, at + half, at, radius, glm::length(half) + radius};
	}

	// What `Gap` says of two that are further apart than that.
	constexpr float APART = 0.1f;

	// Whether two may be nearer than `APART`. Most pairs are not, by one axis alone.
	bool Near(const Round &a, const Round &b) {
		const float reach = a.Reach + b.Reach + APART;
		return std::abs(a.Middle.x - b.Middle.x) <= reach && std::abs(a.Middle.y - b.Middle.y) <= reach &&
			   std::abs(a.Middle.z - b.Middle.z) <= reach;
	}

	// How far apart two are, or `APART` for more than that. The
	// distance between two segments, by alternating between them from a
	// spread of starts. The distance is convex along both, so this converges.
	float Gap(const Round &a, const Round &b) {
		const auto nearest = [](const Round &on, glm::vec3 to) {
			const glm::vec3 along = on.To - on.From;
			const float square = glm::dot(along, along);
			const float share =
				square > 1e-9f ? glm::clamp(glm::dot(to - on.From, along) / square, 0.0f, 1.0f) : 0.0f;
			return on.From + along * share;
		};
		if (glm::distance(a.Middle, b.Middle) > a.Reach + b.Reach + APART) return APART;
		float least = 1e9f;
		for (const float start : {0.0f, 0.5f, 1.0f}) {
			glm::vec3 p = glm::mix(a.From, a.To, start), q = p;
			for (uint32_t turn = 0; turn < 64; ++turn) {
				q = nearest(b, p);
				p = nearest(a, q);
			}
			least = std::min(least, glm::distance(p, q));
		}
		return least - a.Radius - b.Radius;
	}
}

TEST_CASE("a burst reports the contacts its poses have", "[render][bodies][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	constexpr float HALF = 2.0f;
	GpuBodyFieldView view = EventField(256, {HALF, 8.0f, HALF});
	view.Field.CanSleep = false;
	view.Field.Restitution = 0.4f;
	view.Field.Shapes[0] = Listener(Kind::Sphere, {0.25f, 0.25f, 0.25f});
	view.Field.Shapes[0].MinimumScale = 0.5f;
	view.Field.Shapes[1] = Listener(Kind::Capsule, {0.15f, 0.4f, 0.15f});
	// A box is checked against the walls here. With other bodies it only has to
	// begin before it ends.
	view.Field.Shapes[2] = Listener(Kind::Box, {0.2f, 0.15f, 0.3f});
	std::array<BodyShapeRow, 3> rows;
	for (size_t shape = 0; shape < rows.size(); ++shape)
		rows[shape] = BodyShapeRowOf(view.Field.Shapes[shape]);
	scene::GpuBodyCommand &burst = Ask(view, 160, {0.0f, -5.0f, 0.0f}, scene::ANY_GPU_BODY_SHAPE);
	burst.Region = {1.6f, 2.0f, 1.6f};
	burst.Spread = 4.0f;

	Listening listening{device.Render};
	std::set<Pair> touching;
	std::vector<GpuBodyPose> before;
	size_t counts[3]{}, wrong = 0, unsure = 0;
	for (uint32_t step = 0; step < 240; ++step) {
		const std::vector<GpuBodyEvent> events = listening.Step(view);
		std::map<Pair, GpuBodyTouch> told;
		for (const GpuBodyEvent &event : events) {
			CHECK(told.emplace(PairOf(event), event.Kind).second);
			++counts[size_t(event.Kind)];
			CHECK(event.Impulse >= 0.0f);
			CHECK(glm::length(Glm(event.Normal)) == Catch::Approx(1.0f).margin(1e-3));
		}
		if (step == 0) {
			// Nothing was there to look at before the burst.
			for (const auto &[pair, kind] : told)
				touching.insert(pair);
			before = listening.Bodies;
			continue;
		}
		// What the poses the step started from say, for each pair in reach.
		std::map<Pair, float> gaps;
		std::vector<Round> rounds;
		for (const GpuBodyPose &pose : before)
			rounds.push_back(RoundOf(pose, rows[pose.Shape]));
		for (size_t one = 0; one < before.size(); ++one) {
			const bool box = before[one].Shape == 2;
			for (size_t two = one + 1; two < before.size() && !box; ++two)
				if (before[two].Shape != 2 && Near(rounds[one], rounds[two]))
					gaps[{before[one].Slot, before[two].Slot}] = Gap(rounds[one], rounds[two]);
			const glm::vec3 walls(HALF, 8.0f, HALF);
			for (uint32_t side = 0; side < 6; ++side) {
				const int axis = int(side / 2);
				const float sign = (side & 1) != 0 ? 1.0f : -1.0f;
				float furthest =
					rounds[one].Radius + std::max(rounds[one].From[axis] * sign, rounds[one].To[axis] * sign);
				if (box) {
					furthest = -1e9f;
					for (uint32_t corner = 0; corner < rows[2].PointCount; ++corner) {
						const glm::vec3 at = before[one].Frame.Rotation() *
												 (glm::vec3(rows[2].Points[corner]) * before[one].Scale) +
											 Glm(before[one].Frame.Position);
						furthest = std::max(furthest, at[axis] * sign);
					}
				}
				gaps[{before[one].Slot, WALL | side}] = walls[axis] - furthest;
			}
		}
		// Two that are far apart matter only if they touched or are said to.
		std::set<uint32_t> boxes;
		for (const GpuBodyPose &pose : before)
			if (pose.Shape == 2) boxes.insert(pose.Slot);
		const auto judge = [&](const Pair &pair) {
			if ((pair.second & WALL) == 0 && !boxes.contains(pair.first) && !boxes.contains(pair.second))
				gaps.try_emplace(pair, APART);
		};
		for (const Pair &pair : touching)
			judge(pair);
		for (const auto &[pair, kind] : told)
			judge(pair);
		std::set<Pair> now;
		for (const auto &[pair, gap] : gaps) {
			const bool was = touching.contains(pair);
			const float limit = was ? 0.005f : 0.001f;
			const auto said = told.find(pair);
			const bool says = said != told.end() && said->second != GpuBodyTouch::Exit;
			if (says) now.insert(pair);
			// Too near the line for two machines to agree on.
			if (std::abs(gap - limit) < 1e-4f) {
				++unsure;
				continue;
			}
			const bool touches = gap < limit;
			const bool right = touches
								   ? says && said->second == (was ? GpuBodyTouch::Stay : GpuBodyTouch::Enter)
								   : (said != told.end()) == was && !says;
			if (!right) {
				++wrong;
				UNSCOPED_INFO(
					"step " << step << " pair " << pair.first << ' ' << pair.second << " gap " << gap
							<< " was " << was << " told " << (said == told.end() ? -1 : int(said->second))
				);
			}
		}
		for (const auto &[pair, kind] : told) {
			if (gaps.contains(pair)) continue;
			if ((kind == GpuBodyTouch::Enter) == touching.contains(pair)) ++wrong;
			if (kind != GpuBodyTouch::Exit) now.insert(pair);
		}
		for (const Pair &pair : touching)
			if (!gaps.contains(pair) && !told.contains(pair)) ++wrong;
		CHECK(wrong == 0);
		if (wrong > 8) break;
		touching = std::move(now);
		before = listening.Bodies;
	}
	CHECK(before.size() == 160);
	CHECK(counts[0] > 800);
	CHECK(counts[1] > 10'000);
	CHECK(counts[2] > 400);
	CHECK(counts[0] - counts[2] == touching.size());
	CHECK(unsure < 1000);
	CHECK(GpuBodyReportOf(device.Render, EVENT_WORLD, view.Source).LostEvents == 0);
}

TEST_CASE("two bodies thrown apart touch until they have parted", "[render][bodies][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	Listening listening{device.Render};
	GpuBodyFieldView view = EventField(16, {4.0f, 4.0f, 4.0f});
	view.Gravity = {};
	view.Field.Shapes[0] = Listener(Kind::Sphere, {0.25f, 0.25f, 0.25f});
	Ask(view, 1, {-0.2498f, 0.0f, 0.0f}, 0);
	Ask(view, 1, {0.2498f, 0.0f, 0.0f}, 0);
	const auto only = [&] {
		const std::vector<GpuBodyEvent> events = listening.Step(view);
		REQUIRE(events.size() == 1);
		return events[0].Kind;
	};
	CHECK(only() == GpuBodyTouch::Enter);
	CHECK(only() == GpuBodyTouch::Stay);
	// The blast acts in a step that starts with them touching.
	scene::GpuBodyCommand &blast = Ask(view, 0, {}, 0);
	blast.Kind = scene::GpuBodyCommandKind::Impulse;
	blast.Region = {2.0f, 0.0f, 0.0f};
	blast.Velocity = {20.0f, 0.0f, 0.0f};
	CHECK(only() == GpuBodyTouch::Stay);
	CHECK(only() == GpuBodyTouch::Exit);
}

TEST_CASE("contact events keep to their layers, their threshold and their list", "[render][bodies][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	Listening listening{device.Render};
	GpuBodyFieldView view = EventField(8192, {16.0f, 4.0f, 16.0f});
	view.Field.CanSleep = false;
	view.Field.Restitution = 0.0f;
	// A ball that hears only layer 2 falls on a floor in layer 1, then one in
	// layer 2 that hears nothing falls on it.
	view.Field.Shapes[0] = Listener(Kind::Sphere, {0.25f, 0.25f, 0.25f});
	view.Field.Shapes[0].EventMask = 2;
	view.Field.Shapes[0].Events = scene::gpu_body_event::ENTER;
	view.Field.Shapes[1] = Listener(Kind::Sphere, {0.25f, 0.25f, 0.25f});
	view.Field.Shapes[1].Layer = 2;
	view.Field.Shapes[1].Events = 0;
	Ask(view, 1, {0.0f, -3.5f, 0.0f}, 0);
	Ask(view, 1, {0.0f, -2.0f, 0.0f}, 1);
	std::vector<GpuBodyEvent> all;
	float falling = 0.0f;
	for (uint32_t step = 0; step < 90; ++step) {
		for (const GpuBodyPose &pose : listening.Bodies)
			if (pose.Shape == 1 && all.empty()) falling = std::max(falling, pose.Velocity.Magnitude());
		const std::vector<GpuBodyEvent> events = listening.Step(view);
		all.insert(all.end(), events.begin(), events.end());
	}
	REQUIRE(!all.empty());
	for (const GpuBodyEvent &event : all) {
		CHECK(event.Kind == GpuBodyTouch::Enter);
		CHECK(event.Partner == GpuBodyPartner::Body);
		CHECK(event.Shape != event.OtherShape);
	}
	// The first has the momentum the faller lost: the one below is on the floor.
	const float mass = BodyShapeRowOf(view.Field.Shapes[1]).Inertia.w;
	CHECK(falling > 4.0f);
	CHECK(all[0].Impulse == Catch::Approx(mass * falling).epsilon(0.1));
	CHECK(all[0].Position.Y == Catch::Approx(-3.5f).margin(0.02));

	// The same fall again, asked for only past half of that and then past twice.
	for (const float share : {0.5f, 2.0f}) {
		view.Field.Shapes[0].ImpulseThreshold = mass * falling * share;
		view.Field.ClearedBefore = view.Field.NextCommand++;
		view.Field.Commands.clear();
		Ask(view, 1, {0.0f, -3.5f, 0.0f}, 0);
		Ask(view, 1, {0.0f, -2.0f, 0.0f}, 1);
		size_t heard = 0;
		for (uint32_t step = 0; step < 90; ++step)
			for (const GpuBodyEvent &event : listening.Step(view)) {
				++heard;
				CHECK(event.Impulse >= view.Field.Shapes[0].ImpulseThreshold);
			}
		CHECK(heard == (share < 1.0f ? 1 : 0));
	}

	// Six thousand balls on the floor at once are more than the list holds. The
	// list is full and the rest are counted.
	view.Field.Shapes[0] = Listener(Kind::Sphere, {0.1f, 0.1f, 0.1f});
	view.Field.Shapes[0].Events = scene::gpu_body_event::STAY;
	view.Field.ClearedBefore = view.Field.NextCommand++;
	view.Field.Commands.clear();
	Ask(view, 6000, {0.0f, -3.89f, 0.0f}, 0).Region = {15.8f, 0.11f, 15.8f};
	for (uint32_t step = 0; step < 120; ++step)
		listening.Step(view);
	const uint32_t lost = GpuBodyReportOf(device.Render, EVENT_WORLD, view.Source).LostEvents;
	const std::vector<GpuBodyEvent> full = listening.Step(view);
	CHECK(full.size() == MAXIMUM_GPU_BODY_EVENTS);
	CHECK(
		GpuBodyReportOf(device.Render, EVENT_WORLD, view.Source).LostEvents - lost >=
		6000 - MAXIMUM_GPU_BODY_EVENTS
	);
	CHECK(GpuBodyEventsOf(device.Render, EVENT_WORLD, view.Source).size() == KEPT_GPU_BODY_EVENTS);
}

TEST_CASE("a touch lasts over a mesh's triangles and through sleep", "[render][bodies][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	Listening listening{device.Render};
	GpuBodyFieldView view = EventField(16, {8.0f, 4.0f, 8.0f});
	view.Field.SolidBounds = false;
	view.Field.Restitution = 0.0f;
	view.Field.Shapes[0] = Listener(Kind::Sphere, {0.25f, 0.25f, 0.25f});
	view.Field.Shapes[0].Events = scene::gpu_body_event::ENTER | scene::gpu_body_event::EXIT;
	// A flat mesh of small triangles, and a box off to its side.
	auto sheet = std::make_shared<GpuBodyGeometry>();
	constexpr uint32_t SIDE = 24;
	for (uint32_t z = 0; z <= SIDE; ++z)
		for (uint32_t x = 0; x <= SIDE; ++x)
			sheet->Points.push_back({float(x) * 0.25f - 3.0f, 0.0f, float(z) * 0.25f - 3.0f});
	for (uint32_t z = 0; z < SIDE; ++z)
		for (uint32_t x = 0; x < SIDE; ++x) {
			const uint32_t at = z * (SIDE + 1) + x, up = at + SIDE + 1;
			for (const uint32_t corner : {at, up, at + 1, at + 1, up, up + 1})
				sheet->Indices.push_back(corner);
		}
	GpuBodyObstacles obstacles;
	GpuBodyObstacle mesh, box;
	mesh.Source = ecs::Entity{31};
	mesh.Shape = scene::ShapeKind::Mesh;
	mesh.Geometry = sheet;
	box.Source = ecs::Entity{32};
	box.Frame = core::CFrame({5.0f, 0.0f, 0.0f});
	box.Extent = {1.0f, 1.0f, 1.0f};
	obstacles.Rows = {mesh, box};
	obstacles.Revision = 1;
	// One rolls across the mesh, and one falls on the box.
	Ask(view, 1, {-2.0f, 0.4f, 0.0f}, 0).Velocity = {3.0f, 0.0f, 0.0f};
	Ask(view, 1, {5.0f, 1.6f, 0.0f}, 0);

	std::vector<GpuBodyEvent> all;
	const auto run = [&](uint32_t steps) {
		for (uint32_t step = 0; step < steps; ++step) {
			const std::vector<GpuBodyEvent> events = listening.Step(view, &obstacles);
			all.insert(all.end(), events.begin(), events.end());
		}
	};
	run(60);
	REQUIRE(all.size() == 2);
	std::ranges::sort(all, {}, &GpuBodyEvent::Body);
	for (size_t at = 0; at < 2; ++at) {
		CHECK(all[at].Kind == GpuBodyTouch::Enter);
		CHECK(all[at].Partner == GpuBodyPartner::Collider);
		CHECK(all[at].Collider == obstacles.Rows[at].Source);
		CHECK(all[at].Normal.Y == Catch::Approx(-1.0f).margin(0.01));
		CHECK(all[at].Position.Y == Catch::Approx(at == 0 ? 0.0f : 1.0f).margin(0.01));
	}
	// The one on the box sleeps and is woken where it lies: neither is news.
	all.clear();
	run(60);
	const auto asleep = [&] {
		const auto poses = listening.Poses(view);
		return std::ranges::any_of(poses, [](const GpuBodyPose &pose) {
			return pose.Slot == 1 && pose.Asleep;
		});
	};
	REQUIRE(asleep());
	view.Field.CanSleep = false;
	++view.DefinitionRevision;
	run(10);
	REQUIRE(!asleep());
	CHECK(std::ranges::none_of(all, [](const GpuBodyEvent &event) { return event.Body == 1; }));
	// Nothing is under it now.
	all.clear();
	obstacles.Rows.pop_back();
	++obstacles.Revision;
	run(5);
	const auto left = std::ranges::find(all, 1u, &GpuBodyEvent::Body);
	REQUIRE(left != all.end());
	CHECK(left->Kind == GpuBodyTouch::Exit);
	CHECK(left->Collider == box.Source);
	CHECK(std::ranges::count(all, 1u, &GpuBodyEvent::Body) == 1);
}
