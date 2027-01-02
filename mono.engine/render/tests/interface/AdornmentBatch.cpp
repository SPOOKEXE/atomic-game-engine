// The rows an adornment pass uploads, and the quad `adornment.vert` makes of
// one line. The quad is the shader's own arithmetic: `adornment.glsl` is also
// C++ over GLM, so this compiles the file the device runs.

#include "interface/AdornmentBatch.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.render.adornmentbatch")
TEST_DEPENDS("engine.render.adornmentgeometry")

using Catch::Approx;
using engine::core::Vector3;
using engine::render::AdornmentFace;
using engine::render::AdornmentLine;
using engine::render::AdornmentRecord;
using engine::render::MAX_ADORNMENT_RECORDS;
using engine::render::PackAdornments;

namespace {
	using glm::cross;
	using glm::length;
	using glm::max;
	using glm::vec3;
#include "../../../resources/shaders/adornment.glsl"

	AdornmentLine Line(float x, bool alwaysOnTop) {
		AdornmentLine line;
		line.From = {x, 0.0f, 0.0f};
		line.To = {x, 1.0f, 0.0f};
		line.Thickness = 0.25f;
		line.AlwaysOnTop = alwaysOnTop;
		return line;
	}

	AdornmentFace Face(float x, bool alwaysOnTop) {
		AdornmentFace face;
		face.Corners[0] = {x, 0.0f, 0.0f};
		face.Corners[1] = {x, 1.0f, 0.0f};
		face.Corners[2] = {x, 1.0f, 1.0f};
		face.Corners[3] = {x, 0.0f, 1.0f};
		face.AlwaysOnTop = alwaysOnTop;
		return face;
	}
}

TEST_CASE("rows are ordered by depth mode, then faces under lines", "[render][adornment]") {
	std::vector<AdornmentLine> lines{Line(1, true), Line(2, false), Line(3, true), Line(4, false)};
	lines[1].Colour = {1.0f, 0.0f, 2.0f};
	lines[1].Transparency = 0.5f;
	// Neither of these can show, so neither costs a row.
	lines.push_back(Line(5, false));
	lines.back().Transparency = 1.0f;
	lines.push_back(Line(6, false));
	lines.back().To = lines.back().From;
	const std::vector<AdornmentFace> faces{Face(7, true), Face(8, false)};
	const std::vector<AdornmentFace> hosted{Face(9, false), Face(10, true)};

	std::vector<AdornmentRecord> records;
	CHECK(PackAdornments(lines, faces, hosted, records) == 0);
	std::vector<float> order;
	for (const AdornmentRecord &record : records)
		order.push_back(record.A.X);
	CHECK(order == std::vector<float>{8, 9, 2, 4, 7, 10, 1, 3});

	CHECK(records[0].Thickness == AdornmentRecord::FACE);
	CHECK(records[0].AlwaysOnTop == 0);
	CHECK(records[0].C == Vector3{8.0f, 1.0f, 1.0f});
	CHECK(records[0].D == Vector3{8.0f, 0.0f, 1.0f});
	CHECK(records[2].Thickness == 0.25f);
	CHECK(records[2].B == Vector3{2.0f, 1.0f, 0.0f});
	// Alpha 128, blue clamped to 255, green 0, red 255.
	CHECK(records[2].Colour == 0x80FF00FFu);
	CHECK(records[4].AlwaysOnTop == 1);

	// The cap drops the tail and says how much.
	lines.assign(MAX_ADORNMENT_RECORDS + 3, Line(1, true));
	CHECK(PackAdornments(lines, {}, {}, records) == 3);
	CHECK(records.size() == MAX_ADORNMENT_RECORDS);
	CHECK(PackAdornments({}, {}, {}, records) == 0);
	CHECK(records.empty());
}

TEST_CASE("a line becomes a quad that faces the eye", "[render][adornment]") {
	// An eye at the origin looking down -Z, so an end's depth is its -Z.
	const vec3 eye{0.0f};
	const float pixel = 0.01f;
	const auto corners = [&](vec3 from, vec3 to, float thickness) {
		std::vector<AdornmentCorner> made;
		for (const float along : {0.0f, 1.0f})
			for (const float side : {-1.0f, 1.0f})
				made.push_back(AdornmentLineCorner(
					from, to, thickness, eye, along < 0.5f ? -from.z : -to.z, pixel, along, side
				));
		return made;
	};

	// A vertical line two studs away widens along X only, centred on itself, and
	// its quad reaches half a pixel past the edge.
	const auto upright = corners({1.0f, -1.0f, -2.0f}, {1.0f, 1.0f, -2.0f}, 0.4f);
	for (size_t index = 0; index < upright.size(); index++) {
		CHECK(upright[index].HalfWidth == Approx(0.2f));
		CHECK(std::abs(upright[index].Across) == Approx(0.2f + 0.01f));
		CHECK(upright[index].World.y == Approx(index < 2 ? -1.0f : 1.0f));
		// Perpendicular to the line and to the way the eye sees it.
		const vec3 end{1.0f, index < 2 ? -1.0f : 1.0f, -2.0f};
		const vec3 offset = upright[index].World - end;
		CHECK(glm::length(offset) == Approx(std::abs(upright[index].Across)));
		CHECK(glm::dot(offset, eye - end) == Approx(0.0f).margin(1e-5));
	}
	// Both ends widen the same way, so the quad is flat rather than a bow tie.
	CHECK(glm::dot(upright[0].World - upright[1].World, upright[2].World - upright[3].World) > 0.0f);

	// A far line narrower than a pixel is held at one pixel of its own depth.
	const auto far = corners({-5.0f, 0.0f, -100.0f}, {5.0f, 0.0f, -200.0f}, 0.05f);
	CHECK(far[0].HalfWidth == Approx(0.5f));
	CHECK(far[2].HalfWidth == Approx(1.0f));
	CHECK(std::abs(far[0].Across) == Approx(1.0f));

	// Straight at the eye there is no sideways, and no division by zero.
	for (const AdornmentCorner &corner : corners({0.0f, 0.0f, -2.0f}, {0.0f, 0.0f, -4.0f}, 0.4f)) {
		CHECK(corner.World.x == 0.0f);
		CHECK(corner.World.y == 0.0f);
	}

	// An end behind the eye keeps its width in studs.
	const auto behind = corners({1.0f, 0.0f, 3.0f}, {1.0f, 0.0f, -3.0f}, 0.4f);
	CHECK(behind[0].HalfWidth == Approx(0.2f));
	CHECK(std::isfinite(behind[0].World.y));
}
