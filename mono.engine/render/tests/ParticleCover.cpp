// How often particles cover a picture, and which of them it leaves out when that is too much.

#include "presentation/ParticleCover.hpp"

#include "nodes/MeshParticleLimit.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

TEST_SUITE_ID("engine.render.particlecover")

using namespace engine;
using core::Vector3;
using render::CoverView;
using render::ParticleCloud;

namespace {
	// Seventy degrees high, as a player sees.
	constexpr float HIGH = 70.0f * std::numbers::pi_v<float> / 180.0f;

	glm::mat4 Look(const Vector3 &from, const Vector3 &to) {
		return glm::perspective(HIGH, 16.0f / 9.0f, 0.1f, 2000.0f) *
			   glm::lookAt(
				   glm::vec3{from.X, from.Y, from.Z}, glm::vec3{to.X, to.Y, to.Z}, glm::vec3{0, 1, 0}
			   );
	}

	struct Emitter {
		effects::EmitterBlock Block;
		effects::EmitterSpawnState Spawn;
		uint32_t Count = 0;
		ParticleCloud Cloud() const {
			return render::CloudOf(Block, Spawn);
		}
	};

	// Particles of one size that fly to all sides from a place.
	Emitter Burst(const Vector3 &at, uint32_t count, float size, float speed, float life) {
		Emitter made;
		made.Count = count;
		made.Block.Frame.Position = at;
		std::fill_n(made.Block.Curves.Size, effects::CURVE_SAMPLES, size);
		made.Spawn.Shape = effects::ParticleShape::Sphere;
		made.Spawn.Emission = {0, 1, 0};
		made.Spawn.Speed = {0.0f, speed};
		made.Spawn.Lifetime = {life, life};
		return made;
	}

	// The screens a cloud covers, counted square by square with its particles thrown at random.
	float Counted(const ParticleCloud &cloud, const Vector3 &eye, const Vector3 &to) {
		std::mt19937 random(28);
		std::uniform_real_distribution<float> any(-1.0f, 1.0f);
		const Vector3 ahead = (to - eye).Unit(), right = ahead.Cross({0, 1, 0}).Unit(),
					  up = right.Cross(ahead);
		const float high = std::tan(HIGH * 0.5f), wide = high * 16.0f / 9.0f;
		constexpr int EACH = 20'000;
		double share = 0.0;
		for (const auto &ball : cloud.Balls)
			for (int count = 0; count < EACH;) {
				const Vector3 in{any(random), any(random), any(random)};
				if (in.MagnitudeSquared() > 1.0f) continue;
				count++;
				const Vector3 away = cloud.Place + ball.Middle + in * ball.Radius - eye;
				const float depth = away.Dot(ahead);
				if (depth < 0.1f) continue;
				const float half = 0.5f * std::sqrt(ball.Area) / depth;
				const auto within = [half](float middle, float side) {
					return std::max(std::min(middle + half, side) - std::max(middle - half, -side), 0.0f) /
						   (2.0f * side);
				};
				share += within(away.Dot(right) / depth, wide) * within(away.Dot(up) / depth, high);
			}
		return float(share / (EACH * ParticleCloud::AGES));
	}
}

TEST_CASE("the screens an emitter covers are told from its settings", "[render][particles][cover]") {
	const auto tells = [](const Emitter &emitter, const Vector3 &eye, const Vector3 &to, float factor) {
		const ParticleCloud cloud = emitter.Cloud();
		REQUIRE(cloud.Known);
		const CoverView view(Look(eye, to));
		const float told = view.ShareOf(cloud), counted = Counted(cloud, eye, to);
		INFO("told " << told << ", counted " << counted);
		CHECK(told <= counted * factor);
		CHECK(told >= counted / factor);
		CHECK(told <= view.MostOf(1.0f, cloud.Area, cloud.Density) * 1.001f);
		const core::AABB box{cloud.Place + cloud.Box.Minimum, cloud.Place + cloud.Box.Maximum};
		CHECK(told <= view.MostOf(1.0f, cloud.Area, cloud.Density, box) * 1.001f);
		return told;
	};
	const Vector3 none;
	const Emitter blast = Burst(none, 1, 0.3f, 12.0f, 2.0f);
	// Far off, across the edge, from its skin and from its middle.
	const float far = tells(blast, {0, 0, 200}, none, 1.1f);
	CHECK(tells(blast, {0, 0, 100}, none, 1.1f) > 3.5f * far);
	tells(blast, {0, 0, 60}, {-85, 0, 0}, 2.0f);
	tells(blast, {0, 0, 20}, none, 1.5f);
	tells(blast, none, {0, 0, -1}, 1.5f);
	// Large pieces about the eye, each of them no more than the whole picture.
	tells(Burst(none, 1, 5.0f, 10.0f, 2.0f), none, {0, 0, -1}, 2.0f);
	CHECK(CoverView(Look({0, 0, 60}, {0, 0, 120})).ShareOf(blast.Cloud()) == 0.0f);

	// Rising smoke is where the smoke is and not where it is born.
	Emitter smoke = Burst(none, 1, 2.0f, 2.0f, 10.0f);
	smoke.Spawn.Shape = effects::ParticleShape::Box;
	smoke.Spawn.Speed = {2.0f, 2.0f};
	smoke.Spawn.SpreadX = smoke.Spawn.SpreadY = 0.15f;
	tells(smoke, {0, 10, 30}, {0, 10, 0}, 1.5f);
	CHECK(smoke.Cloud().Balls[3].Middle.Y > 15.0f);
	// Its settings turn with the emitter and slow down with drag.
	smoke.Block.Frame = core::CFrame::Angles(0, 0, std::numbers::pi_v<float> * 0.5f);
	CHECK(smoke.Cloud().Balls[3].Middle.X < -15.0f);
	smoke.Block.Drag = 1.0f;
	CHECK(smoke.Cloud().Balls[3].Middle.X > -2.1f);

	// Its acceleration does not turn, whether or not the particles are locked to it.
	smoke.Block.Acceleration = {0, -3, 0};
	const Vector3 loose = smoke.Cloud().Balls[3].Middle;
	smoke.Block.Locked = true;
	CHECK((smoke.Cloud().Balls[3].Middle - loose).Magnitude() < 1.0e-3f);

	// The sun sees the same at every distance, and nothing beside its map.
	const auto sun = [](float aside) {
		return glm::ortho(-20.0f, 20.0f, -20.0f, 20.0f, 0.0f, 100.0f) *
			   glm::lookAt(glm::vec3{aside, 50, 0}, glm::vec3{aside, 0, 0}, glm::vec3{0, 0, 1});
	};
	const ParticleCloud small = Burst(none, 1, 2.0f, 1.0f, 1.0f).Cloud();
	CHECK(std::abs(CoverView(sun(0)).ShareOf(small) - 4.0f / 1600.0f) < 1.0e-5f);
	CHECK(std::abs(CoverView(sun(20)).ShareOf(small) - 2.0f / 1600.0f) < 1.0e-5f);
	CHECK(CoverView(sun(30)).ShareOf(small) == 0.0f);

	// Settings that are no numbers cover nothing.
	Emitter wrong = blast;
	wrong.Spawn.Speed.Maximum = std::numeric_limits<float>::infinity();
	CHECK_FALSE(wrong.Cloud().Known);
	CHECK(CoverView(Look({0, 0, 60}, none)).ShareOf(wrong.Cloud()) == 0.0f);
}

TEST_CASE("only what covers the most is thinned out, and smoothly", "[render][particles][cover]") {
	std::vector<float> scratch, screens;
	constexpr float SOLID = render::MAXIMUM_MESH_PARTICLE_SCREENS, FLAT = render::MAXIMUM_PARTICLE_SCREENS;
	const auto gone = [&](const std::vector<Emitter> &emitters, const CoverView &view, float limit) {
		screens.clear();
		for (const Emitter &emitter : emitters)
			screens.push_back(view.ScreensOf(emitter.Cloud(), emitter.Count, limit));
		const float ceiling = render::CoverCeiling(screens, limit, scratch);
		std::vector<float> shares;
		for (const float one : screens)
			shares.push_back(render::ThinnedShare(one, ceiling));
		return shares;
	};
	const Vector3 none;
	const CoverView inside(Look(none, {0, 0, -1}));

	// A rocket bursts about the player, two hundred stones: none may go.
	CHECK(gone({Burst(none, 200, 0.3f, 12.0f, 2.0f)}, inside, SOLID)[0] == 0.0f);
	// Six thousand cubes of four metres on one spot are too much, and the sparks beside them
	// are none of it.
	const Emitter cubes = Burst({0, 0, -8}, 6'000, 4.0f, 0.0f, 1.0f),
				  sparks = Burst(none, 500, 0.1f, 5.0f, 1.0f);
	auto shares = gone({sparks, cubes}, inside, SOLID);
	CHECK(shares[0] == 0.0f);
	CHECK(shares[1] > 0.5f);
	CHECK(screens[0] + screens[1] * (1.0f - shares[1]) <= SOLID * 1.001f);
	// Nor does it matter who is asked first.
	CHECK(gone({cubes, sparks}, inside, SOLID)[0] == shares[1]);

	// Smoke that fills the picture twenty times over is meant. The player stands in it.
	Emitter smoke = Burst(none, 100, 3.0f, 2.0f, 6.0f);
	const float once = inside.ScreensOf(smoke.Cloud(), 100, FLAT);
	smoke.Count = uint32_t(20.0f * 100.0f / once);
	INFO(smoke.Count << " puffs");
	CHECK(gone({smoke}, inside, FLAT)[0] == 0.0f);
	CHECK(std::abs(screens[0] - 20.0f) < 0.5f);
	smoke.Count *= 40;
	CHECK(gone({smoke}, inside, FLAT)[0] > 0.6f);

	// The sun's map has its own count, whatever the eye sees.
	const CoverView sun(
		glm::ortho(-20.0f, 20.0f, -20.0f, 20.0f, 0.0f, 100.0f) *
		glm::lookAt(glm::vec3{0, 50, 0}, glm::vec3{0, 0, 0}, glm::vec3{0, 0, 1})
	);
	CHECK(gone({Burst(none, 200, 0.3f, 12.0f, 2.0f)}, sun, SOLID)[0] == 0.0f);
	const float shaded = gone({cubes}, sun, SOLID)[0];
	CHECK(std::abs(shaded - (1.0f - SOLID / 60.0f)) < 0.01f);

	// An eye flies through a cloud of large pieces, fifteen metres a second: they thin out,
	// come back whole, and never by much at once.
	const Emitter cloud = Burst(none, 4'000, 5.0f, 10.0f, 2.0f);
	// How far the shader goes in the order of the particles, and what that does to one of them.
	const auto last = [](float gone) { return std::max(1.5f * (1.0f - gone), 3.0f * (1.0f - gone) - 1.0f); };
	float before = 0.0f, largest = 0.0f, step = 0.0f;
	for (int at = 0; at <= 4'000; at++) {
		const float z = 500.0f - float(at) * 0.25f;
		const float now = gone({cloud}, CoverView(Look({3, 2, z}, {3, 2, z - 1})), SOLID)[0];
		if (at == 0 || at == 4'000) CHECK(now == 0.0f);
		step = std::max(step, std::abs(std::log(last(now) / last(before))) / 0.5f);
		largest = std::max(largest, now);
		before = now;
	}
	CHECK(largest > 0.5f);
	// So even at that speed a piece does not go at once.
	INFO(step << " of its size in a tick, " << largest << " gone");
	CHECK(step < 0.6f);

	// Any crowd fits, and whoever loses some covers as much afterwards as each of the others.
	std::mt19937 random(28);
	for (int round = 0; round < 200; round++) {
		screens.resize(1 + random() % 60);
		float total = 0.0f;
		for (float &one : screens)
			total += one = float(random() % 1000) * 0.01f;
		const float limit = float(random() % 200);
		const float ceiling = render::CoverCeiling(screens, limit, scratch);
		float left = 0.0f;
		for (const float one : screens)
			left += one * (1.0f - render::ThinnedShare(one, ceiling));
		CHECK(std::abs(left - std::min(total, limit)) < 0.01f + limit * 1.0e-4f);
	}

	// A cube fills its square, a tile half of it and a splinter next to nothing.
	CHECK(render::MeshCover({0.5f, 0.5f, 0.5f}) == 1.0f);
	CHECK(render::MeshCover({2.0f, 0.0f, 2.0f}) == 0.5f);
	CHECK(render::MeshCover({0.01f, 1.0f, 0.01f}) < 0.02f);
	CHECK(render::MeshCover({}) == 1.0f);

	// The meshes of a picture go through the same count.
	std::vector<render::MeshParticleShare> meshes{
		{.Count = 1000, .Screens = 0.001f}, {.Count = 100, .Screens = 0.5f}
	};
	CHECK(render::ThinMeshParticles(meshes, SOLID, screens, scratch) == 38);
	CHECK(meshes[0].Gone == 0.0f);
	CHECK(render::ThinnedCount(meshes[1].Count, meshes[1].Gone) == 38);
}

TEST_CASE("what a crowd covers at most is told from the box about it", "[render][particles][cover]") {
	std::mt19937 random(7);
	const auto any = [&](float low, float high) {
		return std::uniform_real_distribution<float>(low, high)(random);
	};
	size_t nearer = 0;
	for (int crowd = 0; crowd < 2000; crowd++) {
		const Vector3 eye{any(-60, 60), any(-10, 10), any(-60, 60)};
		// A lens from a spyglass to one that sees nearly half of everything.
		const CoverView view(
			glm::perspective(any(0.05f, 2.6f), any(0.5f, 2.0f), 0.1f, 2000.0f) *
			glm::lookAt(
				glm::vec3{eye.X, eye.Y, eye.Z},
				glm::vec3{any(-5, 5), any(-5, 5), any(-5, 5)},
				glm::vec3{0, 1, 0}
			)
		);
		float screens = 0.0f, count = 0.0f, area = 0.0f, density = 0.0f;
		core::AABB box;
		for (int at = 0; at < 8; at++) {
			Emitter emitter = Burst(
				{any(-20, 20), any(-5, 5), any(-20, 20)},
				100,
				any(0.05f, 3.0f),
				any(0.0f, 12.0f),
				any(0.2f, 4.0f)
			);
			emitter.Block.Acceleration = {0, any(-9, 9), 0};
			const ParticleCloud cloud = emitter.Cloud();
			REQUIRE(cloud.Known);
			const Vector3 low = cloud.Place + cloud.Box.Minimum, high = cloud.Place + cloud.Box.Maximum;
			box = at == 0 ? core::AABB{low, high} : core::AABB{box.Minimum.Min(low), box.Maximum.Max(high)};
			count += float(emitter.Count);
			area += cloud.Area * float(emitter.Count);
			density += cloud.Density * float(emitter.Count);
			// Each way it is told: from its balls, and roughly for one that covers little.
			screens += std::max(
				view.ScreensOf(cloud, emitter.Count, 0.0f), view.ScreensOf(cloud, emitter.Count, 1.0e9f)
			);
		}
		const float anywhere = view.MostOf(count, area, density),
					here = view.MostOf(count, area, density, box);
		INFO("crowd " << crowd << ": " << screens << " screens, told at most " << here);
		REQUIRE(screens <= here * 1.001f);
		REQUIRE(here <= anywhere);
		nearer += here < 0.5f * anywhere;
	}
	CHECK(nearer > 500);
}
