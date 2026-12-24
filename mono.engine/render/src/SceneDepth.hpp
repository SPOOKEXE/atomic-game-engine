#pragma once

#include <SDL3/SDL_gpu.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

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
}
