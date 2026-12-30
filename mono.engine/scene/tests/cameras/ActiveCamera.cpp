#include <engine/core/Bytes.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

TEST_SUITE_ID("engine.scene.activecamera")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::scene::Camera;
using engine::scene::CameraMatrices;
using engine::scene::ResolveCamera;

TEST_CASE("a camera at the origin looks down negative Z", "[scene][activecamera]") {
	// The engine is right-handed, Y-up, -Z forward. A view matrix that had the
	// sign backwards would put everything behind the camera, which reads as a
	// culling bug.
	const CameraMatrices matrices = ResolveCamera(CFrame(), Camera{}, 16.0f / 9.0f);

	const glm::vec4 ahead = matrices.View * glm::vec4(0.0f, 0.0f, -5.0f, 1.0f);
	CHECK(ahead.z == Approx(-5.0f));
}

TEST_CASE("the view is the inverse of the camera's frame", "[scene][activecamera]") {
	// A camera ten metres up sees the origin ten metres below it, which is the
	// inverse and not the frame. Getting this backwards moves the world with
	// the camera instead of past it.
	const CFrame frame(Vector3(0.0f, 10.0f, 0.0f));
	const CameraMatrices matrices = ResolveCamera(frame, Camera{}, 1.0f);

	const glm::vec4 origin = matrices.View * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
	CHECK(origin.y == Approx(-10.0f));
	CHECK(origin.x == Approx(0.0f));
}

TEST_CASE("the product is projection times view, in that order", "[scene][activecamera]") {
	// Cached so that three passes cannot disagree about it. Cached wrongly, it
	// is a transform nobody can reproduce from the two matrices beside it.
	const CFrame frame(Vector3(3.0f, 1.0f, -4.0f));
	const CameraMatrices matrices = ResolveCamera(frame, Camera{}, 4.0f / 3.0f);

	const glm::mat4 expected = matrices.Projection * matrices.View;
	for (int column = 0; column < 4; column++) {
		for (int row = 0; row < 4; row++) {
			CHECK(matrices.ViewProjection[column][row] == Approx(expected[column][row]));
		}
	}
}

TEST_CASE(
	"a camera far from the origin keeps its near plane whichever way it looks", "[scene][activecamera]"
) {
	std::mt19937 random(5);
	const auto part = [&] { return float(double(random()) / double(std::mt19937::max()) * 2.0 - 1.0); };
	Camera lens;
	lens.NearPlane = 0.1f, lens.FarPlane = 20'000'000.0f;
	for (const float away : {0.0f, 1'000.0f, 90'000.0f, 700'000.0f, 3'000'000.0f, 12'000'000.0f}) {
		INFO("an eye " << away << " m out");
		double worst = 0.0;
		float nearest = 1.0e30f, furthest = 0.0f;
		for (int look = 0; look < 2'000; ++look) {
			const Vector3 eye = Vector3{part(), part(), part() + 1.5f}.Unit() * away;
			const CFrame frame = CFrame::LookAt(eye, eye + Vector3{part(), part(), part()}.Unit());
			const CameraMatrices matrices = ResolveCamera(frame, lens, 16.0f / 9.0f);
			// Depth as the renderer stores it, and back by the same matrix, in doubles.
			glm::dmat4 turned(matrices.ViewProjection);
			for (int column = 0; column < 4; ++column)
				turned[column][2] = turned[column][3] - turned[column][2];
			const glm::dmat4 round = glm::translate(turned, glm::dvec3(eye.X, eye.Y, eye.Z));
			const float plane = -matrices.Projection[3][2];
			nearest = std::min(nearest, plane), furthest = std::max(furthest, plane);
			const Vector3 ahead = frame.LookVector();
			for (const double metres : {5.0, 40'000.0, 6'000'000.0}) {
				const glm::dvec4 clip =
					round * glm::dvec4(glm::dvec3(ahead.X, ahead.Y, ahead.Z) * metres, 1.0);
				// What only the lens's own near plane says of the distance.
				const double depth = clip.z / clip.w;
				const double far = 1.0 + double(matrices.Projection[2][2]);
				worst = std::max(worst, std::abs(double(plane) / (depth - far) / metres - 1.0));
			}
		}
		CHECK(nearest == furthest);
		CHECK(nearest >= lens.NearPlane);
		CHECK(furthest <= std::max(0.11f, away * 0x1p-22f));
		// Near the origin a far plane costs what is far off some of this, as it did before.
		if (away >= 90'000.0f) CHECK(worst < 0.51);
	}
}

TEST_CASE("widening the window widens the field and stretches nothing", "[scene][activecamera]") {
	// **The invariant behind "the viewport image is stretched", pinned so that
	// the next report of it has something to fail.** Both of the v0.19 reports
	// - the studio's viewport and a tiled checker floor while the camera flies -
	// reduce to one question: does a wider window change how tall a thing is?
	// It was answered in pixels twice, from captures at two window shapes and
	// from a moving camera against a stopped one, and both times the answer was
	// no. A measurement taken once is a story; this is the arithmetic those
	// pixels came out of, checked every run.
	//
	// `glm::perspective` keeps the *vertical* field and widens horizontally,
	// which is the convention every engine with a `FieldOfView` property uses,
	// and each case below is one consequence of that sentence.
	const Camera lens;
	const float half = lens.FieldOfViewRadians * 0.5f;

	// Five, spanning square to twice as wide as a cinema screen, because a
	// stretch that only shows at one shape is exactly what a single ratio would
	// miss.
	const float ratios[] = {1.0f, 4.0f / 3.0f, 16.0f / 9.0f, 21.0f / 9.0f, 4.0f};

	for (const float aspect : ratios) {
		INFO("aspect " << aspect);
		const CameraMatrices matrices = ResolveCamera(CFrame(), lens, aspect);

		// A point on the axis is the centre of the picture whatever the shape.
		const glm::vec4 ahead = matrices.ViewProjection * glm::vec4(0.0f, 0.0f, -10.0f, 1.0f);
		CHECK((ahead.x / ahead.w) == Approx(0.0f).margin(1e-5));
		CHECK((ahead.y / ahead.w) == Approx(0.0f).margin(1e-5));

		// **The vertical field does not move.** A point at the top edge of it,
		// ten metres out, lands on the top edge of the picture - at every
		// aspect. This is the case that fails if a projection ever divides by
		// the aspect on the wrong axis, and it is the one a person reads as
		// "the picture is squashed".
		const float top = std::tan(half) * 10.0f;
		const glm::vec4 high = matrices.ViewProjection * glm::vec4(0.0f, top, -10.0f, 1.0f);
		CHECK((high.y / high.w) == Approx(1.0f).epsilon(1e-4));

		// **And the horizontal field widens by exactly the aspect.** A point at
		// `tan(fovY/2) * aspect * distance` is on the side edge, which is what
		// "wider window, more world" means arithmetically.
		const float side = std::tan(half) * aspect * 10.0f;
		const glm::vec4 wide = matrices.ViewProjection * glm::vec4(side, 0.0f, -10.0f, 1.0f);
		CHECK((wide.x / wide.w) == Approx(1.0f).epsilon(1e-4));

		// A square in the world stays square on screen: the same offset up and
		// across projects to NDC coordinates whose ratio is the aspect, which is
		// the pixel-space statement that nothing is stretched. In pixels the two
		// are equal, because the NDC axes are divided by different pixel counts
		// in exactly that ratio.
		const glm::vec4 corner = matrices.ViewProjection * glm::vec4(1.0f, 1.0f, -10.0f, 1.0f);
		const float acrossNdc = corner.x / corner.w;
		const float upNdc = corner.y / corner.w;
		CHECK((upNdc / acrossNdc) == Approx(aspect).epsilon(1e-4));
	}
}

TEST_CASE("the picture is a function of the pose and the shape and nothing else", "[scene][activecamera]") {
	// **The other half of the same report: "when you fly the camera around".**
	// A projection is a function of where the camera is and what shape the
	// window is, so a camera that arrived by moving must produce the same
	// matrices as one that was placed there - there is no third input for a
	// history to hide in. Measured once, from a scene that swept a full turn
	// over eight ticks against one placed at the final yaw, which came out
	// byte-identical; this is that with the renderer taken out of it.
	const Camera lens;
	const CFrame pose(Vector3(3.0f, 8.0f, -12.0f));

	const CameraMatrices placed = ResolveCamera(pose, lens, 16.0f / 9.0f);

	// The same pose reached after resolving somewhere else first. If anything
	// were cached across calls - a frustum, a last aspect, a previous frame -
	// this is where it would show.
	(void)ResolveCamera(CFrame(Vector3(-40.0f, 2.0f, 60.0f)), lens, 1.0f);
	(void)ResolveCamera(CFrame(Vector3(0.0f, 0.0f, 0.0f)), lens, 4.0f);
	const CameraMatrices arrived = ResolveCamera(pose, lens, 16.0f / 9.0f);

	for (int column = 0; column < 4; column++) {
		for (int row = 0; row < 4; row++) {
			CHECK(arrived.ViewProjection[column][row] == Approx(placed.ViewProjection[column][row]));
		}
	}
}

TEST_CASE("a zero aspect ratio yields identity rather than infinities", "[scene][activecamera]") {
	// A minimised window reports zero height every frame it is minimised. A
	// projection built from it is full of infinities, and those spread into
	// every culled bound before anybody notices where they came from.
	const CameraMatrices matrices = ResolveCamera(CFrame(), Camera{}, 0.0f);

	CHECK(matrices.Projection == glm::mat4(1.0f));
	CHECK(matrices.View == glm::mat4(1.0f));
	CHECK(matrices.ViewProjection == glm::mat4(1.0f));
}

namespace {
	// Where a world point lands on the image, and how deep.
	glm::vec3 Seen(const CameraMatrices &matrices, const Vector3 &point) {
		const glm::vec4 clip = matrices.ViewProjection * glm::vec4(point.X, point.Y, point.Z, 1.0f);
		return glm::vec3(clip) / clip.w;
	}
}

TEST_CASE("a camera without a vanishing point keeps sizes and slants depth", "[scene][activecamera]") {
	using engine::core::Ray;
	using engine::core::Vector2;
	using engine::scene::CameraProjection;
	using engine::scene::CameraRay;
	using engine::scene::Viewer;
	using engine::scene::ViewerOf;

	Camera lens;
	lens.NearPlane = 0.5f;
	lens.FarPlane = 200.0f;
	lens.OrthographicSize = 10.0f;
	const float aspect = 16.0f / 9.0f;

	// Orthographic: five metres up is the top edge at any distance, and depth is even.
	lens.Projection = CameraProjection::Orthographic;
	const CameraMatrices flat = ResolveCamera(CFrame(), lens, aspect);
	for (const float ahead : {1.0f, 30.0f, 150.0f}) {
		INFO("ahead " << ahead);
		CHECK(Seen(flat, {0.0f, 5.0f, -ahead}).y == Approx(1.0f));
		CHECK(Seen(flat, {5.0f * aspect, 0.0f, -ahead}).x == Approx(1.0f));
		CHECK(Seen(flat, {0.0f, 0.0f, -ahead}).z == Approx((ahead - 0.5f) / 199.5f));
	}

	// Oblique: nothing leans at `ObliqueDistance`, and each metre behind it is drawn
	// `ObliqueDepth` metres along the angle. Depth is the same as without the slant.
	lens.Projection = CameraProjection::Oblique;
	lens.ObliqueAngleRadians = 0.5235988f; // 30 degrees
	lens.ObliqueDepth = 0.5f;
	lens.ObliqueDistance = 20.0f;
	const CameraMatrices leaning = ResolveCamera(CFrame(), lens, aspect);
	CHECK(Seen(leaning, {1.0f, 2.0f, -20.0f}).x == Approx(1.0f / (5.0f * aspect)));
	CHECK(Seen(leaning, {1.0f, 2.0f, -20.0f}).y == Approx(2.0f / 5.0f));
	const glm::vec3 behind = Seen(leaning, {0.0f, 0.0f, -24.0f});
	CHECK(behind.x * 5.0f * aspect == Approx(2.0f * std::cos(lens.ObliqueAngleRadians)));
	CHECK(behind.y * 5.0f == Approx(2.0f * std::sin(lens.ObliqueAngleRadians)));
	CHECK(behind.z == Approx(Seen(flat, {0.0f, 0.0f, -24.0f}).z));

	// No height is no picture, as a zero aspect is.
	lens.OrthographicSize = 0.0f;
	CHECK(ResolveCamera(CFrame(), lens, aspect).ViewProjection == glm::mat4(1.0f));
	CHECK_FALSE(engine::scene::ValidLens(lens));
	lens.OrthographicSize = 10.0f;

	// The ray through a point of the image meets only what is drawn there, and the
	// viewer looks along the ray through the middle, for every projection and pose.
	const CFrame pose = CFrame(Vector3(3.0f, 8.0f, -12.0f)) * CFrame::Angles(-0.4f, 1.1f, 0.2f);
	for (const auto projection :
		 {CameraProjection::Perspective, CameraProjection::Orthographic, CameraProjection::Oblique}) {
		INFO("projection " << static_cast<int>(projection));
		lens.Projection = projection;
		CHECK(engine::scene::ValidLens(lens));
		const CameraMatrices seen = ResolveCamera(pose, lens, aspect);
		for (const Vector2 point : {Vector2{0.0f, 0.0f}, Vector2{-0.8f, 0.6f}, Vector2{1.0f, -1.0f}}) {
			const Ray ray = CameraRay(pose, lens, aspect, point);
			CHECK(ray.Direction.Magnitude() == Approx(1.0f));
			for (const float along : {2.0f, 25.0f, 90.0f}) {
				const glm::vec3 at = Seen(seen, ray.Origin + ray.Direction * along);
				CHECK(at.x == Approx(point.X).margin(2e-4));
				CHECK(at.y == Approx(point.Y).margin(2e-4));
			}
		}

		const Viewer viewer = ViewerOf(pose, lens);
		const Viewer same = ViewerOf(pose, seen.Projection);
		CHECK((viewer.Position - same.Position).Magnitude() < 0.05f);
		CHECK(viewer.Zoom == Approx(same.Zoom));
		const Ray middle = CameraRay(pose, lens, aspect, {});
		if (projection == CameraProjection::Perspective) {
			CHECK(viewer.Position == pose.Position);
			CHECK(viewer.Back == 0.0f);
			CHECK(viewer.Zoom == Approx(1.0f / std::tan(lens.FieldOfViewRadians * 0.5f)));
			// Authored distances are the plain ones, to the bit.
			CHECK(viewer.Afar().Position == viewer.Position);
			CHECK(viewer.Afar().DistanceScale() == 1.0f);
			CHECK(viewer.Afar().Zoom == viewer.Zoom);
		} else {
			CHECK(viewer.Back == Approx(5000.0f));
			CHECK((viewer.Position + middle.Direction * viewer.Back - middle.Origin).Magnitude() < 0.01f);
			// A metre at the camera covers a tenth of the picture seen from there too.
			CHECK(viewer.Zoom / viewer.Back == Approx(2.0f / lens.OrthographicSize));
			// Everything in the picture is seen along nearly the same direction.
			const Ray corner = CameraRay(pose, lens, aspect, {1.0f, 1.0f});
			const Vector3 from = (corner.Origin + corner.Direction * 50.0f - viewer.Position).Unit();
			CHECK((from - middle.Direction).Magnitude() < 0.003f);
			// An authored distance is one number, wherever the camera and the thing are,
			// and a metre keeps its size there.
			for (const float stand : {0.0f, 50.0f, 2000.0f, 90000.0f}) {
				CFrame moved = pose;
				moved.Position = moved.Position - middle.Direction * stand;
				const Viewer afar = ViewerOf(moved, lens).Afar();
				for (const Vector3 at : {Vector3{}, Vector3{400.0f, -90.0f, 7000.0f}}) {
					const float away = (at - afar.Position).Magnitude();
					CHECK(away * afar.DistanceScale() == Approx(7.14074f).epsilon(1e-5));
					CHECK(afar.Zoom / away == Approx(2.0f / lens.OrthographicSize));
				}
			}
		}

		// A near plane skewed onto a wall cuts there and moves nothing sideways.
		const Vector3 wall = pose.PointToWorldSpace({0.0f, 0.0f, -10.0f});
		const Vector3 normal = pose.VectorToWorldSpace(Vector3{0.3f, 0.1f, -1.0f}.Unit());
		const glm::mat4 skewed =
			engine::scene::ObliqueProjection(seen.Projection, pose, normal, normal.Dot(wall));
		const CameraMatrices cut = engine::scene::ResolveSurfaceCamera(pose, skewed);
		CHECK(Seen(cut, wall).z == Approx(0.0f).margin(1e-4));
		CHECK(Seen(cut, wall + normal * 0.5f).z > 0.0f);
		CHECK(Seen(cut, wall - normal * 0.5f).z < 0.0f);
		const Vector3 beyond = pose.PointToWorldSpace({2.0f, 1.0f, -40.0f});
		CHECK(Seen(cut, beyond).x == Approx(Seen(seen, beyond).x).margin(1e-4));
		CHECK(Seen(cut, beyond).y == Approx(Seen(seen, beyond).y).margin(1e-4));
	}

	// A lens of 70 degrees is the one detail distances are written for.
	Camera usual;
	usual.FieldOfViewRadians = 1.2217305f;
	CHECK(ViewerOf(pose, usual).DetailScale() == Approx(1.0f).epsilon(1e-4));
	lens.Projection = CameraProjection::Orthographic;
	const Viewer far = ViewerOf(pose, lens);
	// A picture ten metres high shows a thing as large as that lens does 7.1 metres away.
	CHECK(far.Back * far.DetailScale() == Approx(5.0f / 0.7002075f).epsilon(1e-3));

	// Snapped, a point of the world lies as far from the pixels as every other does,
	// the picture moves by half a pixel at most, and never towards what it looks at.
	constexpr uint32_t HEIGHT = 90;
	const float pixel = lens.OrthographicSize / HEIGHT;
	const auto pixels = [&](const CFrame &at) {
		const glm::vec3 seen = Seen(ResolveCamera(at, lens, aspect), {});
		return glm::vec2(seen.x * aspect, seen.y) * (HEIGHT * 0.5f);
	};
	for (const auto projection : {CameraProjection::Orthographic, CameraProjection::Oblique}) {
		lens.Projection = projection;
		const glm::vec2 whole = pixels(engine::scene::SnapToPixels(pose, lens, HEIGHT));
		for (const Vector3 step : {Vector3{0.0137f, 0.0f, 0.0f}, Vector3{0.31f, -0.077f, 1.9f}}) {
			CFrame moved = pose;
			moved.Position = moved.Position + step;
			const CFrame snapped = engine::scene::SnapToPixels(moved, lens, HEIGHT);
			const Vector3 by = snapped.Position - moved.Position;
			CHECK(by.Magnitude() <= pixel * 0.7072f);
			CHECK(by.Dot(pose.LookVector()) == Approx(0.0f).margin(1e-5));
			const glm::vec2 off = pixels(snapped) - whole;
			CHECK(off.x == Approx(std::round(off.x)).margin(2e-3));
			CHECK(off.y == Approx(std::round(off.y)).margin(2e-3));
		}
	}
	CHECK(engine::scene::SnapToPixels(pose, usual, HEIGHT).Position == pose.Position);
	CHECK(engine::scene::SnapToPixels(pose, lens, 0).Position == pose.Position);
	lens.Projection = CameraProjection::Orthographic;

	// What draws the same view: every field but the way the pose is driven.
	Camera other = lens;
	other.Type = engine::scene::CameraType::Scriptable;
	CHECK(engine::scene::SameLens(lens, other));
	for (auto change :
		 {+[](Camera &c) { c.Projection = CameraProjection::Oblique; },
		  +[](Camera &c) { c.OrthographicSize += 1.0f; },
		  +[](Camera &c) { c.ObliqueDepth += 0.1f; },
		  +[](Camera &c) { c.ObliqueDistance += 1.0f; },
		  +[](Camera &c) { c.ObliqueAngleRadians += 0.1f; },
		  +[](Camera &c) { c.ShowTags = 1; },
		  +[](Camera &c) { c.HideTags = 1; },
		  +[](Camera &c) { c.FieldOfViewRadians += 0.1f; },
		  +[](Camera &c) { c.ImageWidth += 1; }}) {
		other = lens;
		change(other);
		CHECK_FALSE(engine::scene::SameLens(lens, other));
	}
}

TEST_CASE("a lens or pose that is not a number shows nothing", "[scene][activecamera][hostile]") {
	using engine::scene::CameraProjection;
	engine::scene::RegisterSceneClasses();
	const auto &type =
		engine::ecs::Components::Describe(engine::ecs::Components::Find(engine::core::Name("scene.Camera")));
	constexpr float INFINITE = std::numeric_limits<float>::infinity();
	const auto finite = [](const glm::mat4 &matrix) {
		for (int column = 0; column < 4; ++column)
			for (int row = 0; row < 4; ++row)
				if (!std::isfinite(matrix[column][row])) return false;
		return true;
	};
	for (const float value : {std::numeric_limits<float>::quiet_NaN(), INFINITE, -INFINITE, 1.0e38f, 0.0f})
		for (const auto projection :
			 {CameraProjection::Perspective, CameraProjection::Orthographic, CameraProjection::Oblique})
			for (float Camera::*member :
				 {&Camera::FieldOfViewRadians,
				  &Camera::NearPlane,
				  &Camera::FarPlane,
				  &Camera::OrthographicSize,
				  &Camera::ObliqueAngleRadians,
				  &Camera::ObliqueDepth,
				  &Camera::ObliqueDistance}) {
				INFO("given " << value << " in projection " << static_cast<int>(projection));
				Camera lens;
				lens.Projection = projection;
				lens.*member = value;
				// A script may set these, so the matrices are guarded as well as the bytes.
				const CameraMatrices seen = ResolveCamera(CFrame(), lens, 1.5f);
				CHECK((finite(seen.ViewProjection) && finite(seen.Projection) && finite(seen.View)));

				engine::core::ByteWriter bytes;
				type.Write(bytes, &lens, 1);
				engine::core::ByteReader reader(bytes.Bytes());
				Camera back;
				type.Read(reader, &back, 1);
				REQUIRE_FALSE(reader.Failed());
				CHECK(std::isfinite(back.*member));
				if (std::isfinite(value) && member == &Camera::NearPlane) CHECK(back.NearPlane == value);
			}
	const CFrame lost(Vector3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f));
	CHECK(ResolveCamera(lost, Camera{}, 1.5f).View == glm::mat4(1.0f));
}
