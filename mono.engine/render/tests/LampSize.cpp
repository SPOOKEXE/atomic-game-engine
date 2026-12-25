// A lamp's highlight without a card: `highlight.glsl` is compiled here as C++ over GLM. Its size
// is held against the same lamp made of many points, and that of a crown against its leaves.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

TEST_SUITE_ID("engine.render.lampsize")

// GLSL makes a number a float where one is wanted, and GLM does not. Not in the unnamed
// namespace: the tests call a part of the text only, and there the rest is a warning.
namespace lamp_size_shader {
	using glm::dot;
	using glm::max;
	using glm::min;
	using glm::mix;
	using glm::normalize;
	using glm::sqrt;
	using glm::vec3;

	float max(float a, double b) {
		return std::max(a, float(b));
	}
	float max(double a, double b) {
		return float(std::max(a, b));
	}
	float clamp(double value, double low, double high) {
		return float(std::clamp(value, low, high));
	}
	float pow(float base, double power) {
		return std::pow(base, float(power));
	}
	vec3 operator-(double a, const vec3 &b) {
		return float(a) - b;
	}
	vec3 operator*(const vec3 &a, double b) {
		return a * float(b);
	}
#include "../../resources/shaders/highlight.glsl"
}

namespace {
	namespace shader = lamp_size_shader;
	using glm::vec3;

	constexpr float PI = std::numbers::pi_v<float>;
	const vec3 UP{0, 0, 1}, WHITE{1, 1, 1};

	// A direction `angle` from the surface's normal and `turn` round it.
	vec3 At(float angle, float turn = 0.0f) {
		return {std::sin(angle) * std::cos(turn), std::sin(angle) * std::sin(turn), std::cos(angle)};
	}

	// The highlight of a lamp a metre off on polished white metal.
	float Shine(const vec3 &view, const vec3 &toLight, float radius, float roughness) {
		return shader::LightFromLamp(
				   UP, view, toLight, 1.0f, radius, WHITE, WHITE, WHITE, roughness, 1.0f, 0.0f
		)
			.Shine.x;
	}

	// The same of a ball: points spread evenly over the disc it covers, each with its share.
	float BallShine(const vec3 &view, const vec3 &toLight, float radius, float roughness) {
		constexpr int POINTS = 1024;
		const vec3 across = glm::normalize(glm::cross(toLight, vec3{0, 1, 0}));
		const vec3 along = glm::cross(toLight, across);
		const float edge = std::sqrt(1.0f - radius * radius);
		float sum = 0.0f;
		for (int point = 0; point < POINTS; ++point) {
			const float height = 1.0f - (1.0f - edge) * (float(point) + 0.5f) / POINTS;
			const float out = std::sqrt(1.0f - height * height), turn = float(point) * 2.3999632f;
			sum += Shine(
				view,
				toLight * height + (across * std::cos(turn) + along * std::sin(turn)) * out,
				0.0f,
				roughness
			);
		}
		return sum / POINTS;
	}

	// What a round crown of flat leaves that point every way mirrors of a lamp, as a share of the
	// matte light the engine gives white leaves there.
	struct CrownShine {
		// Each leaf by its own direction, where the leaves before it let the lamp through.
		float Leaves = 0.0f;
		// By the crown's direction, as a ball and as leaves.
		float Ball = 0.0f, Rule = 0.0f;
	};

	// @param angle Between the ways to the eye and to the lamp.
	CrownShine ShineOfCrown(float angle) {
		constexpr int STEPS = 24, TURNS = 24;
		// How many leaves lie one behind the other over the crown's radius, and how rough they are.
		constexpr float DENSE = 3.0f, ROUGHNESS = 0.68f;
		const vec3 toLight = At(angle), base = WHITE * 0.02f;
		const auto lamp = [&](const vec3 &normal, float leaves) {
			return shader::LightFromLamp(
				normal, UP, toLight, 1.0f, 0.0f, WHITE, WHITE, base, ROUGHNESS, 0.0f, leaves
			);
		};
		// Of a leaf the eye sees as much as it is turned to it, on the side that faces it.
		float own = 0.0f, seen = 0.0f;
		for (int ring = 0; ring < 200; ++ring)
			for (int turn = 0; turn < 200; ++turn) {
				const float facing = (float(ring) + 0.5f) / 200.0f;
				own += facing *
					   lamp(At(std::acos(facing), 2.0f * PI * (float(turn) + 0.5f) / 200.0f), 0.0f).Shine.x;
				seen += facing;
			}
		own /= seen;
		// How far it is from a place in the crown to its edge.
		const auto out = [](const vec3 &place, const vec3 &way) {
			const float along = glm::dot(place, way);
			return std::sqrt(std::max(along * along + 1.0f - glm::dot(place, place), 0.0f)) - along;
		};
		CrownShine sum;
		float matte = 0.0f;
		for (int shell = 0; shell < STEPS; ++shell)
			for (int ring = 0; ring < 2 * STEPS; ++ring)
				for (int turn = 0; turn < TURNS; ++turn) {
					const float radius = (float(shell) + 0.5f) / STEPS;
					const float height = (float(ring) + 0.5f) / STEPS - 1.0f;
					const vec3 normal = At(std::acos(height), 2.0f * PI * (float(turn) + 0.5f) / TURNS);
					const vec3 place = normal * radius;
					const float shown = radius * radius * std::exp(-DENSE * out(place, UP));
					const auto ball = lamp(normal, 0.0f);
					matte += shown * ball.Matte.x;
					sum.Ball += shown * ball.Shine.x;
					sum.Rule += shown * lamp(normal, 1.0f).Shine.x;
					sum.Leaves += shown * std::exp(-DENSE * out(place, toLight)) * own;
				}
		return {sum.Leaves / matte, sum.Ball / matte, sum.Rule / matte};
	}

	// All the light a highlight sends out, summed over half vectors drawn from a lobe that is as
	// wide as the lamp's.
	template <typename Highlight>
	float Sent(const vec3 &toLight, float radius, float roughness, const Highlight &highlight, int steps) {
		const float squared = std::min(std::pow(roughness, 4.0f) + radius * radius, 1.0f);
		double sum = 0.0;
		for (int ring = 0; ring < steps; ++ring)
			for (int step = 0; step < steps; ++step) {
				const float share = (float(ring) + 0.5f) / float(steps);
				const float cosine = std::sqrt((1.0f - share) / (1.0f + (squared - 1.0f) * share));
				const vec3 half = At(std::acos(cosine), 2.0f * PI * (float(step) + 0.5f) / float(steps));
				const float slant = glm::dot(half, toLight);
				const vec3 view = half * (2.0f * slant) - toLight;
				if (slant <= 0.0f || view.z <= 0.0f) continue;
				const float spread = cosine * cosine * (squared - 1.0f) + 1.0f;
				const float density = squared * cosine / (PI * spread * spread * 4.0f * slant);
				sum += highlight(view) * view.z / density;
			}
		return float(sum / (PI * steps * steps));
	}
}

TEST_CASE("a big lamp shines as a ball of its size does", "[render][lamp]") {
	for (const float angle : {0.35f, 1.0f})
		for (const float roughness : {0.1f, 0.2f, 0.4f})
			for (const float radius : {0.01f, 0.03f, 0.1f}) {
				const vec3 toLight = At(angle), mirrored = At(angle, PI);
				INFO("lamp at " << angle << ", roughness " << roughness << ", radius " << radius);

				// Its light is as much as that of a point, only wider.
				const auto wide = [&](const vec3 &view) { return Shine(view, toLight, radius, roughness); };
				const auto point = [&](const vec3 &view) { return Shine(view, toLight, 0.0f, roughness); };
				CHECK(
					std::abs(
						Sent(toLight, radius, roughness, wide, 300) /
							Sent(toLight, radius, roughness, point, 300) -
						1.0f
					) < 0.03f
				);
				CHECK(
					std::abs(wide(mirrored) / BallShine(mirrored, toLight, radius, roughness) - 1.0f) < 0.08f
				);

				// No view finds it brighter than the ball itself: its light over the disc it covers.
				float most = 0.0f;
				for (int step = 1; step < 1000; ++step)
					most = std::max(most, wide(At(0.5f * PI * float(step) / 1000.0f, PI)));
				CHECK(most <= 1.0f / (radius * radius));
			}
}

TEST_CASE("a lamp low over a surface is no brighter in it than it is", "[render][lamp]") {
	for (const float angle : {1.0f, 1.4f, 1.5f})
		for (const float roughness : {0.045f, 0.1f, 0.3f})
			for (const float radius : {0.03f, 0.1f, 0.25f, 0.5f})
				for (int step = 1; step < 1000; ++step) {
					const vec3 view = At(0.5f * PI * float(step) / 1000.0f, PI);
					const float shine = Shine(view, At(angle), radius, roughness);
					if (shine <= 1.0f / (radius * radius)) continue;
					INFO("lamp at " << angle << ", roughness " << roughness << ", radius " << radius);
					FAIL_CHECK("shine " << shine << " at step " << step);
					break;
				}
}

TEST_CASE("the size of a lamp shows on smooth things alone", "[render][lamp]") {
	const vec3 toLight = At(1.0f), mirrored = At(1.0f, PI);
	// Polished: a bulb of three centimetres, a metre off, shows itself and not a spark.
	CHECK(Shine(mirrored, toLight, 0.0f, 0.045f) > 50000.0f);
	CHECK(Shine(mirrored, toLight, 0.03f, 0.045f) < 1.0f / (0.03f * 0.03f));
	for (const float roughness : {0.5f, 0.7f, 1.0f})
		for (int step = 1; step < 90; ++step) {
			const vec3 view = At(0.5f * PI * float(step) / 90.0f, PI);
			INFO("roughness " << roughness << ", step " << step);
			CHECK(
				std::abs(
					Shine(view, toLight, 0.03f, roughness) / Shine(view, toLight, 0.0f, roughness) - 1.0f
				) < 0.01f
			);
		}
	// In the middle of its own lamp a surface still gets a number.
	CHECK(
		std::isfinite(
			shader::LightFromLamp(UP, UP, UP, 0.0f, 0.03f, WHITE, WHITE, WHITE, 0.045f, 1.0f, 0.0f).Shine.x
		)
	);
	CHECK(
		std::isfinite(
			shader::LightFromLamp(UP, UP, UP, 0.0f, 0.0f, WHITE, WHITE, WHITE, 0.045f, 1.0f, 0.0f).Shine.x
		)
	);
}

// Leaves carry their crown's normal, so by that alone a crown before a lamp has the glare of one
// smooth ball.
TEST_CASE("a crown before a lamp shines as its leaves do and not as a ball", "[render][lamp][foliage]") {
	// The lamp half behind the crown, beside it and beside the eye.
	for (const float angle : {2.3f, 1.6f, 0.5f}) {
		const CrownShine crown = ShineOfCrown(angle);
		INFO(
			"lamp at " << angle << " from the eye, shine to matte light: leaves " << crown.Leaves << ", rule "
					   << crown.Rule << ", ball " << crown.Ball
		);
		// The leaves' own shade is not in the matte light nor in the rule, so they differ by it.
		CHECK(crown.Rule < 2.5f * crown.Leaves);
		CHECK(crown.Rule > 0.3f * crown.Leaves);
	}
	// Straight behind it only a thin rim is lit and seen, where the rule's soft edge counts most.
	const CrownShine behind = ShineOfCrown(2.9f);
	INFO("lamp behind: leaves " << behind.Leaves << ", rule " << behind.Rule << ", ball " << behind.Ball);
	CHECK(behind.Rule < 6.0f * behind.Leaves);
	// The case has a fault to find: by the crown's direction alone it is far too bright.
	CHECK(ShineOfCrown(2.3f).Ball > 5.0f * ShineOfCrown(2.3f).Leaves);
	CHECK(behind.Ball > 50.0f * behind.Leaves);
}
