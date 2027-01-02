#include <engine/graph/Cull.hpp>
#include <engine/graph/EntityFlow.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.graph.frustum")

using Catch::Approx;
using engine::core::AABB;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::graph::Cull;
using engine::graph::Frustum;
using engine::scene::Camera;
using engine::scene::DrawInstance;

namespace {
	// A camera at the origin looking down -Z, which is this engine's forward.
	//
	// Built through `scene::ResolveCamera` rather than by composing a
	// projection here - that function is the one place the engine decides what
	// a camera's matrices are, and a frustum derived from a second answer would
	// be testing agreement with something nothing else uses.
	glm::mat4 LookingMatrix(const Vector3 &from = Vector3::Zero, float aspect = 16.0f / 9.0f) {
		Camera camera;
		camera.NearPlane = 0.1f;
		camera.FarPlane = 100.0f;

		return engine::scene::ResolveCamera(CFrame{from}, camera, aspect).ViewProjection;
	}

	Frustum Looking(const Vector3 &from = Vector3::Zero, float aspect = 16.0f / 9.0f) {
		return Frustum::FromViewProjection(LookingMatrix(from, aspect));
	}

	DrawInstance At(const Vector3 &position, float halfExtent = 0.5f) {
		DrawInstance instance;
		instance.Frame = CFrame{position};
		instance.HalfExtent = Vector3{halfExtent, halfExtent, halfExtent};
		return instance;
	}

	struct RunningJobs {
		RunningJobs() {
			engine::parallel::Jobs::Start(4);
		}
		~RunningJobs() {
			engine::parallel::Jobs::Stop();
		}
	};
}

TEST_CASE("a point is inside only between the near, far and side planes", "[graph][frustum]") {
	const Frustum frustum = Looking();

	// The near plane is the one a wrong clip convention breaks: Vulkan's volume
	// is `0 <= z <= w` and OpenGL's is `-w <= z <= w`, and using the second here
	// would put the near plane behind the camera and pass everything.
	CHECK(frustum.Contains(Vector3{0.0f, 0.0f, -10.0f}));
	CHECK_FALSE(frustum.Contains(Vector3{0.0f, 0.0f, 10.0f}));
	CHECK_FALSE(frustum.Contains(Vector3{0.0f, 0.0f, -0.05f}));
	CHECK(frustum.Contains(Vector3{0.0f, 0.0f, -0.2f}));
	CHECK(frustum.Contains(Vector3{0.0f, 0.0f, -99.0f}));
	CHECK_FALSE(frustum.Contains(Vector3{0.0f, 0.0f, -101.0f}));

	// A frustum rather than a box: a point far off the axis is inside when it
	// is far away and outside when it is close.
	CHECK(frustum.Contains(Vector3{10.0f, 0.0f, -50.0f}));
	CHECK_FALSE(frustum.Contains(Vector3{10.0f, 0.0f, -1.0f}));
}

TEST_CASE("every plane's normal points inward and is unit length", "[graph][frustum]") {
	// The sign convention the whole file rests on: an outward normal rejects
	// everything, and the symptom is a black screen. Unit length matters because
	// the sphere test compares `SignedDistance` against a radius in metres.
	const Frustum frustum = Looking();
	const Vector3 inside{0.0f, 0.0f, -10.0f};

	for (const auto &plane : frustum.Planes) {
		INFO("plane normal " << plane.Normal.X << ", " << plane.Normal.Y << ", " << plane.Normal.Z);
		CHECK(plane.SignedDistance(inside) >= 0.0f);
		CHECK(plane.Normal.Magnitude() == Approx(1.0f).margin(1e-4));
	}
}

TEST_CASE("a box straddling a plane is visible and a sphere is culled by its radius", "[graph][frustum]") {
	// The direction the error has to go: a `true` costs a draw call, and a
	// `false` is a hole in the world.
	const Frustum frustum = Looking();

	// Centred behind the near plane, but big enough to reach past it.
	CHECK(frustum.Intersects(AABB::FromCentre(Vector3{0.0f, 0.0f, 1.0f}, Vector3{0.0f, 0.0f, 5.0f})));
	CHECK_FALSE(frustum.Intersects(AABB::FromCentre(Vector3{0.0f, 0.0f, 20.0f}, Vector3{1.0f, 1.0f, 1.0f})));

	CHECK(frustum.Intersects(Vector3{0.0f, 0.0f, 5.0f}, 10.0f));
	CHECK_FALSE(frustum.Intersects(Vector3{0.0f, 0.0f, 5.0f}, 1.0f));
}

TEST_CASE("a degenerate matrix accepts everything rather than nothing", "[graph][frustum]") {
	// The conservative direction. A projection with a zero field of view is a
	// caller's bug, and culling the world away would hide it behind a symptom
	// that looks like a renderer fault.
	const Frustum frustum = Frustum::FromViewProjection(glm::mat4{0.0f});

	CHECK(frustum.Contains(Vector3{0.0f, 0.0f, -10.0f}));
	CHECK(frustum.Contains(Vector3{1000.0f, 1000.0f, 1000.0f}));
}

TEST_CASE("a rotated cube is bounded by what it actually reaches", "[graph][frustum]") {
	// `OrientedBoxBounds`, not the centre and the half-extent. A unit cube turned
	// forty-five degrees reaches root two, and a bound smaller than the shape
	// is a part that vanishes as it turns near the screen edge.
	DrawInstance turned;
	turned.Frame = CFrame::Angles(0.0f, 0.7853982f, 0.0f);
	turned.HalfExtent = Vector3{0.5f, 0.5f, 0.5f};

	const AABB bound = engine::graph::BoundsOf(turned);
	CHECK(bound.Size().X == Approx(1.41421356f).margin(1e-3));
	CHECK(bound.Size().Y == Approx(1.0f).margin(1e-3));
}

TEST_CASE("culling keeps what is in front, in the order it was given", "[graph][frustum]") {
	const Frustum frustum = Looking();
	std::vector<uint32_t> visible;

	CHECK(Cull({}, frustum, visible) == 0);
	CHECK(visible.empty());

	const std::vector<DrawInstance> instances{
		At(Vector3{0.0f, 0.0f, -10.0f}),
		At(Vector3{0.0f, 0.0f, 10.0f}),
		At(Vector3{0.0f, 0.0f, -20.0f}),
		At(Vector3{500.0f, 0.0f, -10.0f}),
	};
	CHECK(Cull(instances, frustum, visible) == 2);
	CHECK(visible == std::vector<uint32_t>{0, 2});

	// Ordering is `scene::OrderForDrawing`'s job and culling must not disturb
	// it: cull first, then order the survivors.
	std::vector<DrawInstance> row;
	for (int index = 0; index < 32; index++) {
		row.push_back(At(Vector3{0.0f, 0.0f, -1.0f - static_cast<float>(index)}));
	}
	CHECK(Cull(row, frustum, visible) == row.size());
	for (uint32_t index = 0; index < visible.size(); index++) {
		CHECK(visible[index] == index);
	}
}

TEST_CASE("a skinned part is seen while a limb of it may reach into the view", "[graph][frustum]") {
	// Looking down -Z, the first two boxes lie just past the left edge, and the last far past.
	const Frustum frustum = Looking();
	float edge = 0.0f;
	while (frustum.Intersects(engine::graph::BoundsOf(At(Vector3{edge, 0.0f, -10.0f}))))
		edge -= 0.05f;
	std::vector<DrawInstance> instances{
		At(Vector3{edge, 0.0f, -10.0f}),
		At(Vector3{edge, 0.0f, -10.0f}),
		At(Vector3{edge - 50.0f, 0.0f, -10.0f}),
	};
	instances[1].SkinCount = instances[2].SkinCount = 3;

	std::vector<uint32_t> visible;
	CHECK(Cull(instances, frustum, visible) == 1);
	CHECK(visible == std::vector<uint32_t>{1});
	const std::vector<uint32_t> all{0, 1, 2};
	engine::graph::FilterByFrustum(instances, all, frustum, visible);
	CHECK(visible == std::vector<uint32_t>{1});
}

TEST_CASE("a parallel camera whitelist preserves entity order across chunks", "[graph][frustum]") {
	const RunningJobs jobs;
	const Frustum frustum = Looking();
	std::vector<DrawInstance> instances;
	instances.reserve(20'000);
	for (uint32_t index = 0; index < 20'000; index++) {
		const float x = (index % 3) == 0 ? 0.0f : 500.0f;
		instances.push_back(At(Vector3{x, 0.0f, -10.0f}));
	}

	std::vector<uint32_t> visible;
	CHECK(Cull(instances, frustum, visible) == 6'667);
	REQUIRE(visible.size() == 6'667);
	for (uint32_t kept = 0; kept < visible.size(); kept++) {
		CHECK(visible[kept] == kept * 3);
	}
}

TEST_CASE("a portal pane is culled per level rather than once for the eye", "[graph][cull]") {
	// A nested capture's camera is derived from whichever camera the tree is at,
	// so the same rectangle is on screen at one level and behind the camera at
	// the next.
	const Vector3 first{2.0f, 0.0f, 0.0f};
	const Vector3 second{0.0f, 2.0f, 0.0f};

	const glm::mat4 eye = LookingMatrix();

	// Ten metres down -Z, square in the middle of the view.
	CHECK(engine::graph::VisiblePane(eye, Vector3{0.0f, 0.0f, -10.0f}, first, second));

	// The same rectangle behind the camera, which is where a sub-camera that
	// stepped through it stands.
	CHECK_FALSE(engine::graph::VisiblePane(eye, Vector3{0.0f, 0.0f, 10.0f}, first, second));

	// Far off to the side, outside the field of view at that depth.
	CHECK_FALSE(engine::graph::VisiblePane(eye, Vector3{200.0f, 0.0f, -10.0f}, first, second));
}

TEST_CASE("a wide pane beside and behind a turned camera is not visible", "[graph][cull]") {
	// A camera that has just stepped through a hole, turned a little, with the
	// hole's far side a hand's width behind it. Part of the pane is in front of
	// the near plane and part is inside each side plane, so a box around it is
	// outside no single plane. None of it is on screen.
	const Vector3 first{5.0f, 0.0f, 0.0f};
	const Vector3 second{0.0f, 5.0f, 0.0f};
	for (const float yaw : {-0.35f, 0.35f}) {
		CAPTURE(yaw);
		Camera camera;
		camera.NearPlane = 0.1f;
		camera.FarPlane = 100.0f;
		const glm::mat4 eye =
			engine::scene::ResolveCamera(CFrame::Angles(0.0f, yaw, 0.0f), camera, 1.0f).ViewProjection;
		const Vector3 behind{-0.7f, -1.0f, 0.2f};
		CHECK_FALSE(engine::graph::VisiblePane(eye, behind, first, second));
		// The same pane a stud ahead is on screen.
		CHECK(engine::graph::VisiblePane(eye, Vector3{-0.7f, -1.0f, -1.0f}, first, second));
	}
}

TEST_CASE("a pane edge-on to the camera is still culled by what it reaches", "[graph][cull]") {
	// A rectangle in the plane of the view direction has no thickness on one
	// axis, and the box built from it is degenerate there. That is exact rather
	// than a case to guard: what matters is that the other two axes still bound
	// it, so a pane whose corners reach into the frustum is kept and one whose
	// corners do not is dropped.
	const glm::mat4 eye = LookingMatrix();

	// Lying in the XZ plane, stretching down the view axis. Zero thickness on Y.
	CHECK(
		engine::graph::VisiblePane(
			eye, Vector3{0.0f, 0.0f, -10.0f}, Vector3{2.0f, 0.0f, 0.0f}, Vector3{0.0f, 0.0f, 5.0f}
		)
	);

	// The same flat rectangle, moved a long way above the frustum.
	CHECK_FALSE(
		engine::graph::VisiblePane(
			eye, Vector3{0.0f, 400.0f, -10.0f}, Vector3{2.0f, 0.0f, 0.0f}, Vector3{0.0f, 0.0f, 5.0f}
		)
	);
}

TEST_CASE("the oblique clip drops what is behind its plane at any angle", "[graph][cull]") {
	// **`scene::ObliqueProjection` against the screen's own frustum**, which is
	// what the recursive portal pass skews and what `SurfaceProjection` no
	// longer holds a second copy of. The property that matters is the one
	// Lengyel's method is for: the near plane *becomes* the given plane, so a
	// point behind it leaves the clip volume however far off-axis it is.
	Camera lens;
	lens.NearPlane = 0.1f;
	lens.FarPlane = 100.0f;

	const CFrame at{Vector3::Zero};
	const glm::mat4 plain = engine::scene::ResolveCamera(at, lens, 16.0f / 9.0f).Projection;

	// A plane five metres down -Z, its normal pointing away from the camera.
	const Vector3 normal{0.0f, 0.0f, -1.0f};
	const float distance = normal.Dot(Vector3{0.0f, 0.0f, -5.0f});
	const glm::mat4 skewed = engine::scene::ObliqueProjection(plain, at, normal, distance);

	const auto depthOf = [](const glm::mat4 &projection, const Vector3 &point) {
		const glm::vec4 clip = projection * glm::vec4(point.X, point.Y, point.Z, 1.0f);
		return clip.z / clip.w;
	};

	// In front of the plane and inside the volume; behind it and outside, which
	// under `GLM_FORCE_DEPTH_ZERO_TO_ONE` means a negative depth.
	CHECK(depthOf(skewed, Vector3{0.0f, 0.0f, -6.0f}) > 0.0f);
	CHECK(depthOf(skewed, Vector3{0.0f, 0.0f, -4.0f}) < 0.0f);

	// Off to the side, where a near plane merely pushed out parallel to the
	// face would still have kept it. Two metres across at four metres deep is
	// well inside a sixteen-by-nine frustum.
	CHECK(depthOf(skewed, Vector3{2.0f, 1.0f, -4.0f}) < 0.0f);
	CHECK(depthOf(skewed, Vector3{2.0f, 1.0f, -6.0f}) > 0.0f);

	// A camera standing on the plane has no half to keep, so it gets its
	// frustum back rather than a matrix with no volume in it.
	const CFrame onIt{Vector3{0.0f, 0.0f, -5.0f}};
	CHECK(engine::scene::ObliqueProjection(plain, onIt, normal, distance) == plain);
}

TEST_CASE(
	"a box on its way is seen where it passes, and not where only parts of the way do", "[graph][cull]"
) {
	const Frustum frustum = Looking();
	const AABB aside = AABB::FromCentre({60.0f, 0.0f, -20.0f}, {1.0f, 1.0f, 1.0f});
	REQUIRE_FALSE(frustum.Intersects(aside));
	CHECK_FALSE(frustum.IntersectsAlong(aside, {}, 1000.0f));
	CHECK_FALSE(frustum.IntersectsAlong(aside, {1.0f, 0.0f, 0.0f}, 1000.0f));
	// It has to come far enough.
	CHECK(frustum.IntersectsAlong(aside, {-1.0f, 0.0f, 0.0f}, 60.0f));
	CHECK_FALSE(frustum.IntersectsAlong(aside, {-1.0f, 0.0f, 0.0f}, 20.0f));
	// It is under the picture before it is beside it no more: every plane lets it in
	// somewhere, and no place does.
	CHECK_FALSE(frustum.IntersectsAlong(aside, Vector3{-1.0f, -1.0f, 0.0f}.Unit(), 1000.0f));

	// The same as asking at one place after another.
	uint32_t seen = 0;
	for (int way = 0; way < 60; ++way) {
		const float turn = static_cast<float>(way) * 0.41f, lift = static_cast<float>(way % 7) * 0.3f - 0.9f;
		const Vector3 along = Vector3{std::cos(turn), lift, std::sin(turn)}.Unit();
		const Vector3 from{
			static_cast<float>(way % 11) * 12.0f - 60.0f, 8.0f, -5.0f * static_cast<float>(way % 9)
		};
		bool passes = false;
		for (int step = 0; step <= 4000 && !passes; ++step)
			passes = frustum.Intersects(
				AABB::FromCentre(from + along * (static_cast<float>(step) * 0.01f), {1.0f, 1.0f, 1.0f})
			);
		// A step may be over a corner that the way touches, never the other way round.
		if (passes)
			CHECK(frustum.IntersectsAlong(AABB::FromCentre(from, {1.0f, 1.0f, 1.0f}), along, 40.0f));
		else
			CHECK_FALSE(frustum.IntersectsAlong(AABB::FromCentre(from, {0.95f, 0.95f, 0.95f}), along, 40.0f));
		seen += passes ? 1 : 0;
	}
	CHECK(seen > 10);
	CHECK(seen < 50);
}
