// The rectangles and quads the passes work in.
//
// It checks the shadow atlas quadrant the far sun cascade draws into, and the
// quad a spatial canvas occupies, whose normal is not the cross product of its
// own axes.
//
// Headless. A quadrant is arithmetic and a quad is four corners; neither needs
// a device.

#include "resources/Primitives.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>

TEST_SUITE_ID("engine.render.primitives")

using Catch::Approx;
using engine::render::AtlasQuadrant;
using engine::render::BillboardQuad;
using engine::render::CanvasFacesViewer;
using engine::render::CanvasPixelsPerStud;
using engine::render::MayBeSeen;
using engine::render::ShrunkSignOpacity;
using engine::render::SpatialQuad;
using Vector2 = engine::core::Vector2;
using Vector3 = engine::core::Vector3;

namespace {
	constexpr uint32_t TILE = 1024;
	Vector3 Cross(const Vector3 &left, const Vector3 &right) {
		return Vector3{
			left.Y * right.Z - left.Z * right.Y,
			left.Z * right.X - left.X * right.Z,
			left.X * right.Y - left.Y * right.X,
		};
	}
}

// --- the cascade atlas ---------------------------------------------------

TEST_CASE("the far sun cascade fills its atlas and looks up the whole of it", "[render][primitives]") {
	const AtlasQuadrant cascade = engine::render::SunCascadeQuadrant(TILE);
	REQUIRE(cascade.X == Approx(0.0f));
	REQUIRE(cascade.Y == Approx(0.0f));
	REQUIRE(cascade.Width == Approx(2.0f * TILE));
	REQUIRE(cascade.Height == Approx(2.0f * TILE));
	REQUIRE(cascade.Window.x == Approx(1.0f));
	REQUIRE(cascade.Window.y == Approx(1.0f));
	REQUIRE(cascade.Window.z == Approx(0.0f));
	REQUIRE(cascade.Window.w == Approx(0.0f));

	// Two side by side share its width and not a texel.
	const AtlasQuadrant left = engine::render::SunCascadeQuadrant(TILE, 0, 2);
	const AtlasQuadrant right = engine::render::SunCascadeQuadrant(TILE, 1, 2);
	REQUIRE(left.X == Approx(0.0f));
	REQUIRE(right.X == Approx(left.Width));
	REQUIRE(right.Width == Approx(2.0f * TILE));
	REQUIRE(left.Window.x == Approx(0.5f));
	REQUIRE(right.Window.x == Approx(0.5f));
	REQUIRE(right.Window.y == Approx(1.0f));
	REQUIRE(right.Window.z == Approx(0.5f));
}

// --- the spatial canvas quad ---------------------------------------------

TEST_CASE("a canvas facing the eye is drawn and one facing away is not", "[render][primitives]") {
	const Vector3 normal{0.0f, 0.0f, 1.0f};

	REQUIRE(CanvasFacesViewer(normal, Vector3{0.0f, 0.0f, 4.0f}));
	REQUIRE_FALSE(CanvasFacesViewer(normal, Vector3{0.0f, 0.0f, -4.0f}));

	// Exactly edge-on is behind. A canvas with no area on screen is not worth a
	// draw, and answering "in front" here would put a zero-width quad through
	// the whole interface pipeline once a frame.
	REQUIRE_FALSE(CanvasFacesViewer(normal, Vector3{5.0f, 5.0f, 0.0f}));
}

TEST_CASE("a billboard quad is a flat rectangle centred on its anchor", "[render][primitives]") {
	const Vector3 anchor{3.0f, 4.0f, 5.0f};
	const SpatialQuad quad = BillboardQuad(
		anchor,
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{0.0f, 1.0f, 0.0f},
		Vector3{0.0f, 0.0f, 10.0f},
		Vector2{2.0f, 6.0f},
		Vector2{0.0f, 0.0f},
		100.0f,
		Vector3{0.0f, 0.0f, 1.0f}
	);

	const std::array<Vector3, 4> corners = quad.Corners();
	Vector3 middle{0.0f, 0.0f, 0.0f};
	for (const Vector3 &corner : corners) {
		middle = middle + corner;
	}
	middle = middle / 4.0f;
	REQUIRE(middle.X == Approx(anchor.X));
	REQUIRE(middle.Y == Approx(anchor.Y));
	REQUIRE(middle.Z == Approx(anchor.Z));

	// Two studs across and six down, which is what was asked for.
	REQUIRE((corners[1] - corners[0]).Magnitude() == Approx(2.0f));
	REQUIRE((corners[2] - corners[0]).Magnitude() == Approx(6.0f));

	// The top edge is above the bottom one. `AxisY` runs *down* the image
	// because a canvas is laid out in interface pixels, and getting that
	// backwards presents as every billboard in the world being upside down.
	REQUIRE(corners[0].Y > corners[2].Y);

	// **The fact `SpatialQuad::Normal` exists for.** A canvas is laid out
	// top-down, so `AxisX x AxisY` points away from the viewer, and a caller that
	// derived the normal from the axes would light every billboard from behind
	// and cull the ones it should draw.
	REQUIRE(quad.Normal.Z == Approx(1.0f));
	REQUIRE(Cross(quad.AxisX, quad.AxisY).Z < 0.0f);
	REQUIRE(quad.Normal.Dot(Cross(quad.AxisX, quad.AxisY)) < 0.0f);

	// A quad seen from the side is still flat.
	const SpatialQuad side = BillboardQuad(
		Vector3{1.0f, 2.0f, 3.0f},
		Vector3{0.0f, 0.0f, -1.0f},
		Vector3{0.0f, 1.0f, 0.0f},
		Vector3{-4.0f, 0.0f, 0.0f},
		Vector2{3.0f, 1.5f},
		Vector2{0.0f, 0.0f},
		100.0f,
		Vector3{1.0f, 0.0f, 0.0f}
	);
	const std::array<Vector3, 4> sideCorners = side.Corners();
	const Vector3 plane = Cross(sideCorners[1] - sideCorners[0], sideCorners[2] - sideCorners[0]).Unit();
	for (const Vector3 &corner : sideCorners) {
		REQUIRE(std::abs(plane.Dot(corner - sideCorners[0])) == Approx(0.0f).margin(1e-5));
	}

	// With the eye exactly on the anchor there is no direction to face, so the
	// caller's fallback is used rather than a zero normal, which
	// `CanvasFacesViewer` would read as "behind" and the shading as unlit.
	const SpatialQuad atEye = BillboardQuad(
		Vector3{7.0f, 7.0f, 7.0f},
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{0.0f, 1.0f, 0.0f},
		Vector3{0.0f, 0.0f, 0.0f},
		Vector2{1.0f, 1.0f},
		Vector2{0.0f, 0.0f},
		100.0f,
		Vector3{0.0f, -1.0f, 0.0f}
	);
	REQUIRE(atEye.Normal.Y == Approx(-1.0f));
}

// The pixel half of a billboard's size is a `UDim2` offset, so it is divided by
// however many canvas pixels a stud covers. A studs-only billboard must not
// move when that measurement changes, which is what says the two halves are
// genuinely independent.
TEST_CASE("only the pixel half of a billboard's size scales with the projection", "[render][primitives]") {
	const auto sized = [](float perStud) {
		return BillboardQuad(
			Vector3{0.0f, 0.0f, 0.0f},
			Vector3{1.0f, 0.0f, 0.0f},
			Vector3{0.0f, 1.0f, 0.0f},
			Vector3{0.0f, 0.0f, 6.0f},
			Vector2{4.0f, 4.0f},
			Vector2{200.0f, 0.0f},
			perStud,
			Vector3{0.0f, 0.0f, 1.0f}
		);
	};

	REQUIRE(sized(100.0f).AxisX.Magnitude() == Approx(6.0f));
	REQUIRE(sized(200.0f).AxisX.Magnitude() == Approx(5.0f));

	// The stud half is untouched by either.
	REQUIRE(sized(100.0f).AxisY.Magnitude() == Approx(4.0f));
	REQUIRE(sized(200.0f).AxisY.Magnitude() == Approx(4.0f));

	// **A pixels-per-stud of zero is the caller's ordinary state, not a
	// mistake.** A billboard exactly at the eye projects to nothing, and dividing
	// by what that measures would put an infinity into a vertex buffer.
	const SpatialQuad unmeasured = BillboardQuad(
		Vector3{0.0f, 0.0f, 0.0f},
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{0.0f, 1.0f, 0.0f},
		Vector3{0.0f, 0.0f, 1.0f},
		Vector2{1.0f, 1.0f},
		Vector2{10.0f, 10.0f},
		0.0f,
		Vector3{0.0f, 0.0f, 1.0f}
	);
	REQUIRE(std::isfinite(unmeasured.AxisX.Magnitude()));
	REQUIRE(std::isfinite(unmeasured.AxisY.Magnitude()));
	REQUIRE(std::isfinite(unmeasured.Origin.X));
}

TEST_CASE(
	"pixels per stud grows as a canvas comes closer and stays positive behind", "[render][primitives]"
) {
	const glm::mat4 projection = glm::perspective(1.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
	const glm::mat4 lookAt =
		glm::lookAt(glm::vec3{0.0f, 0.0f, 0.0f}, glm::vec3{0.0f, 0.0f, -1.0f}, glm::vec3{0.0f, 1.0f, 0.0f});
	const glm::mat4 viewProjection = projection * lookAt;
	const Vector3 up{0.0f, 1.0f, 0.0f};

	const float near = CanvasPixelsPerStud(viewProjection, Vector3{0.0f, 0.0f, -5.0f}, up, 1080.0f);
	const float far = CanvasPixelsPerStud(viewProjection, Vector3{0.0f, 0.0f, -50.0f}, up, 1080.0f);
	REQUIRE(near > far);
	REQUIRE(far > 0.0f);

	// Twice the canvas is twice the pixels for the same stud, which is the whole
	// reason this takes the canvas' height rather than the attachment's.
	const float taller = CanvasPixelsPerStud(viewProjection, Vector3{0.0f, 0.0f, -5.0f}, up, 2160.0f);
	REQUIRE(taller == Approx(near * 2.0f));

	// A point behind the eye projects with a negative w. Dividing by it unguarded
	// flips the sign of a height about to be divided into a size, and a negative
	// pixels-per-stud makes a billboard's pixel half grow the further away it gets.
	const float behind = CanvasPixelsPerStud(viewProjection, Vector3{0.0f, 0.0f, 20.0f}, up, 1080.0f);
	REQUIRE(behind > 0.0f);
	REQUIRE(std::isfinite(behind));
}

TEST_CASE("a flat piece is left out only when all of it is beyond one side", "[render][primitives]") {
	const glm::mat4 view = glm::perspective(1.0f, 1.0f, 0.1f, 1000.0f);
	const Vector3 across{2.0f, 0.0f, 0.0f}, down{0.0f, -2.0f, 0.0f};
	// Half the picture is about 5.5 metres wide ten metres off.
	CHECK(MayBeSeen(view, {-1.0f, 1.0f, -10.0f}, across, down));
	CHECK(MayBeSeen(view, {-7.0f, 1.0f, -10.0f}, across, down));
	CHECK_FALSE(MayBeSeen(view, {-9.0f, 1.0f, -10.0f}, across, down));
	CHECK_FALSE(MayBeSeen(view, {7.0f, 1.0f, -10.0f}, across, down));
	CHECK_FALSE(MayBeSeen(view, {-1.0f, 9.0f, -10.0f}, across, down));
	CHECK_FALSE(MayBeSeen(view, {-1.0f, -7.0f, -10.0f}, across, down));
	CHECK_FALSE(MayBeSeen(view, {-1.0f, 1.0f, 10.0f}, across, down));
	// One that goes past the eye or covers all of the picture has every corner out of it.
	CHECK(MayBeSeen(view, {-1.0f, -1.0f, -10.0f}, across, {0.0f, 0.0f, 20.0f}));
	CHECK(MayBeSeen(view, {-90.0f, 90.0f, -10.0f}, across * 90.0f, down * 90.0f));
	// A clip without end has corners that are no numbers.
	CHECK(MayBeSeen(view, {-1.0f, 1.0f, -10.0f}, across * INFINITY, down));
}

TEST_CASE("a sign that a ball shows too small to read fades away", "[render][primitives]") {
	// A name plate is laid out 32 pixels tall.
	CHECK(ShrunkSignOpacity(32.0f, 32.0f) == 1.0f);
	CHECK(ShrunkSignOpacity(16.0f, 32.0f) == 1.0f);
	CHECK(ShrunkSignOpacity(8.0f, 32.0f) == 0.0f);
	// No step on the way that would show as a blink.
	float last = 0.0f;
	for (float pixels = 8.0f; pixels <= 16.0f; pixels += 0.125f) {
		const float now = ShrunkSignOpacity(pixels, 32.0f);
		CHECK(now >= last);
		CHECK(now - last < 0.05f);
		last = now;
	}
	// A bar that is as thin as it was laid out stays, and so does a board that is still large.
	CHECK(ShrunkSignOpacity(6.0f, 6.0f) == 1.0f);
	CHECK(ShrunkSignOpacity(100.0f, 1000.0f) == 1.0f);
}
