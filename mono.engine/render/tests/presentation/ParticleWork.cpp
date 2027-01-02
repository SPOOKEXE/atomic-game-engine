#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <presentation/ParticleWork.hpp>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.particlework")
TEST_DEPENDS("engine.graph.frustum")

using Catch::Approx;
using engine::core::Vector3;
using engine::render::BoundsForParticleDraw;
using engine::render::ParticleCullRecord;
using engine::render::ParticleDrawPlanStamp;
using engine::render::ParticleDrawVisible;
using engine::render::ParticleStepDelta;
using engine::render::ParticleWorkgroups;
using engine::render::ParticleWorkItem;

TEST_CASE(
	"particle work rows are two shader words and small emitters share full compute groups",
	"[render][particles]"
) {
	const ParticleWorkItem item{71, 4098};
	const auto *words = reinterpret_cast<const uint32_t *>(&item);
	STATIC_REQUIRE(sizeof(ParticleWorkItem) == sizeof(uint32_t) * 2);
	CHECK(words[0] == 71);
	CHECK(words[1] == 4098);

	constexpr uint32_t emitters = 102'400;
	constexpr uint32_t slotsPerEmitter = 6;
	constexpr uint32_t workItems = emitters * slotsPerEmitter;
	CHECK(ParticleWorkgroups(workItems) == 9'600);
	CHECK(ParticleWorkgroups(workItems) < emitters / 10);
	CHECK(ParticleWorkgroups(0) == 0);
	CHECK(ParticleWorkgroups(65) == 2);
}

TEST_CASE(
	"a particle presentation consumes accumulated time and reuses its draw plan until the host bound",
	"[render][particles]"
) {
	CHECK(ParticleStepDelta(1.0f / 60.0f, 0.0f) == 1.0f / 60.0f);
	CHECK(ParticleStepDelta(1.0f / 60.0f, 0.025f) == 0.025f + 1.0f / 60.0f);
	CHECK(ParticleStepDelta(0.0f, 0.0f) == 0.0f);

	const glm::mat4 camera{1.0f};
	ParticleDrawPlanStamp stamp{
		.ViewProjection = camera,
		.LayoutRevision = 7,
		.ResidentRevision = 11,
		.RebuildAfter = 4.0,
		.Valid = true,
	};
	CHECK(stamp.Reusable(camera, 7, 11, 3.999));
	CHECK_FALSE(stamp.Reusable(camera, 7, 11, 4.0));
	CHECK_FALSE(stamp.Reusable(glm::mat4{2.0f}, 7, 11, 3.0));
	CHECK_FALSE(stamp.Reusable(camera, 8, 11, 3.0));
	CHECK_FALSE(stamp.Reusable(camera, 7, 12, 3.0));
}

TEST_CASE(
	"particle draw bounds include spawn motion and billboard reach and refuse unsafe motion",
	"[render][particles][culling]"
) {
	engine::effects::EmitterBlock block;
	block.Frame.Position = Vector3{10.0f, 20.0f, 30.0f};
	block.Acceleration = Vector3{0.0f, -2.0f, 0.0f};
	block.Curves.Size[0] = 4.0f;
	block.Curves.Squash[0] = 1.0f;

	engine::effects::EmitterSpawnState spawn;
	spawn.Half = Vector3{1.0f, 2.0f, 2.0f};
	spawn.Inherited = Vector3{3.0f, 0.0f, 0.0f};
	spawn.Speed = engine::core::NumberRange{1.0f, 5.0f};
	spawn.Lifetime = engine::core::NumberRange{1.0f, 2.0f};

	const auto bound = BoundsForParticleDraw(block, spawn, 0.5f);
	REQUIRE(bound.Cullable);
	CHECK(bound.Bounds.Centre().X == Approx(block.Frame.Position.X));
	CHECK(bound.Bounds.Centre().Z == Approx(block.Frame.Position.Z));

	// Spawn radius 3, speed reach 16, an 8-by-2 billboard's half diagonal,
	// and the camera-relative offset expand both sides. Downward acceleration
	// expands only the lower side.
	const float symmetric = 3.0f + 16.0f + std::sqrt(17.0f) + 0.5f;
	CHECK(bound.Bounds.Size().X == Approx(symmetric * 2.0f).margin(1e-4f));
	CHECK(bound.Bounds.Maximum.Y == Approx(20.0f + symmetric).margin(1e-4f));
	CHECK(bound.Bounds.Minimum.Y == Approx(20.0f - symmetric - 8.0f).margin(1e-4f));

	// It falls the same way in the world from a turned emitter that keeps its particles.
	block.Locked = true;
	block.Frame = engine::core::CFrame::Angles(0.0f, 0.0f, 1.5f);
	block.Frame.Position = Vector3{10.0f, 20.0f, 30.0f};
	const auto locked = BoundsForParticleDraw(block, spawn, 0.5f);
	REQUIRE(locked.Cullable);
	CHECK(locked.Bounds.Size().X == Approx(symmetric * 2.0f).margin(1e-4f));
	CHECK(locked.Bounds.Minimum.Y == Approx(20.0f - symmetric - 8.0f).margin(1e-4f));

	// Negative drag or non-finite noise has no safe reach.
	engine::effects::EmitterBlock unsafe;
	engine::effects::EmitterSpawnState fixed;
	fixed.Lifetime = engine::core::NumberRange{1.0f};
	unsafe.Drag = -0.1f;
	CHECK_FALSE(BoundsForParticleDraw(unsafe, fixed, 0.0f).Cullable);
	unsafe.Drag = 0.0f;
	unsafe.NoiseStrength = std::numeric_limits<float>::quiet_NaN();
	CHECK_FALSE(BoundsForParticleDraw(unsafe, fixed, 0.0f).Cullable);

	// A field pushes as far as it is strong.
	engine::effects::EmitterBlock pushed;
	const float still = BoundsForParticleDraw(pushed, fixed, 0.0f).Bounds.Size().X;
	pushed.ForceField.Source = engine::ecs::Entity{7};
	pushed.ForceField.Vector = Vector3{3.0f, 0.0f, 4.0f};
	pushed.ForceField.Radial = -2.0f;
	CHECK(BoundsForParticleDraw(pushed, fixed, 0.0f).Bounds.Size().X == Approx(still + 2.0f * 7.0f));
}

TEST_CASE(
	"particle culling rejects only safe off-camera bounds and refines a material bound around the eye",
	"[render][particles][culling]"
) {
	engine::scene::Camera camera;
	camera.NearPlane = 0.1f;
	camera.FarPlane = 100.0f;
	const engine::graph::Frustum frustum = engine::graph::Frustum::FromViewProjection(
		engine::scene::ResolveCamera(engine::core::CFrame{}, camera, 16.0f / 9.0f).ViewProjection
	);
	const engine::core::AABB behind =
		engine::core::AABB::FromCentre(Vector3{0.0f, 0.0f, 10.0f}, Vector3{1.0f, 1.0f, 1.0f});
	const engine::core::AABB ahead =
		engine::core::AABB::FromCentre(Vector3{0.0f, 0.0f, -10.0f}, Vector3{1.0f, 1.0f, 1.0f});
	const engine::core::AABB material{
		behind.Minimum.Min(ahead.Minimum),
		behind.Maximum.Max(ahead.Maximum),
	};

	CHECK_FALSE(ParticleDrawVisible(&behind, frustum));
	CHECK(ParticleDrawVisible(&ahead, frustum));
	// A bound that is not safe to cull is always drawn.
	CHECK(ParticleDrawVisible(nullptr, frustum));
	// The coarse material run intersects because it crosses the eye, so culling
	// continues to the emitter-sized bounds above.
	CHECK(ParticleDrawVisible(&material, frustum));
}

TEST_CASE("flat particle draws go far to near and else keep their order", "[render][particles]") {
	using engine::core::AABB;
	using engine::render::ParticleDrawOrder;
	using engine::render::ParticleReach;
	const Vector3 eye{1, 2, 3};
	const auto ahead = ParticleReach::Of(AABB{{0, 2, 13}, {2, 2, 23}}, eye);
	CHECK(ahead.Nearest == Approx(10));
	CHECK(ahead.Farthest == Approx(std::sqrt(401.0f)));
	const auto around = ParticleReach::Of(AABB{{0, 0, 0}, {4, 4, 4}}, eye);
	CHECK(around.Nearest == 0);
	CHECK(around.Farthest == Approx(std::sqrt(22.0f)));

	ParticleDrawOrder order;
	const auto settled = [&](std::vector<ParticleReach> reaches) {
		order.Reaches = std::move(reaches);
		order.Settle();
		return order.Draws;
	};
	using Draws = std::vector<uint32_t>;
	CHECK(settled({}) == Draws{});
	// They overlap, or touch, or are not known.
	CHECK(settled({{1, 5}, {4, 9}, {2, 6}}) == Draws{0, 1, 2});
	CHECK(settled({{1, 5}, {5, 9}}) == Draws{0, 1});
	CHECK(settled({{1, 2}, {}, {1, 2}}) == Draws{0, 1, 2});
	const float nan = std::numeric_limits<float>::quiet_NaN();
	CHECK(settled({{1, 2}, {nan, nan}, {5, 6}, {nan, 3}, {8, nan}}) == Draws{4, 2, 0, 1, 3});
	// The far ones first, and those of one place as they were told.
	CHECK(settled({{1, 2}, {3, 4}, {5, 6}}) == Draws{2, 1, 0});
	CHECK(settled({{1, 2}, {7, 9}, {8, 9}, {7, 8}}) == Draws{1, 2, 3, 0});
	// Only what lies beyond goes before its turn.
	CHECK(settled({{1, 9}, {1, 2}, {}, {5, 6}}) == Draws{0, 3, 1, 2});

	// Any draws: each comes once, and none after one that it lies wholly beyond.
	uint32_t seed = 7;
	const auto random = [&] { return float((seed = seed * 1664525u + 1013904223u) >> 24); };
	size_t wrong = 0;
	for (size_t round = 0; round < 200; ++round) {
		std::vector<ParticleReach> reaches(round % 40);
		for (ParticleReach &reach : reaches) {
			reach.Nearest = random();
			reach.Farthest = reach.Nearest + random() * 0.2f;
		}
		const Draws draws = settled(reaches);
		REQUIRE(draws.size() == reaches.size());
		std::vector<uint8_t> drawn(draws.size(), 0);
		for (size_t at = 0; at < draws.size(); ++at) {
			wrong += drawn[draws[at]]++;
			for (size_t before = 0; before < at; ++before)
				wrong += reaches[draws[at]].Nearest > reaches[draws[before]].Farthest;
		}
	}
	CHECK(wrong == 0);
}

TEST_CASE(
	"a particle cull record refreshes for its emitter's source and waits out old particles",
	"[render][particles][culling]"
) {
	ParticleCullRecord sourced;
	const engine::render::ParticleDrawBounds bounds{{{-2, -3, -4}, {2, 3, 4}}, true};
	sourced.Observe(bounds, 1, 7, 11, 3, 10);
	CHECK(sourced.Matches(1, 7, 11));
	CHECK_FALSE(sourced.Matches(2, 7, 11));
	CHECK_FALSE(sourced.Matches(1, 8, 11));
	CHECK_FALSE(sourced.Matches(1, 7, 12));
	CHECK(sourced.Ready(10));
	sourced.Observe(bounds, 1, 8, 11, 3, 11);
	CHECK(sourced.Matches(1, 8, 11));
	CHECK_FALSE(sourced.Ready(13.999));
	CHECK(sourced.Ready(14));

	// A moved bound becomes cullable once particles from the old one expire.
	ParticleCullRecord record;
	const engine::render::ParticleDrawBounds first{
		engine::core::AABB::FromCentre(Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f}),
		true,
	};
	const engine::render::ParticleDrawBounds moved{
		engine::core::AABB::FromCentre(Vector3{100.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f}),
		true,
	};
	record.Observe(first, 1, 1, 1, 1.0f, 0.0);
	CHECK(record.Ready(0.0));
	record.Observe(moved, 1, 2, 1, 1.0f, 4.0);
	CHECK_FALSE(record.Ready(4.999));
	CHECK(record.Ready(5.0));
	// Recycling changes the generation consumed by every particle row, so no
	// old tenancy survives and the replacement bound is safe immediately.
	record.Observe(first, 2, 3, 2, 10.0f, 5.0);
	CHECK(record.Ready(5.0));

	// Those that live as long as they were told at birth outlast a shorter time told since.
	record.Observe(first, 2, 4, 2, 1.0f, 6.0);
	CHECK_FALSE(record.Ready(15.999));
	CHECK(record.Ready(16.0));
}

TEST_CASE("the box of an emitter that keeps moving has its old particles", "[render][particles][culling]") {
	struct Particle {
		Vector3 Position, Velocity;
		double Gone;
	};
	uint32_t seed = 3;
	const auto random = [&] { return float((seed = seed * 1664525u + 1013904223u) >> 8) / 16777216.0f; };
	const auto direction = [&] {
		return Vector3{random() * 2.0f - 1.0f, random() * 2.0f - 1.0f, random() * 2.0f - 1.0f};
	};
	constexpr float STEP = 1.0f / 30.0f;
	size_t held = 0, unknown = 0, outside = 0, forgot = 0;
	for (int round = 0; round < 40; round++) {
		INFO("round " << round);
		engine::effects::EmitterBlock block;
		block.Curves.Size[3] = 0.4f;
		block.Acceleration = Vector3{0.0f, -4.0f, 0.0f};
		block.Locked = round % 4 == 3;
		engine::effects::EmitterSpawnState spawn;
		spawn.Speed = engine::core::NumberRange{0.0f, 3.0f};
		spawn.Lifetime = engine::core::NumberRange{0.2f, 1.0f};
		ParticleCullRecord record;
		engine::render::ParticlePlace list;
		std::vector<Particle> particles;
		uint32_t revision = 0;
		Vector3 way = direction() * 20.0f;
		for (int tick = 0; tick < 300; tick++) {
			const double now = double(tick) * STEP;
			// It goes and stands, turns, jumps, and is told other things while its particles fly.
			const bool moves = tick % 100 < 70;
			if (random() < 0.02f) way = direction() * 20.0f;
			if (moves) block.Frame.Position = block.Frame.Position + way * STEP;
			if (moves && random() < 0.01f) block.Frame.Position = direction() * 50.0f;
			if (moves && block.Locked)
				block.Frame = engine::core::CFrame{block.Frame.Position} *
							  engine::core::CFrame::Angles(random() * 6.0f, 0.0f, random() * 6.0f);
			const bool pulled = round % 3 == 1 && random() < 0.01f;
			if (pulled) block.Acceleration = direction() * 6.0f;
			const bool lives = round % 3 == 2 && random() < 0.02f;
			if (lives) spawn.Lifetime.Maximum = 0.2f + random() * 2.0f;
			if (moves || pulled || lives || tick == 0)
				record.Observe(
					BoundsForParticleDraw(block, spawn), 1, ++revision, 1, spawn.Lifetime.Maximum, now
				);
			// Beside one that never moved, as a stretch has them.
			engine::render::ParticlePlace still;
			still.Cullable = true;
			list.Join(still, true, now);
			list.Join(record, false, now);

			for (int born = 0; born < 4; born++) {
				const float speed = spawn.Speed.Maximum * random();
				const Vector3 out = direction().Unit() * speed;
				particles.push_back(
					{block.Locked ? Vector3{} : block.Frame.Position,
					 out,
					 now + spawn.Lifetime.Minimum +
						 random() * (spawn.Lifetime.Maximum - spawn.Lifetime.Minimum)}
				);
			}
			std::erase_if(particles, [&](const Particle &particle) { return particle.Gone <= now; });
			const engine::core::AABB *const box = record.At(now), *const all = list.At(now);
			CHECK((box == nullptr) == (all == nullptr));
			unknown += box == nullptr;
			held += box == &record.Held;
			// What it held on to for ever would show nothing.
			forgot += box != nullptr && box->Size().X < 90.0f;
			for (Particle &particle : particles) {
				particle.Velocity = particle.Velocity + block.Acceleration * STEP;
				const Vector3 went = particle.Velocity * STEP;
				particle.Position =
					particle.Position + (block.Locked ? block.Frame.VectorToObjectSpace(went) : went);
				const Vector3 at =
					block.Locked ? block.Frame.PointToWorldSpace(particle.Position) : particle.Position;
				if (box == nullptr) continue;
				for (const engine::core::AABB *each : {box, all})
					outside += at.X < each->Minimum.X || at.Y < each->Minimum.Y || at.Z < each->Minimum.Z ||
							   at.X > each->Maximum.X || at.Y > each->Maximum.Y || at.Z > each->Maximum.Z;
			}
		}
	}
	CHECK(outside == 0);
	CHECK(held > 40 * 300 / 2);
	CHECK(forgot > 40 * 300 / 2);
	// Only after a change that living particles obey as well.
	CHECK(unknown > 0);
	CHECK(unknown < 40 * 300 / 10);
}

TEST_CASE(
	"particle work residency survives source revisions until its layout changes",
	"[render][particles][layout]"
) {
	using engine::render::ParticleBatch;
	using engine::render::ParticleLayoutMatches;
	using engine::render::ParticleWorkBlockOf;
	engine::effects::EmitterBlock block;
	block.First = 32;
	block.Capacity = 6;
	block.Generation = 1;
	block.Revision = 5;
	block.CurveRevision = 7;
	engine::effects::EmitterSpawnState spawn;
	engine::effects::EmitterRuntime runtime;
	ParticleBatch batch;
	batch.Block = &block;
	batch.Spawn = &spawn;
	batch.Runtime = &runtime;
	batch.Index = 3;
	batch.Texture = engine::core::Name("smoke");
	batch.SourceWorld = engine::core::Name("first-world");
	const std::array prepared{batch};
	const std::array work{ParticleWorkBlockOf(batch)};
	const auto matches = [&] { return ParticleLayoutMatches(std::span(&batch, 1), prepared, work); };
	REQUIRE(matches());

	// Acceleration and curves preserve the work mapping.
	block.Acceleration = {3, -9, 0};
	block.Revision++;
	block.Curves.Size[0] = 2;
	block.CurveRevision++;
	CHECK(matches());

	// A copied source packet rebinds without another work upload.
	auto copiedBlock = block;
	auto copiedSpawn = spawn;
	auto copiedRuntime = runtime;
	batch.Block = &copiedBlock;
	batch.Spawn = &copiedSpawn;
	batch.Runtime = &copiedRuntime;
	CHECK(matches());
	batch = prepared[0];

	// Texture, generated-image owner, camera offset and soft masking change
	// material groups.
	batch.Texture = engine::core::Name("fire");
	CHECK_FALSE(matches());
	batch = prepared[0];
	batch.SourceWorld = engine::core::Name("second-world");
	CHECK_FALSE(matches());
	batch = prepared[0];
	batch.ZOffset = 3;
	CHECK_FALSE(matches());
	batch = prepared[0];
	batch.SoftParticles = !batch.SoftParticles;
	CHECK_FALSE(matches());
	batch = prepared[0];
	batch.DepthFade = 0.5f;
	CHECK_FALSE(matches());
	batch = prepared[0];
	batch.HaloSize = 6.0f;
	CHECK_FALSE(matches());
	batch = prepared[0];
	REQUIRE(matches());

	// Block ranges and membership change work destinations.
	block.First++;
	CHECK_FALSE(matches());
	block.First--;
	block.Capacity++;
	CHECK_FALSE(matches());
	block.Capacity--;
	batch.Index++;
	CHECK_FALSE(matches());
	batch = prepared[0];
	batch.Runtime = nullptr;
	CHECK_FALSE(matches());
	CHECK_FALSE(ParticleLayoutMatches({}, prepared, work));
	batch = prepared[0];
	REQUIRE(matches());

	// Variable timing changes invalidate the resident timeline.
	block.VariableFlipbookTiming = true;
	CHECK_FALSE(matches());
	block.VariableFlipbookTiming = false;
	block.Frames++;
	CHECK_FALSE(matches());
	block.Frames--;
	block.InvalidFlipbookTiming = true;
	CHECK_FALSE(matches());
}
