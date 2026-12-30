#pragma once

#include <SDL3/SDL_gpu.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cmath>
#include <type_traits>

namespace engine::render {
	// Which way the depth of a scene runs: from 1 at the near plane to 0 at the far one, and 0 where
	// nothing was drawn. A lens crowds its depths next to the far plane, and a float is finest next to
	// nought, so with the two together a point 18 km off is stored to the millimetre. `scene-depth.glsl`
	// tells the shaders the same, and the two change together.
	//
	// Every pass that tests, clears or biases the depth of a scene takes it from here. Shadow maps,
	// the rain map and the images an impostor is made of run from 0 at the eye to 1 by themselves
	// and use `OwnDepth`, also where their pipeline starts as a copy of a scene's.
	struct SceneDepth {
		static constexpr SDL_GPUCompareOp NEARER = SDL_GPU_COMPAREOP_GREATER;
		static constexpr SDL_GPUCompareOp NEARER_OR_SAME = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
		static constexpr SDL_GPUCompareOp FARTHER_OR_SAME = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
		// What the depth is cleared to: the farthest there is.
		static constexpr float EMPTY = 0.0f;
		// The `Mode` of `hzb-reduce.comp` that keeps the farthest of a scene's depths.
		static constexpr int KEEP_FARTHEST = 1;

		// Pulls a surface that is drawn again over itself a little nearer the eye, because
		// another shader rounds the same vertex otherwise.
		static constexpr void PullNearer(SDL_GPURasterizerState &state) {
			state.enable_depth_bias = true;
			state.depth_bias_constant_factor = 4.0f;
			state.depth_bias_slope_factor = 1.0f;
		}

		// A stored depth as 0 at the near plane and 1 at the far one, for who is told it.
		static constexpr float FromNear(float stored) {
			return 1.0f - stored;
		}

		// Turns the depth of a matrix that has 0 at the near plane. In doubles: what is left of a far
		// plane a hundred kilometres off is a millionth of the numbers it is taken from.
		static glm::dmat4 Turned(const glm::mat4 &viewProjection) {
			glm::dmat4 turned(viewProjection);
			for (int column = 0; column < 4; ++column)
				turned[column][2] = turned[column][3] - turned[column][2];
			return turned;
		}
	};

	// The depth of a picture that is no scene.
	struct OwnDepth {
		static constexpr SDL_GPUCompareOp NEARER = SDL_GPU_COMPAREOP_LESS;
		static constexpr float EMPTY = 1.0f;
	};

	// The matrix from the world to clip space that a shader places its vertices with. Its depth
	// has to run the way the pass's depth image does, so a camera's own matrix, which always has
	// 0 at the near plane, does not turn into one by itself. Nothing here reads it back: a frustum, an
	// eye or a size on screen is worked out from the camera's matrix.
	class PassClip {
	  public:
		// Everything at the origin's own place.
		PassClip() = default;

		// For a pass that draws into the depth of a scene, or compares with it.
		static PassClip OfScene(const glm::mat4 &viewProjection) {
			return PassClip(glm::mat4(SceneDepth::Turned(viewProjection)));
		}

		// From places in a frame of its own, which may lie so far from the eye that the near plane
		// is lost beside the way there.
		static PassClip OfScene(const glm::mat4 &viewProjection, const glm::dmat4 &toWorld) {
			return PassClip(glm::mat4(SceneDepth::Turned(viewProjection) * toWorld));
		}

		// For a pass with a depth image of its own, see `OwnDepth`.
		static PassClip OfOwnDepth(const glm::mat4 &viewProjection) {
			return PassClip(viewProjection);
		}

	  private:
		explicit PassClip(const glm::mat4 &rows) : Rows(rows) {}

		glm::mat4 Rows{1.0f};
	};
	static_assert(sizeof(PassClip) == sizeof(glm::mat4) && std::is_trivially_copyable_v<PassClip>);

	// The way back, for a shader that finds the place of a pixel from the depth of a scene, or its
	// ray from `DEPTH_NEAR` and `DEPTH_FAR`. Worked out in doubles: an eye a kilometre from the
	// origin leaves a float inverse a few digits of the ray.
	class PassUnclip {
	  public:
		PassUnclip() = default;

		static PassUnclip OfScene(const glm::mat4 &viewProjection) {
			return PassUnclip(glm::mat4(InDoubles(viewProjection)));
		}

		// To places in a frame of its own.
		static PassUnclip OfScene(const glm::mat4 &viewProjection, const glm::dmat4 &toWorld) {
			return PassUnclip(glm::mat4(glm::inverse(SceneDepth::Turned(viewProjection) * toWorld)));
		}

		// To places relative to an eye.
		static PassUnclip OfScene(const glm::mat4 &viewProjection, const glm::vec3 &eye) {
			return PassUnclip(
				glm::mat4(glm::inverse(glm::translate(SceneDepth::Turned(viewProjection), glm::dvec3(eye))))
			);
		}

		static glm::dmat4 InDoubles(const glm::mat4 &viewProjection) {
			return glm::inverse(SceneDepth::Turned(viewProjection));
		}

		const glm::mat4 &Matrix() const {
			return Rows;
		}

	  private:
		explicit PassUnclip(const glm::mat4 &rows) : Rows(rows) {}

		glm::mat4 Rows{1.0f};
	};
	static_assert(sizeof(PassUnclip) == sizeof(glm::mat4) && std::is_trivially_copyable_v<PassUnclip>);

	// A place near the eye and where a matrix puts it, for `eye-place.glsl` to place vertices from.
	//
	// It is found from the matrix itself, whose floats hold the place of an eye kilometres out to a
	// fraction of a millimetre only. What they lost moves the whole picture alike, so it opens no
	// gap between two things in it.
	class PassAnchor {
	  public:
		// The origin, under a matrix that leaves everything in its place.
		PassAnchor() = default;

		// Beside `PassClip::OfScene` of the same matrix.
		static PassAnchor OfScene(const glm::mat4 &viewProjection) {
			return PassAnchor(SceneDepth::Turned(viewProjection), NearEye(viewProjection));
		}

		// Beside a matrix as it is.
		static PassAnchor OfMatrix(const glm::mat4 &viewProjection) {
			return PassAnchor(glm::dmat4(viewProjection), NearEye(viewProjection));
		}

		// The origin of the world, as in a shadow map: there vertices keep the rounding of
		// their world places, which its texels are far too wide to show.
		static PassAnchor AtOrigin(const glm::mat4 &viewProjection) {
			return PassAnchor(glm::dmat4(viewProjection), glm::vec3(0.0f));
		}

		// Has `opaque.vert` hand on the colours a mesh is painted with and not the instance's
		// tint, for a picture that is tinted where it is shown.
		void LeaveTint() {
			Place.w = 1.0f;
		}

	  private:
		PassAnchor(const glm::dmat4 &clip, const glm::vec3 &place)
			: Place(place, 0.0f), Clip(clip * glm::dvec4(glm::dvec3(place), 1.0)) {}

		// The eye, or the middle of the near plane where there is none, as under a flat camera.
		static glm::vec3 NearEye(const glm::mat4 &viewProjection) {
			const glm::dmat4 rows = glm::transpose(glm::dmat4(viewProjection));
			const glm::dvec4 &third = glm::length(glm::dvec3(rows[3])) > 1e-6 ? rows[3] : rows[2];
			const glm::dmat3 planes =
				glm::transpose(glm::dmat3(glm::dvec3(rows[0]), glm::dvec3(rows[1]), glm::dvec3(third)));
			const glm::dvec3 found = glm::inverse(planes) * -glm::dvec3(rows[0].w, rows[1].w, third.w);
			const double away = glm::length(found);
			return std::isfinite(away) && away < 1e9 ? glm::vec3(found) : glm::vec3(0.0f);
		}

		glm::vec4 Place{0.0f};
		glm::vec4 Clip{0.0f, 0.0f, 0.0f, 1.0f};
	};
	static_assert(sizeof(PassAnchor) == 2 * sizeof(glm::vec4) && std::is_trivially_copyable_v<PassAnchor>);
}
