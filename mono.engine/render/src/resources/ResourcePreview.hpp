#pragma once

#include <engine/core/Name.hpp>

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace engine::render {
	// Identifies the rendered image that may satisfy a preview request. Resource
	// names repeat across profiles and viewport slots, so all three fields are
	// part of the identity.
	struct ResourcePreviewRoute {
		core::Name Pipeline;
		core::Name Resource;
		size_t Slot = 0;

		bool operator==(const ResourcePreviewRoute &) const = default;
	};

	// Chooses which retained image the interface may read and which the renderer
	// may overwrite. The two must differ after the first image is published: an
	// ImGui draw list already holds the readable texture when the render graph
	// records the next preview update later in that frame.
	//
	// Each slot remembers the size its texture was made at. A source that changes
	// size remakes only the writable texture, so the interface keeps drawing the
	// last image until the resized one is published.
	struct ResourcePreviewSlots {
		uint8_t Visible = 0;
		bool Ready = false;
		std::array<uint32_t, 2> Width{};
		std::array<uint32_t, 2> Height{};

		uint8_t Writable() const {
			return Ready ? static_cast<uint8_t>(Visible ^ 1u) : 0u;
		}

		// Whether a slot's texture was made at this size.
		bool Fits(uint8_t slot, uint32_t width, uint32_t height) const {
			assert(slot < 2);
			return Width[slot] == width && Height[slot] == height;
		}

		// Records the size a slot's texture was made at, or 0 x 0 for none.
		void Made(uint8_t slot, uint32_t width, uint32_t height) {
			assert(slot < 2);
			Width[slot] = width;
			Height[slot] = height;
		}

		void Publish(uint8_t slot) {
			assert(slot < 2);
			Visible = slot;
			Ready = true;
		}

		// Width over height of the image the interface reads, or 0 before one.
		float VisibleAspect() const {
			if (!Ready || Height[Visible] == 0) return 0.0f;
			return static_cast<float>(Width[Visible]) / static_cast<float>(Height[Visible]);
		}
	};

	// The four floats consumed by image.frag. Kept device-free so the shader
	// contract is covered without needing a GPU in a unit suite.
	struct ImageUniformMode {
		float SingleChannel = 0.0f;
		float ReverseSpectrum = 0.0f;
		// How `DepthGrey` shows a depth of the scene, or nought for any other image.
		float DepthShare = 0.0f;
		float Reserved = 0.0f;
	};

	// @param depthShare For a depth of the scene, the near plane's distance over the far one's, or
	//                   less than nought when the rays are parallel.
	inline ImageUniformMode ImageMode(bool singleChannel, bool reverseSpectrum, float depthShare = 0.0f) {
		return ImageUniformMode{
			.SingleChannel = singleChannel ? 1.0f : 0.0f,
			.ReverseSpectrum = reverseSpectrum ? 1.0f : 0.0f,
			.DepthShare = depthShare,
		};
	}
}
