#include <engine/core/FrameGraph.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.graph.shadow")

using Catch::Approx;
using engine::core::AABB;
using engine::core::CFrame;
using engine::core::FrameGraph;
using engine::core::Vector3;
using engine::graph::BoundsOfAll;
using engine::graph::Cull;
using engine::graph::CullAndBound;
using engine::graph::FitDirectionalLight;
using engine::graph::Frustum;
using engine::scene::Camera;
using engine::scene::DrawInstance;

namespace {
	struct RunningJobs {
		RunningJobs() {
			engine::parallel::Jobs::Start(4);
		}
		~RunningJobs() {
			engine::parallel::Jobs::Stop();
		}
	};

	// Where a world point lands in the light's clip space.
	glm::vec3 Project(const glm::mat4 &lightViewProjection, const Vector3 &point) {
		const glm::vec4 clip = lightViewProjection * glm::vec4{point.X, point.Y, point.Z, 1.0f};
		return glm::vec3{clip} / clip.w;
	}

	bool Recorded(std::string_view name) {
		for (const engine::core::FrameSpan &span : FrameGraph::Spans()) {
			if (span.Name == name) {
				return true;
			}
		}
		return false;
	}

	DrawInstance At(const Vector3 &position, float halfExtent = 0.5f) {
		DrawInstance instance;
		instance.Frame = CFrame{position};
		instance.HalfExtent = Vector3{halfExtent, halfExtent, halfExtent};
		return instance;
	}

	// A camera at the origin looking down -Z, built through `ResolveCamera` for
	// the reason `tests/Frustum.cpp` gives: it is the one place the engine
	// decides what a camera's matrices are.
	Frustum Looking() {
		Camera camera;
		camera.NearPlane = 0.1f;
		camera.FarPlane = 100.0f;

		return Frustum::FromViewProjection(
			engine::scene::ResolveCamera(CFrame{Vector3::Zero}, camera, 16.0f / 9.0f).ViewProjection
		);
	}
}

TEST_CASE("everything in the bounds lands inside the light's clip volume", "[graph][shadow]") {
	// **The property the whole fit exists for.** A caster outside the map is a
	// caster that does not shadow, and the symptom is an object floating with
	// nothing under it.
	const AABB bounds = AABB::FromCentre(Vector3{0.0f, 0.0f, 0.0f}, Vector3{20.0f, 5.0f, 20.0f});
	const glm::mat4 light = FitDirectionalLight(bounds, Vector3{-0.45f, -0.8f, -0.4f});

	// Every corner of the box, which is the worst case for a fit.
	for (int corner = 0; corner < 8; corner++) {
		const Vector3 point{
			(corner & 1) != 0 ? bounds.Maximum.X : bounds.Minimum.X,
			(corner & 2) != 0 ? bounds.Maximum.Y : bounds.Minimum.Y,
			(corner & 4) != 0 ? bounds.Maximum.Z : bounds.Minimum.Z,
		};

		const glm::vec3 clip = Project(light, point);
		INFO("corner " << corner << " at " << clip.x << ", " << clip.y << ", " << clip.z);

		CHECK(clip.x >= -1.0f);
		CHECK(clip.x <= 1.0f);
		CHECK(clip.y >= -1.0f);
		CHECK(clip.y <= 1.0f);

		// **Vulkan's depth range**, zero to one. An OpenGL-convention
		// projection would put the near half at negative depth, and every
		// comparison against the map would be half a unit out.
		CHECK(clip.z >= 0.0f);
		CHECK(clip.z <= 1.0f);
	}
}

TEST_CASE("the fit does not change size as the light turns", "[graph][shadow]") {
	// **Rotation invariance is why the fit is to a sphere and not to the box
	// axis by axis.** A map that resizes as the sun moves makes its own shadow
	// edges crawl, and that reads as a filtering bug rather than as a fit one.
	const AABB bounds = AABB::FromCentre(Vector3::Zero, Vector3{10.0f, 3.0f, 10.0f});

	// **The matrix's own scale, not the separation of two world points.** Two
	// points along world X foreshorten as the light turns away from them, so
	// their clip-space distance moves even when the map does not - the first
	// version of this test measured that and failed for the right reason.
	//
	// What is actually invariant is the extent the projection maps to the clip
	// boundary, and for `Projection * View` with an orthonormal view that is the
	// length of the first row's `xyz`: one over the fitted radius.
	const auto scale = [&bounds](const Vector3 &direction) {
		const glm::mat4 light = FitDirectionalLight(bounds, direction);
		return glm::length(glm::vec3{light[0][0], light[1][0], light[2][0]});
	};

	const float straightDown = scale(Vector3{0.0f, -1.0f, 0.0f});

	for (const Vector3 &direction :
		 {Vector3{-0.5f, -0.7f, -0.5f},
		  Vector3{1.0f, -0.2f, 0.0f},
		  Vector3{0.0f, -0.3f, 1.0f},
		  Vector3{-1.0f, -1.0f, -1.0f}}) {
		INFO("direction " << direction.X << ", " << direction.Y << ", " << direction.Z);
		CHECK(scale(direction) == Approx(straightDown).margin(1e-5));
	}
}

TEST_CASE("a sub-texel translation keeps a directional shadow matrix", "[graph][shadow]") {
	// The eye body is deliberately absent from the presentation domain. Once
	// that domain is static, a camera's small motion must not move the map's
	// texel grid or make every shadow edge crawl.
	const AABB bounds = AABB::FromCentre(Vector3{4.0f, 2.0f, -6.0f}, Vector3{12.0f, 5.0f, 9.0f});
	const Vector3 direction{0.0f, -1.0f, 0.0f};
	const glm::mat4 first = FitDirectionalLight(bounds, direction, 2048);
	const AABB moved = AABB::FromCentre(bounds.Centre() + Vector3{.001f, 0.0f, 0.0f}, bounds.Size() * .5f);
	const glm::mat4 second = FitDirectionalLight(moved, direction, 2048);

	CHECK(first == second);
	for (int corner = 0; corner < 8; ++corner) {
		const Vector3 point{
			(corner & 1) != 0 ? moved.Maximum.X : moved.Minimum.X,
			(corner & 2) != 0 ? moved.Maximum.Y : moved.Minimum.Y,
			(corner & 4) != 0 ? moved.Maximum.Z : moved.Minimum.Z,
		};
		const glm::vec3 clip = Project(second, point);
		CHECK(clip.x >= -1.0f);
		CHECK(clip.x <= 1.0f);
		CHECK(clip.y >= -1.0f);
		CHECK(clip.y <= 1.0f);
		CHECK(clip.z >= 0.0f);
		CHECK(clip.z <= 1.0f);
	}
}

TEST_CASE("a light straight down does not produce NaN", "[graph][shadow]") {
	// The ordinary case for a sun, and the one where a naive `lookAt` has its
	// up vector parallel to its forward - which produces a matrix full of NaN
	// rather than an error, and a scene that renders black with nothing in the
	// log.
	const glm::mat4 light =
		FitDirectionalLight(AABB::FromCentre(Vector3::Zero, Vector3::One * 5.0f), Vector3{0.0f, -1.0f, 0.0f});

	const glm::vec3 clip = Project(light, Vector3::Zero);
	CHECK(std::isfinite(clip.x));
	CHECK(std::isfinite(clip.y));
	CHECK(std::isfinite(clip.z));
}

TEST_CASE("a light with no direction shadows nothing", "[graph][shadow]") {
	// The conservative answer. A caller with no direction has a bug, and a
	// scene rendered entirely in shadow would hide it behind a symptom that
	// looks like a renderer fault.
	const glm::mat4 light = FitDirectionalLight(AABB::FromCentre(Vector3::Zero, Vector3::One), Vector3::Zero);

	CHECK(light == glm::mat4{1.0f});
}

TEST_CASE("something nearer the light is nearer in the map", "[graph][shadow]") {
	// The comparison the fragment shader makes. If depth ran the other way,
	// every surface would shadow itself and nothing else.
	const AABB bounds = AABB::FromCentre(Vector3::Zero, Vector3{5.0f, 10.0f, 5.0f});
	const glm::mat4 light = FitDirectionalLight(bounds, Vector3{0.0f, -1.0f, 0.0f});

	const glm::vec3 high = Project(light, Vector3{0.0f, 8.0f, 0.0f});
	const glm::vec3 low = Project(light, Vector3{0.0f, -8.0f, 0.0f});

	CHECK(high.z < low.z);
}

TEST_CASE(
	"the bounds of a draw list cover every instance, and an empty list is a unit box", "[graph][shadow]"
) {
	{
		const std::vector<DrawInstance> instances{
			At(Vector3{-10.0f, 0.0f, 0.0f}),
			At(Vector3{10.0f, 0.0f, 0.0f}),
			At(Vector3{0.0f, 5.0f, 0.0f}, 2.0f),
		};

		const AABB bounds = BoundsOfAll(instances);

		CHECK(bounds.Minimum.X == Approx(-10.5f));
		CHECK(bounds.Maximum.X == Approx(10.5f));
		CHECK(bounds.Maximum.Y == Approx(7.0f));
	}
	{
		// Nothing here accumulates from an empty sentinel - `AABB.hpp` says so and
		// says why - and a light fitted to an inverted box frames nothing.
		const AABB bounds = BoundsOfAll({});

		CHECK(bounds.Minimum.X <= bounds.Maximum.X);
		CHECK(bounds.Size().X == Approx(2.0f));
	}
}

TEST_CASE("the fused cull and bound walk answers exactly what the two separate ones did", "[graph][shadow]") {
	{
		// **`CullAndBound` is an optimisation, so the only property worth pinning is
		// that it changed nothing.** It exists because the two passes it replaces
		// each derived the same `BoundsOf` per instance, and that bound is the
		// expensive half of both.
		//
		// The box is compared for **exact** equality rather than approximately: the
		// unions run over the same instances in the same order, so the floats have
		// to be identical, and an `Approx` here would let a reordering through.
		std::vector<DrawInstance> instances{
			At(Vector3{0.0f, 0.0f, -5.0f}),
			At(Vector3{0.0f, 0.0f, 5.0f}),
			At(Vector3{2.0f, 1.0f, -20.0f}, 1.5f),
			At(Vector3{0.0f, 0.0f, -400.0f}),
			At(Vector3{-3.0f, -2.0f, -8.0f}),
			At(Vector3{0.0f, 0.0f, 0.75f}),
		};
		// The last stands behind the eye, and has bones that may reach before it.
		instances.back().SkinCount = 2;

		const Frustum frustum = Looking();

		std::vector<uint32_t> expected;
		const size_t expectedCount = Cull(instances, frustum, expected);
		const AABB expectedBounds = BoundsOfAll(instances);

		std::vector<uint32_t> visible;
		AABB bounds;
		FrameGraph::SetEnabled(true);
		FrameGraph::BeginFrame();
		const size_t count = CullAndBound(instances, frustum, visible, bounds);
		FrameGraph::EndFrame();
		const bool recordedSerialScan = Recorded("cull-bound.serial scan");
		FrameGraph::SetEnabled(false);

		// Something has to survive and something has to be rejected, or this passes
		// against a function that always says one thing.
		REQUIRE(expectedCount > 0);
		REQUIRE(expectedCount < instances.size());

		CHECK(count == expectedCount);

		// **The order, not just the membership.** `scene::OrderForDrawing` keeps the
		// opaque head in world order so a recording replays as itself, and this list
		// is where that order comes from.
		CHECK(visible == expected);
		CHECK(bounds == expectedBounds);
		CHECK(recordedSerialScan);
	}
	{
		// The sentinel has one definition and both entry points have to reach it.
		// Seeded with rubbish so a function that writes nothing fails here.
		std::vector<uint32_t> visible{7, 7, 7};
		AABB bounds{Vector3{5.0f, 5.0f, 5.0f}, Vector3{6.0f, 6.0f, 6.0f}};

		const size_t count = CullAndBound({}, Looking(), visible, bounds);

		CHECK(count == 0);
		CHECK(visible.empty());
		CHECK(bounds == BoundsOfAll({}));
	}
}

TEST_CASE("parallel cull and bound matches the serial contracts across chunks", "[graph][shadow]") {
	const RunningJobs jobs;
	std::vector<DrawInstance> instances;
	instances.reserve(20'000);
	for (uint32_t index = 0; index < 20'000; index++) {
		const float x = (index % 5) == 0 ? 0.0f : 500.0f + static_cast<float>(index % 11);
		instances.push_back(At(Vector3{x, static_cast<float>(index % 7), -10.0f}));
	}

	const Frustum frustum = Looking();
	std::vector<uint32_t> expected;
	const size_t expectedCount = Cull(instances, frustum, expected);
	const AABB expectedBounds = BoundsOfAll(instances);
	std::vector<uint32_t> visible;
	AABB bounds;

	FrameGraph::SetEnabled(true);
	FrameGraph::BeginFrame();
	const size_t visibleCount = CullAndBound(instances, frustum, visible, bounds);
	FrameGraph::EndFrame();
	const bool recordedSetup = Recorded("cull-bound.parallel setup");
	const bool recordedScan = Recorded("cull-bound.parallel scan");
	const bool recordedMerge = Recorded("cull-bound.parallel merge");
	FrameGraph::SetEnabled(false);

	CHECK(visibleCount == expectedCount);
	CHECK(visible == expected);
	CHECK(bounds == expectedBounds);
	CHECK(recordedSetup);
	CHECK(recordedScan);
	CHECK(recordedMerge);
}

namespace {
	// World-space width of one texel of a 2048 map fitted with `lightViewProjection`.
	float TexelWidth(const glm::mat4 &lightViewProjection) {
		const glm::vec3 row{lightViewProjection[0][0], lightViewProjection[1][0], lightViewProjection[2][0]};
		return 2.0f / (glm::length(row) * 2048.0f);
	}
}

TEST_CASE("a spread-out world keeps fine shadow texels around the eye", "[graph][shadow]") {
	// The NonEuclidean demo builds its hidden rooms up to 1100 studs away. A
	// whole-world fit gave 0.6-stud texels, so a character's shadow came out as
	// several offset blocky copies with its feet biased away.
	const AABB world{Vector3{-50.0f, -1.0f, -1130.0f}, Vector3{330.0f, 25.0f, 25.0f}};
	const Vector3 direction{-0.45f, -0.8f, -0.4f};
	const Vector3 eye{110.0f, 5.0f, 14.0f};

	CHECK(TexelWidth(FitDirectionalLight(world, direction, 2048)) > 0.5f);

	const AABB domain = engine::graph::DirectionalShadowDomain(world, eye);
	const glm::mat4 light = FitDirectionalLight(domain, direction, 2048);
	CHECK(TexelWidth(light) < 0.11f);

	// A character a few studs from the eye lands well inside the map.
	const glm::vec3 feet = Project(light, eye + Vector3{3.0f, -5.0f, -4.0f});
	CHECK(std::abs(feet.x) < 0.5f);
	CHECK(std::abs(feet.y) < 0.5f);
	CHECK(feet.z > 0.0f);
	CHECK(feet.z < 1.0f);

	// Walking less than a texel leaves the raster where it was.
	const glm::mat4 stepped = FitDirectionalLight(
		engine::graph::DirectionalShadowDomain(world, eye + Vector3{0.001f, 0.0f, 0.0f}), direction, 2048
	);
	CHECK(stepped == light);
}

TEST_CASE("a thing that falls off a world leaves the raster of the sun's map alone", "[graph][shadow]") {
	// A character that stood on the edge of a field of balls and stepped off it made the
	// shadow of each ball flicker: every frame of the fall fitted a wider map, and in each
	// the edge of a shadow fell on other texels.
	const AABB field{Vector3{-128.0f, -1.0f, -128.0f}, Vector3{128.0f, 6.0f, 128.0f}};
	const Vector3 direction{-0.45f, -0.8f, -0.4f};
	const auto rasters = [&](uint32_t sizes) {
		size_t count = 0;
		float width = 0.0f;
		glm::vec2 phase{0.0f};
		for (int frame = 0; frame < 120; ++frame) {
			const float seconds = float(frame) / 60.0f;
			const Vector3 falling{seconds * 8.0f, 4.0f - 30.0f * seconds * seconds, 136.0f};
			const AABB world = field.Union(AABB::FromCentre(falling, Vector3{1.0f, 2.5f, 1.0f}));
			const glm::mat4 light = FitDirectionalLight(world, direction, 2048, sizes);
			for (const Vector3 &corner : {world.Minimum, world.Maximum}) {
				const glm::vec3 clip = Project(light, corner);
				CHECK(std::max({std::abs(clip.x), std::abs(clip.y), std::abs(clip.z - 0.5f) * 2.0f}) <= 1.0f);
			}
			// Where in its texel a fixed point of the world lies. A twentieth of a texel is
			// far below what a shadow's soft edge shows.
			const glm::vec2 texel = glm::vec2(Project(light, Vector3{10.0f, 0.0f, 20.0f})) * 1024.0f;
			const glm::vec2 moved = texel - phase - glm::round(texel - phase);
			if (TexelWidth(light) != Approx(width).epsilon(1e-5) || glm::length(moved) > 0.05f) ++count;
			width = TexelWidth(light);
			phase = texel;
		}
		return count;
	};
	CHECK(rasters(0) > 40);
	CHECK(rasters(engine::graph::DIRECTIONAL_SHADOW_SIZES) <= 8);

	// What that costs a map: the texels of the size above it at worst.
	const float exact = TexelWidth(FitDirectionalLight(field, direction, 2048));
	const float stepped =
		TexelWidth(FitDirectionalLight(field, direction, 2048, engine::graph::DIRECTIONAL_SHADOW_SIZES));
	CHECK(stepped >= exact * 0.999f);
	CHECK(stepped < exact * 1.05f);
}

TEST_CASE("a small world keeps its whole-world shadow fit", "[graph][shadow]") {
	const AABB world = AABB::FromCentre(Vector3::Zero, Vector3{30.0f, 2.0f, 30.0f});
	const AABB domain = engine::graph::DirectionalShadowDomain(world, Vector3{200.0f, 0.0f, 0.0f});
	CHECK(domain.Minimum == world.Minimum);
	CHECK(domain.Maximum == world.Maximum);
}

TEST_CASE("a shadow map is asked only for what can darken it", "[graph][shadow]") {
	using engine::graph::ShadowCasterTest;
	const Vector3 down{0.0f, -1.0f, 0.0f};
	// A map of 64 texels, each of two metres or a little more.
	const AABB world = AABB::FromCentre(Vector3::Zero, Vector3{36.0f, 36.0f, 36.0f});
	const glm::mat4 light = FitDirectionalLight(world, down, 64);
	const float texel = TexelWidth(light) * 2048.0f / 64.0f;
	const ShadowCasterTest any(light, 64, 0.0f), whole(light, 64, 1.0f);

	CHECK(any.Casts(At({0.0f, 0.0f, 0.0f}, 0.001f)));
	CHECK(any.Casts(At({0.0f, 5000.0f, 0.0f})));
	CHECK(any.Casts(At({0.0f, -5000.0f, 0.0f})));
	CHECK_FALSE(any.Casts(At({5000.0f, 0.0f, 0.0f})));
	CHECK_FALSE(any.Casts(At({0.0f, 0.0f, -5000.0f})));
	// Its middle is outside and a corner is not.
	CHECK(any.Casts(At({texel * 33.0f, 0.0f, 0.0f}, texel * 2.0f)));

	CHECK(whole.Casts(At({0.0f, 0.0f, 0.0f}, texel * 0.51f)));
	CHECK_FALSE(whole.Casts(At({0.0f, 0.0f, 0.0f}, texel * 0.49f)));
	// A pole under a sun straight above is as small as its top, and long once it
	// lies down.
	DrawInstance pole = At({0.0f, 0.0f, 0.0f});
	pole.HalfExtent = {0.1f, texel * 3.0f, 0.1f};
	CHECK_FALSE(whole.Casts(pole));
	pole.Frame = CFrame::Angles(1.57f, 0.0f, 0.0f);
	CHECK(whole.Casts(pole));
	pole.Frame = CFrame::Angles(0.0f, 0.0f, 1.57f);
	CHECK(whole.Casts(pole));

	// By the eight corners of each thing, seen from the light.
	int kept = 0, spared = 0;
	for (int step = 0; step < 4000; ++step) {
		const float turn = float(step) * 0.7f, away = texel * 30.0f * float(step % 97) / 96.0f;
		const float width = 0.1f * float(1 + step % 5);
		DrawInstance thing = At({std::cos(turn) * away, float(step % 7), std::sin(turn) * away});
		const Vector3 at = thing.Frame.Position;
		thing.HalfExtent = {width, texel * float(step % 11) / 8.0f, width};
		thing.Frame = CFrame::Angles(turn, turn * 0.3f, 0.0f);
		thing.Frame.Position = at;
		glm::vec2 least{1.0e9f}, most{-1.0e9f};
		for (int corner = 0; corner < 8; ++corner) {
			const Vector3 way{
				(corner & 1) != 0 ? thing.HalfExtent.X : -thing.HalfExtent.X,
				(corner & 2) != 0 ? thing.HalfExtent.Y : -thing.HalfExtent.Y,
				(corner & 4) != 0 ? thing.HalfExtent.Z : -thing.HalfExtent.Z
			};
			const Vector3 to = at + thing.Frame.VectorToWorldSpace(way);
			const glm::vec2 seen = glm::vec2(light * glm::vec4(to.X, to.Y, to.Z, 1.0f)) * 32.0f;
			least = glm::min(least, seen);
			most = glm::max(most, seen);
		}
		const float across = std::max(most.x - least.x, most.y - least.y);
		// Rounding decides at the very edge.
		if (std::abs(across - 1.0f) < 0.001f) continue;
		CHECK(any.Casts(thing));
		CHECK(whole.Casts(thing) == (across > 1.0f));
		++(across > 1.0f ? kept : spared);
	}
	CHECK(kept > 1000);
	CHECK(spared > 1000);
}
