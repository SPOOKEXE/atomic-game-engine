#pragma once

// Numbers the frames each camera draws, so that a history or a motion capture knows whether
// this frame follows the last one of the same camera.

#include <engine/core/Name.hpp>
#include <engine/render/View.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace client {
	// The frame number and cut of every camera, kept a view slot at a time. One for the whole
	// client, asked once a frame before anything draws.
	class CameraTemporalSamples {
	  public:
		// Sets `CameraTemporalSequence` and `CameraCut` of each view about to be drawn. A cut is a
		// slot's first frame, another camera or world epoch in it, another kind of projection and
		// another size. A lens that moves is none: `render::View::CameraCut` says who judges it.
		//
		// @param epochOf A world's restore count, zero when it has none.
		void Stamp(
			std::span<engine::render::View> views, const std::function<uint64_t(engine::core::Name)> &epochOf
		);

		// Forgets the cameras whose identity starts with `prefix`.
		void Forget(std::string_view prefix);

	  private:
		struct Sample {
			uint64_t WorldEpoch = 0;
			uint64_t Projection = 0;
			uint64_t Sequence = 0;
		};
		// By camera and output slot, and each slot's last camera.
		std::unordered_map<std::string, Sample> Samples;
		std::unordered_map<size_t, std::string> Sources;
	};
}
