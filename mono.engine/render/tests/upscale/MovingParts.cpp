// The motion image of parts and device bodies that move, for each way they are
// drawn. Flat ones stand side by side, so what one pixel should hold is known.

#include "../StageFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "UpscaleFrame.hpp"
#include "impostor/PartImpostors.hpp"

#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.render.movingparts")
TEST_DEPENDS("engine.render.upscale")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 256, HEIGHT = 160;
	constexpr float ASPECT = float(WIDTH) / float(HEIGHT);
	// How far off the parts stand. The view is 90 degrees high.
	constexpr float AWAY = 4.0f;

	// A panel like `stage.panel`, off its origin and of another size.
	assets::MeshData Panel(glm::vec2 centre, float side, bool skinned) {
		assets::MeshData mesh;
		mesh.JointCount = skinned ? 1 : 0;
		for (const glm::vec2 corner : {glm::vec2(-1, -1), {1, -1}, {1, 1}, {-1, 1}}) {
			const glm::vec2 at = centre + corner * side * 0.5f;
			assets::MeshVertex vertex{{at.x, at.y, 0}, {0, 0, 1}, {corner.x, corner.y}};
			if (skinned) vertex.Weights[0] = 65535;
			mesh.Vertices.push_back(vertex);
		}
		mesh.Indices = {0, 1, 2, 0, 2, 3};
		mesh.ComputeBounds();
		return mesh;
	}

	// Where a flat part is, and how far its joint has carried it in its own space.
	struct Pose {
		core::CFrame Frame;
		core::Vector3 Half;
		glm::vec3 Joint{0.0f};
	};

	// The motion in pixels of what one pixel shows of a part facing the camera.
	glm::vec2 MotionAt(uint32_t x, uint32_t y, const Pose &now, const Pose &before) {
		const auto turned = [](const Pose &pose) { return pose.Frame.Rotation(); };
		const auto place = [](const Pose &pose) {
			return glm::vec3(pose.Frame.Position.X, pose.Frame.Position.Y, pose.Frame.Position.Z);
		};
		const auto size = [](const Pose &pose) { return 2.0f * glm::vec3(pose.Half.X, pose.Half.Y, 0.5f); };
		const glm::vec2 seen(
			(float(x) + 0.5f) / float(WIDTH) * 2.0f - 1.0f, 1.0f - (float(y) + 0.5f) / float(HEIGHT) * 2.0f
		);
		const glm::vec3 world(seen.x * AWAY * ASPECT, seen.y * AWAY, -AWAY);
		const glm::vec3 local = glm::conjugate(turned(now)) * (world - place(now)) / size(now) - now.Joint;
		const glm::vec3 was = place(before) + turned(before) * ((local + before.Joint) * size(before));
		const glm::vec2 went = seen - glm::vec2(was.x / (AWAY * ASPECT), was.y / AWAY);
		return went * glm::vec2(0.5f * float(WIDTH), -0.5f * float(HEIGHT));
	}
}

TEST_CASE("parts that move alike have one motion however they are drawn", "[render][upscale][gpu]") {
	Stage stage(WIDTH, HEIGHT);
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("moving.level"), Panel({0.7f, -0.3f}, 2.0f, false)));
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("moving.skin"), Panel({0, 0}, 1.0f, true)));
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("moving.skinlevel"), Panel({0.7f, -0.3f}, 1.0f, true)));
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("moving.crate"), FoliageCrateShape().Mesh));

	const glm::quat ahead(1, 0, 0, 0);
	enum Part : size_t { Backdrop, Plain, Near, Far, Still, Skinned, SkinnedFar, Picture, Crate, COUNT };
	constexpr std::array<const char *, COUNT> NAMES{
		"the backdrop",
		"a part without levels",
		"a part with levels, near",
		"a part with levels, far",
		"a part with levels that stands still",
		"a skinned part",
		"a skinned part with levels, far",
		"a part whose last level is a picture",
		"an impostor"
	};
	stage.Add({0, 0, -9}, ahead, {60, 40}, {0.5f, 0.5f, 0.5f});
	for (size_t part = Plain; part < COUNT; ++part) {
		const size_t spot = part - 1;
		stage.Add(
			{float(spot % 4) * 3.0f - 4.5f, spot < 4 ? 1.6f : -1.6f, -AWAY},
			ahead,
			{1.6f, 1.6f},
			{0.9f, 0.3f, 0.2f}
		);
	}
	// @param far Whether the part stands past where its second level begins.
	const auto levels = [&](Part part, const char *mesh, bool far) {
		scene::DrawInstance &row = stage.Rows[part];
		row.LodStrategyMode = scene::LodStrategy::Authored;
		row.LodLevels = 2;
		row.LodMeshes[0] = core::Name(mesh);
		const float first = far ? 1.0f : 100.0f;
		for (int level = 0; level < 3; ++level)
			row.LodMinimumDistances[level] = first * float(level + 1);
	};
	levels(Near, "moving.level", false);
	levels(Far, "moving.level", true);
	levels(Still, "moving.level", true);
	levels(SkinnedFar, "moving.skinlevel", true);
	levels(Picture, "moving.level", true);
	stage.Rows[Picture].LodBillboard = core::Name("stage.white");
	std::vector<core::CFrame> joints(2);
	for (const Part part : {Skinned, SkinnedFar}) {
		stage.Rows[part].Mesh = core::Name("moving.skin");
		stage.Rows[part].SkinFirst = part == Skinned ? 0 : 1;
		stage.Rows[part].SkinCount = 1;
	}
	stage.View.JointFrames = joints;
	stage.Rows[Crate].Mesh = core::Name("moving.crate");
	stage.Rows[Crate].HalfExtent = {0.8f, 0.8f, 0.8f};
	stage.Rows[Crate].LodImpostorDistance = 1.0f;

	stage.Use(UpscaledFrame("temporal", 1.0f) + ExportNode("velocity-export", "velocity"));
	const auto shown = [&] {
		const auto &draws = RendererAccess::State(stage.Fixture.Render)->PartImpostorDraws;
		return draws != nullptr ? draws->Counts().Shown : 0;
	};
	for (int frame = 0; frame < 900 && shown() == 0; ++frame) {
		stage.Draw();
		SDL_Delay(1);
	}
	REQUIRE(shown() == 1);
	const std::vector<uint8_t> &chosen = RendererAccess::State(stage.Fixture.Render)->Lod.SelectedLevels;
	REQUIRE(std::ranges::count(chosen, uint8_t(0)) > 0);
	REQUIRE(std::ranges::count(chosen, uint8_t(1)) > 0);

	const auto poseOf = [&](Part part) {
		Pose pose{stage.Rows[part].Frame, stage.Rows[part].HalfExtent};
		if (part == Skinned || part == SkinnedFar) {
			const core::Vector3 at = joints[stage.Rows[part].SkinFirst].Position;
			pose.Joint = {at.X, at.Y, at.Z};
		}
		return pose;
	};
	// Moves the parts a step, and holds every part's pixels against what they should be.
	const auto step = [&](const char *what, bool turning) {
		std::array<Pose, COUNT> before;
		for (size_t part = 0; part < COUNT; ++part)
			before[part] = poseOf(Part(part));
		for (size_t part = Plain; part < COUNT; ++part) {
			if (part == Still) continue;
			core::CFrame &frame = stage.Rows[part].Frame;
			frame.Position.X += 0.3f;
			frame.Position.Y += 0.1f;
			// A picture faces the eye and an impostor is no flat part.
			if (!turning || part == Picture || part == Crate) continue;
			frame = core::CFrame(frame.Position, glm::angleAxis(0.1f, glm::vec3(0, 0, 1)) * frame.Rotation());
			stage.Rows[part].HalfExtent.X *= 1.05f;
			stage.Rows[part].HalfExtent.Y *= 0.96f;
		}
		for (core::CFrame &joint : joints)
			joint.Position.X += turning ? -0.08f : 0.0f;
		const HdrImage motion = stage.Capture("velocity-export");
		REQUIRE(motion.Width == WIDTH);
		REQUIRE(motion.Height == HEIGHT);
		for (size_t part = Plain; part < COUNT; ++part) {
			const Pose now = poseOf(Part(part));
			const core::Vector3 middle = now.Frame.Position;
			for (const glm::vec2 off : {glm::vec2(0, 0), {-0.35f, 0.3f}, {0.35f, -0.25f}}) {
				if (part == Crate && off.x != 0.0f) continue;
				const auto x = uint32_t((0.5f + (middle.X + off.x) / (2 * AWAY * ASPECT)) * float(WIDTH));
				const auto y = uint32_t((0.5f - (middle.Y + off.y) / (2 * AWAY)) * float(HEIGHT));
				const glm::vec2 found = glm::vec2(motion.At(x, y)) * glm::vec2(float(WIDTH), float(HEIGHT));
				const glm::vec2 expected = MotionAt(x, y, now, before[part]);
				INFO(
					what << ", " << NAMES[part] << ", pixel " << x << ", " << y << ": " << found.x << ", "
						 << found.y << " pixels for " << expected.x << ", " << expected.y
				);
				// The crate's near side is up to its half size nearer than its middle.
				if (part == Crate) {
					CHECK(found.x > expected.x * 0.95f);
					CHECK(found.x < expected.x * AWAY / (AWAY - 1.0f));
				} else {
					CHECK(glm::length(found - expected) < 0.15f);
				}
			}
		}
	};
	step("moving", false);
	step("moving, turning and growing", true);
	step("the step after", true);

	// Its rows of the level plan go to the part behind it.
	stage.Rows[Near].LodStrategyMode = scene::LodStrategy::None;
	stage.Rows[Near].LodLevels = 1;
	step("one ladder fewer", true);

	// Standing still again leaves no motion behind.
	stage.Draw();
	const HdrImage still = stage.Capture("velocity-export");
	float worst = 0.0f;
	for (const glm::vec4 &pixel : still.Pixels)
		worst = std::max({worst, std::abs(pixel.x), std::abs(pixel.y)});
	CHECK(worst < 1e-4f);
}

TEST_CASE("a device body has its own motion from its second frame on", "[render][upscale][bodies][gpu]") {
	Stage stage(WIDTH, HEIGHT);
	stage.Add({0, 0, -9}, glm::quat(1, 0, 0, 0), {60, 40}, {0.5f, 0.5f, 0.5f});
	stage.Use(UpscaledFrame("temporal", 1.0f) + ExportNode("velocity-export", "velocity"));

	// Flat boxes that fly on with nothing to stop them, so each is where its speed says.
	constexpr float HALF = 0.7f, THIN = 0.05f;
	struct Body {
		size_t Field = 0;
		glm::vec2 From, Speed;
		float Turning = 0.0f;
		// The field's steps taken before it was made.
		uint32_t After = 0;
	};
	std::vector<Body> bodies;
	std::array<GpuBodyFieldView, 2> fields;
	for (size_t at = 0; at < fields.size(); ++at) {
		GpuBodyFieldView &field = fields[at];
		field.Source = ecs::Entity{50 + at};
		field.DefinitionRevision = 1;
		field.Frame.Position = {at == 0 ? 0.0f : 1.0f, 0.0f, 0.0f};
		field.Field.MaxBodies = 3;
		field.Field.FullPrecision = true;
		field.Field.HalfExtent = {30.0f, 30.0f, 30.0f};
		field.Field.LinearDamping = field.Field.AngularDamping = 0.0f;
		field.Field.CollideWithWorld = false;
		field.Field.Shapes[0].Kind = scene::GpuBodyShapeKind::Box;
		field.Field.Shapes[0].HalfExtent = {HALF, HALF, THIN};
	}
	uint32_t steps = 0;
	const auto make = [&](const Body &body) {
		GpuBodyFieldView &field = fields[body.Field];
		scene::GpuBodyCommand command;
		command.Count = 1;
		command.Shape = 0;
		command.Sequence = field.Field.NextCommand++;
		command.Frame.Position = {body.From.x, body.From.y, -AWAY - THIN};
		command.Velocity = {body.Speed.x, body.Speed.y, 0.0f};
		command.AngularVelocity = {0.0f, 0.0f, body.Turning};
		field.Field.Commands.push_back(command);
		field.DefinitionRevision++;
		bodies.push_back(body);
		bodies.back().After = steps;
	};
	stage.View.Bodies = fields;

	// Bodies are drawn between the last two steps, so a frame shows them a step late.
	float owed = 0.0f;
	const auto poseOf = [&](const Body &body, uint32_t taken, float share) {
		const float flown = (float(taken - body.After) - 1.0f + share) * GPU_BODY_STEP_SECONDS;
		const glm::vec2 at = body.From + body.Speed * flown;
		return Pose{
			core::CFrame(
				core::Vector3{at.x, at.y, -AWAY}, glm::angleAxis(body.Turning * flown, glm::vec3(0, 0, 1))
			),
			{HALF, HALF, 0.5f}
		};
	};
	uint32_t shownSteps = 0;
	float shownShare = 0.0f;
	// Draws a frame `delta` steps on. A body made since the last frame keeps the
	// camera's motion, which is none, and every other one has its own.
	const auto frame = [&](const char *what, float delta) {
		const uint32_t before = shownSteps;
		const float shareBefore = shownShare;
		owed += delta;
		const auto due = uint32_t(owed + 1e-3f);
		REQUIRE(due <= MAXIMUM_GPU_BODY_STEPS);
		owed = std::max(owed - float(due), 0.0f);
		steps += due;
		stage.View.ParticleDelta = delta * GPU_BODY_STEP_SECONDS;
		const HdrImage motion = stage.Capture("velocity-export");
		shownSteps = steps;
		shownShare = owed;
		for (size_t index = 0; index < bodies.size(); ++index) {
			const Body &body = bodies[index];
			const bool fresh = body.After >= before;
			const Pose now = poseOf(body, shownSteps, shownShare);
			const Pose then = fresh ? now : poseOf(body, before, shareBefore);
			for (const glm::vec2 off : {glm::vec2(0, 0), {-0.3f, 0.25f}, {0.3f, -0.2f}}) {
				const glm::vec2 at(now.Frame.Position.X + off.x, now.Frame.Position.Y + off.y);
				const auto x = uint32_t((0.5f + at.x / (2 * AWAY * ASPECT)) * float(WIDTH));
				const auto y = uint32_t((0.5f - at.y / (2 * AWAY)) * float(HEIGHT));
				const glm::vec2 found = glm::vec2(motion.At(x, y)) * glm::vec2(float(WIDTH), float(HEIGHT));
				const glm::vec2 expected = MotionAt(x, y, now, then);
				INFO(
					what << ", body " << index << ", pixel " << x << ", " << y << ": " << found.x << ", "
						 << found.y << " pixels for " << expected.x << ", " << expected.y
				);
				CHECK(glm::length(found - expected) < 0.1f);
				if (!fresh && delta > 0.0f) CHECK(glm::length(found) > 0.5f);
			}
		}
		return motion;
	};

	make({.Field = 0, .From = {-4.5f, 2.0f}, .Speed = {6.0f, 1.0f}});
	make({.Field = 0, .From = {-4.5f, 0.0f}, .Speed = {4.0f, -2.0f}, .Turning = 3.0f});
	make({.Field = 1, .From = {4.5f, 2.0f}, .Speed = {-5.0f, 1.5f}});
	frame("the first frame", 1.25f);
	frame("the second frame", 1.25f);
	frame("less than a step on", 0.75f);
	// Bodies come in both ways: into a slot nobody had, beside others that keep their
	// motion, and into the slot of the oldest, which leaves in the same frame.
	make({.Field = 0, .From = {-4.0f, -2.5f}, .Speed = {5.0f, 0.0f}});
	frame("one more body", 1.5f);
	frame("one more body, a frame later", 1.0f);
	make({.Field = 0, .From = {1.0f, -2.5f}, .Speed = {6.0f, 0.0f}});
	bodies.erase(bodies.begin());
	// The oldest leaves in one step and the new one takes its slot in the next.
	bodies.back().After++;
	frame("one in another's place", 1.25f);
	frame("one in another's place, a frame later", 1.0f);

	// Time that stands still leaves no motion, and what follows is known at once.
	const HdrImage still = frame("time stands still", 0.0f);
	CHECK(std::ranges::all_of(still.Pixels, [](const glm::vec4 &pixel) {
		return std::max(std::abs(pixel.x), std::abs(pixel.y)) < 1e-4f;
	}));
	frame("time goes on", 1.25f);

	// A field of another size starts again from its bursts, and the other one goes on.
	fields[1].Field.MaxBodies = 4;
	fields[1].DefinitionRevision++;
	for (Body &body : bodies)
		if (body.Field == 1) body.After = steps;
	frame("a field made anew", 1.25f);
	frame("a field made anew, a frame later", 1.25f);
}
